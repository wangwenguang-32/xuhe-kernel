#include <physical_memory.h>
#include <kernel.h>
#include <multiboot2.h>
#include <stdint.h>
#include <mm_lock.h>
#include <direct_map.h>

#define PAGE_SHIFT 12U
#define PHYSICAL_PAGE_COUNT (DIRECT_MAP_SIZE >> PAGE_SHIFT)
#define BOOT_RESERVATION_LIMIT 32U
#define NO_PAGE 0xffffffffU
#define PAGE_RESERVED 0U
#define PAGE_ALLOCATED 1U
#define PAGE_BUDDY 2U

/* Twelve bytes per managed page; metadata never depends on kmalloc(). */
struct physical_page {
	uint32_t next;
	uint32_t previous;
	uint16_t references;
	uint8_t order;
	uint8_t state;
};

struct free_area {
	uint32_t head;
	uint32_t blocks;
};

/* Used only to construct the allocator and remember boot reservations. */
static uint8_t boot_bitmap[(PHYSICAL_PAGE_COUNT + 7) / 8];
static struct physical_page *pages;
static struct free_area free_areas[PHYSICAL_BUDDY_ORDERS];
static uint32_t page_count, metadata_pages;
static uint32_t allocation_limit = BOOT_DIRECT_MAP_SIZE >> PAGE_SHIFT;
static uint32_t allocation_failures, invalid_frees;
static uint32_t free_page_count, allocated_page_count;
static int physical_ready, boot_map_invalid;
struct memory_region mem_regions[MAX_MAP_NUM];
int num_region;
static struct {
	uint32_t start, end;
} boot_reservations[BOOT_RESERVATION_LIMIT];
static uint32_t reservation_count;

void reserve_boot_memory(uint32_t start, uint32_t end)
{
	if (physical_ready)
		return;
	if (end <= start || reservation_count == BOOT_RESERVATION_LIMIT) {
		boot_map_invalid = 1;
		return;
	}
	boot_reservations[reservation_count].start = start;
	boot_reservations[reservation_count++].end = end;
}

void setup_mmap(struct multiboot_tag_mmap *tag)
{
	uint32_t offset;

	if (physical_ready)
		return;
	num_region = 0;
	if (!tag || tag->size < sizeof(*tag) ||
	    tag->entry_size < sizeof(multiboot_memory_map_t) ||
	    (tag->size - sizeof(*tag)) % tag->entry_size) {
		boot_map_invalid = 1;
		return;
	}
	for (offset = sizeof(*tag); offset < tag->size;
	     offset += tag->entry_size) {
		multiboot_memory_map_t *entry =
			(void *)((uint8_t *)tag + offset);
		uint64_t end;

		if (entry->addr >= (1ULL << 32) || !entry->len)
			continue;
		if (num_region == MAX_MAP_NUM) {
			boot_map_invalid = 1;
			break;
		}
		end = entry->len > (1ULL << 32) - entry->addr
			      ? (1ULL << 32)
			      : entry->addr + entry->len;
		mem_regions[num_region].base_addr = entry->addr;
		mem_regions[num_region].length = end - entry->addr;
		mem_regions[num_region++].type = entry->type;
	}
}

static int boot_page_used(uint32_t pfn)
{
	return (boot_bitmap[pfn >> 3] >> (pfn & 7U)) & 1U;
}

/* Callers round usable ranges inward and reservations outward. */
static void boot_mark(uint64_t start, uint64_t end, int used)
{
	uint32_t pfn, limit;

	if (end > DIRECT_MAP_SIZE)
		end = DIRECT_MAP_SIZE;
	if (start >= end)
		return;
	limit = (uint32_t)(end >> PAGE_SHIFT);
	for (pfn = start >> PAGE_SHIFT; pfn < limit; pfn++) {
		uint8_t mask = 1U << (pfn & 7U);

		if (used)
			boot_bitmap[pfn >> 3] |= mask;
		else
			boot_bitmap[pfn >> 3] &= (uint8_t)~mask;
	}
}

static void boot_reserve(uint64_t start, uint64_t end)
{
	boot_mark(start & ~4095ULL, (end + 4095) & ~4095ULL, 1);
}

static void free_list_add(uint32_t pfn, unsigned int order)
{
	struct free_area *area = &free_areas[order];

	pages[pfn].state = PAGE_BUDDY;
	pages[pfn].order = order;
	pages[pfn].previous = NO_PAGE;
	pages[pfn].next = area->head;
	if (area->head != NO_PAGE)
		pages[area->head].previous = pfn;
	area->head = pfn;
	area->blocks++;
}

static void free_list_remove(uint32_t pfn, unsigned int order)
{
	struct physical_page *page = &pages[pfn];
	struct free_area *area = &free_areas[order];

	if (page->previous == NO_PAGE)
		area->head = page->next;
	else
		pages[page->previous].next = page->next;
	if (page->next != NO_PAGE)
		pages[page->next].previous = page->previous;
	page->state = PAGE_RESERVED;
	area->blocks--;
}

static void release_block(uint32_t pfn, unsigned int order)
{
	while (order + 1 < PHYSICAL_BUDDY_ORDERS) {
		uint32_t buddy = pfn ^ (1U << order);

		if (buddy >= allocation_limit ||
		    pages[buddy].state != PAGE_BUDDY ||
		    pages[buddy].order != order)
			break;
		free_list_remove(buddy, order);
		if (buddy < pfn)
			pfn = buddy;
		order++;
	}
	free_list_add(pfn, order);
}

/* Decompose an exact range into aligned blocks, then merge its buddies. */
static void release_range(uint32_t pfn, uint32_t count)
{
	while (count) {
		unsigned int order = 0;

		while (order + 1 < PHYSICAL_BUDDY_ORDERS &&
		       (1U << (order + 1)) <= count &&
		       !(pfn & ((1U << (order + 1)) - 1)))
			order++;
		release_block(pfn, order);
		pfn += 1U << order;
		count -= 1U << order;
	}
}

static void activate_range(uint32_t first, uint32_t limit)
{
	while (first < limit) {
		uint32_t start;

		if (boot_page_used(first)) {
			first++;
			continue;
		}
		start = first;
		while (first < limit && !boot_page_used(first))
			first++;
		free_page_count += first - start;
		release_range(start, first - start);
	}
}

static uint32_t allocate_pages(uint32_t count, uint32_t align_pages,
			       uint64_t max_address)
{
	unsigned int wanted = 0, order;
	uint32_t pfn = NO_PAGE, i;
	uint64_t limit = max_address >> PAGE_SHIFT;

	if (!physical_ready || !count || !align_pages ||
	    (align_pages & (align_pages - 1)))
		return 0;
	if (count > free_page_count ||
	    count > (1U << (PHYSICAL_BUDDY_ORDERS - 1)) ||
	    align_pages > (1U << (PHYSICAL_BUDDY_ORDERS - 1)))
		goto failed;
	while ((1U << wanted) < count || (1U << wanted) < align_pages)
		wanted++;
	for (order = wanted; order < PHYSICAL_BUDDY_ORDERS; order++) {
		for (i = free_areas[order].head; i != NO_PAGE;
		     i = pages[i].next) {
			/* The low child is aligned at every subsequent split. */
			if ((uint64_t)i + count <= limit) {
				pfn = i;
				break;
			}
		}
		if (pfn != NO_PAGE)
			break;
	}
	if (pfn == NO_PAGE)
		goto failed;
	free_list_remove(pfn, order);
	while (order > wanted) {
		order--;
		free_list_add(pfn + (1U << order), order);
	}
	for (i = pfn; i < pfn + count; i++) {
		pages[i].state = PAGE_ALLOCATED;
		pages[i].references = 1;
	}
	/* Keep the existing exact-count and partial-release API. */
	if (count < (1U << wanted))
		release_range(pfn + count, (1U << wanted) - count);
	free_page_count -= count;
	allocated_page_count += count;
	return pfn << PAGE_SHIFT;
failed:
	allocation_failures++;
	return 0;
}

uint32_t alloc_pages_range(uint32_t count, uint32_t align_pages,
			   uint64_t max_address)
{
	uint32_t flags = mm_irq_save();
	uint32_t address = allocate_pages(count, align_pages, max_address);

	mm_irq_restore(flags);
	return address;
}

uint32_t alloc_pages(uint32_t count)
{
	return alloc_pages_range(count, 1, DIRECT_MAP_SIZE);
}

uint32_t alloc_page(void)
{
	return alloc_pages(1);
}

int free_pages_checked(uint32_t address, uint32_t count)
{
	uint32_t flags = mm_irq_save(), pfn = address >> PAGE_SHIFT, i;

	if (!physical_ready || !address || (address & 4095U) || !count ||
	    pfn >= allocation_limit || count > allocation_limit - pfn)
		goto invalid;
	/* Validate the entire range before changing any page or counter. */
	for (i = pfn; i < pfn + count; i++)
		if (pages[i].state != PAGE_ALLOCATED ||
		    pages[i].references != 1)
			goto invalid;
	for (i = pfn; i < pfn + count; i++) {
		pages[i].state = PAGE_RESERVED;
		pages[i].references = 0;
	}
	release_range(pfn, count);
	free_page_count += count;
	allocated_page_count -= count;
	mm_irq_restore(flags);
	return 0;
invalid:
	invalid_frees++;
	mm_irq_restore(flags);
	return -1;
}

void free_pages(uint32_t address, uint32_t count)
{
	(void)free_pages_checked(address, count);
}

void free_page(uint32_t address)
{
	free_pages(address, 1);
}

uint32_t physical_page_refcount(uint32_t address)
{
	uint32_t flags = mm_irq_save(), pfn = address >> PAGE_SHIFT, count = 0;

	if (physical_ready && pfn < allocation_limit &&
	    pages[pfn].state == PAGE_ALLOCATED)
		count = pages[pfn].references;
	mm_irq_restore(flags);
	return count;
}

int physical_page_get(uint32_t address)
{
	uint32_t flags = mm_irq_save(), pfn = address >> PAGE_SHIFT;
	int result = -1;

	if (!(address & 4095U) && physical_ready && pfn < allocation_limit &&
	    pages[pfn].state == PAGE_ALLOCATED &&
	    pages[pfn].references < UINT16_MAX) {
		pages[pfn].references++;
		result = 0;
	}
	mm_irq_restore(flags);
	return result;
}

int physical_page_put(uint32_t address)
{
	uint32_t flags = mm_irq_save(), pfn = address >> PAGE_SHIFT;
	int result = -1;

	if (!(address & 4095U) && physical_ready && pfn < allocation_limit &&
	    pages[pfn].state == PAGE_ALLOCATED) {
		if (pages[pfn].references > 1) {
			pages[pfn].references--;
			result = 0;
		} else {
			result = free_pages_checked(address, 1);
		}
	}
	mm_irq_restore(flags);
	return result;
}

void physical_memory_get_stats(physical_memory_stats_t *stats)
{
	uint32_t flags, order;

	if (!stats)
		return;
	flags = mm_irq_save();
	*stats = (physical_memory_stats_t){0};
	stats->allocated_pages = allocated_page_count;
	stats->free_pages = free_page_count;
	stats->managed_pages = allocated_page_count + free_page_count;
	stats->allocation_failures = allocation_failures;
	stats->invalid_frees = invalid_frees;
	stats->metadata_pages = metadata_pages;
	for (order = 0; order < PHYSICAL_BUDDY_ORDERS; order++) {
		stats->free_blocks[order] = free_areas[order].blocks;
		if (free_areas[order].blocks)
			stats->largest_free_pages = 1U << order;
	}
	mm_irq_restore(flags);
}

static void init_mem_regions(void)
{
	uint32_t i, pass;

	for (i = 0; i < sizeof(boot_bitmap); i++)
		boot_bitmap[i] = 0xff;
	/* Reserved map entries win, even if the firmware supplies overlaps. */
	for (pass = 0; pass < 2; pass++) {
		for (i = 0; i < (uint32_t)num_region; i++) {
			uint64_t start = mem_regions[i].base_addr;
			uint64_t end = start + mem_regions[i].length;
			int usable = mem_regions[i].type == AddressRangeMemory;

			if (usable != (pass == 0))
				continue;
			start = usable ? (start + 4095) & ~4095ULL
				       : start & ~4095ULL;
			end = usable ? end & ~4095ULL : (end + 4095) & ~4095ULL;
			boot_mark(start, end, !usable);
			if (usable && start < end && start < DIRECT_MAP_SIZE) {
				if (end > DIRECT_MAP_SIZE)
					end = DIRECT_MAP_SIZE;
				if ((end >> PAGE_SHIFT) > page_count)
					page_count = end >> PAGE_SHIFT;
			}
		}
	}
	boot_reserve(0, 0x100000);
	boot_reserve(boot_kernel_start, boot_kernel_end);
	boot_reserve(pa(kernel_virt_start), pa(kernel_virt_end));
	boot_reserve(task0_phys_start, task0_phys_end);
	for (i = 0; i < reservation_count; i++)
		boot_reserve(boot_reservations[i].start,
			     boot_reservations[i].end);
}

int _init_phy_mem(void)
{
	uint32_t i, start = 0, run = 0;

	if (physical_ready)
		return 0;
	if (boot_map_invalid || !num_region ||
	    boot_kernel_end <= boot_kernel_start ||
	    kernel_virt_end <= kernel_virt_start ||
	    pa(kernel_virt_end) > BOOT_DIRECT_MAP_SIZE)
		return -1;
	init_mem_regions();
	if (page_count < allocation_limit)
		allocation_limit = page_count;
	metadata_pages = (page_count * sizeof(*pages) + 4095U) >> PAGE_SHIFT;
	if (!metadata_pages)
		return -1;
	/* Metadata must be accessible before the final direct map exists. */
	for (i = 1; i < allocation_limit; i++) {
		if (boot_page_used(i)) {
			run = 0;
			continue;
		}
		if (!run)
			start = i;
		if (++run == metadata_pages)
			break;
	}
	if (run != metadata_pages)
		return -1;
	boot_reserve((uint64_t)start << PAGE_SHIFT,
		     (uint64_t)(start + metadata_pages) << PAGE_SHIFT);
	pages = direct_map_pointer(start << PAGE_SHIFT);
	if (!pages)
		return -1;
	for (i = 0; i < page_count; i++)
		pages[i] = (struct physical_page){0};
	for (i = 0; i < PHYSICAL_BUDDY_ORDERS; i++)
		free_areas[i].head = NO_PAGE;
	activate_range(1, allocation_limit);
	if (!free_page_count)
		return -1;
	physical_ready = 1;
	return 0;
}

void physical_memory_enable_direct_map(void)
{
	uint32_t flags = mm_irq_save();
	uint32_t old_limit = allocation_limit;

	if (physical_ready && allocation_limit < page_count) {
		allocation_limit = page_count;
		activate_range(old_limit, allocation_limit);
	}
	mm_irq_restore(flags);
}

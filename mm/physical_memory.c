#include <physical_memory.h>
#include <kernel.h>
#include <multiboot2.h>
#include <stdint.h>
#include <mm_lock.h>
#include <direct_map.h>
#include <highmem.h>

#define PAGE_SHIFT 12U
#define PHYSICAL_PAGE_COUNT (1U << 20)
#define LOWMEM_PAGE_COUNT (DIRECT_MAP_SIZE >> PAGE_SHIFT)
#define LOWMEM_USER_RESERVE 32U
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
struct physical_zone {
	struct physical_page *pages;
	uint32_t start, end, free_pages, allocated_pages;
	struct free_area areas[PHYSICAL_BUDDY_ORDERS];
};
static struct physical_zone zones[PHYSICAL_ZONE_COUNT];
static uint32_t detected_page_count;

static struct physical_zone *zone_for(uint32_t pfn)
{
	return &zones[pfn >= LOWMEM_PAGE_COUNT ? PHYSICAL_ZONE_HIGHMEM
					       : PHYSICAL_ZONE_NORMAL];
}

static struct physical_page *page_descriptor(uint32_t pfn)
{
	struct physical_zone *zone = zone_for(pfn);

	return &zone->pages[pfn - zone->start];
}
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

	if (end > (1ULL << 32))
		end = 1ULL << 32;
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
	struct free_area *area = &zone_for(pfn)->areas[order];

	page_descriptor(pfn)->state = PAGE_BUDDY;
	page_descriptor(pfn)->order = order;
	page_descriptor(pfn)->previous = NO_PAGE;
	page_descriptor(pfn)->next = area->head;
	if (area->head != NO_PAGE)
		page_descriptor(area->head)->previous = pfn;
	area->head = pfn;
	area->blocks++;
}

static void free_list_remove(uint32_t pfn, unsigned int order)
{
	struct physical_page *page = page_descriptor(pfn);
	struct free_area *area = &zone_for(pfn)->areas[order];

	if (page->previous == NO_PAGE)
		area->head = page->next;
	else
		page_descriptor(page->previous)->next = page->next;
	if (page->next != NO_PAGE)
		page_descriptor(page->next)->previous = page->previous;
	page->state = PAGE_RESERVED;
	area->blocks--;
}

static void release_block(uint32_t pfn, unsigned int order)
{
	while (order + 1 < PHYSICAL_BUDDY_ORDERS) {
		uint32_t buddy = pfn ^ (1U << order);

		if (buddy < zone_for(pfn)->start ||
		    buddy >= zone_for(pfn)->end || buddy >= allocation_limit ||
		    page_descriptor(buddy)->state != PAGE_BUDDY ||
		    page_descriptor(buddy)->order != order)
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
		zone_for(start)->free_pages += first - start;
		release_range(start, first - start);
	}
}

static uint32_t allocate_zone(struct physical_zone *zone, uint32_t count,
			      uint32_t align_pages, uint64_t max_address)
{
	unsigned int wanted = 0, order;
	uint32_t pfn = NO_PAGE, i;
	uint64_t limit = max_address >> PAGE_SHIFT;

	if (!physical_ready || !count || !align_pages ||
	    (align_pages & (align_pages - 1)))
		return 0;
	if (count > zone->free_pages ||
	    count > (1U << (PHYSICAL_BUDDY_ORDERS - 1)) ||
	    align_pages > (1U << (PHYSICAL_BUDDY_ORDERS - 1)))
		goto failed;
	while ((1U << wanted) < count || (1U << wanted) < align_pages)
		wanted++;
	for (order = wanted; order < PHYSICAL_BUDDY_ORDERS; order++) {
		for (i = zone->areas[order].head; i != NO_PAGE;
		     i = page_descriptor(i)->next) {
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
		page_descriptor(i)->state = PAGE_ALLOCATED;
		page_descriptor(i)->references = 1;
	}
	/* Keep the existing exact-count and partial-release API. */
	if (count < (1U << wanted))
		release_range(pfn + count, (1U << wanted) - count);
	free_page_count -= count;
	allocated_page_count += count;
	zone->free_pages -= count;
	zone->allocated_pages += count;
	return pfn << PAGE_SHIFT;
failed:
	return 0;
}

uint32_t alloc_pages_range(uint32_t count, uint32_t align_pages,
			   uint64_t max_address, gfp_t flags)
{
	uint32_t irq_flags, address = 0, i;
	struct physical_zone *low = &zones[PHYSICAL_ZONE_NORMAL];

	if (!count || !align_pages || (align_pages & (align_pages - 1)) ||
	    !max_address || (flags & ~GFP_SUPPORTED_MASK) ||
	    ((flags & __GFP_NOFALLBACK) && !(flags & __GFP_HIGHMEM)))
		return 0;
	irq_flags = mm_irq_save();
	if (flags & __GFP_HIGHMEM)
		address = allocate_zone(&zones[PHYSICAL_ZONE_HIGHMEM], count,align_pages, max_address);
	if (!address && !(flags & __GFP_NOFALLBACK) &&(!(flags & __GFP_USER) ||
	     (count <= low->free_pages &&low->free_pages - count >= LOWMEM_USER_RESERVE)))
		address = allocate_zone(low, count, align_pages, max_address);
	if (!address)
		allocation_failures++;
	mm_irq_restore(irq_flags);
	if (!address || !(flags & __GFP_ZERO))
		return address;
	for (i = 0; i < count; i++) {
		uint32_t j;
		uint8_t *pointer = kmap_page(address + (i << PAGE_SHIFT));

		if (!pointer) {
			free_pages(address, count);
			return 0;
		}
		for (j = 0; j < 4096; j++)
			pointer[j] = 0;
		kunmap_page(pointer);
	}
	return address;
}

uint32_t alloc_pages(uint32_t count, gfp_t flags)
{
	return alloc_pages_range(count, 1, 1ULL << 32, flags);
}

uint32_t alloc_page(gfp_t flags)
{
	return alloc_pages(1, flags);
}

int free_pages_checked(uint32_t address, uint32_t count)
{
	uint32_t flags = mm_irq_save(), pfn = address >> PAGE_SHIFT, i;

	if (!physical_ready || !address || (address & 4095U) || !count ||
	    pfn >= allocation_limit || count > allocation_limit - pfn ||
	    count > zone_for(pfn)->end - pfn)
		goto invalid;
	/* Validate the entire range before changing any page or counter. */
	for (i = pfn; i < pfn + count; i++)
		if (page_descriptor(i)->state != PAGE_ALLOCATED ||
		    page_descriptor(i)->references != 1)
			goto invalid;
	for (i = pfn; i < pfn + count; i++) {
		page_descriptor(i)->state = PAGE_RESERVED;
		page_descriptor(i)->references = 0;
	}
	release_range(pfn, count);
	free_page_count += count;
	allocated_page_count -= count;
	zone_for(pfn)->free_pages += count;
	zone_for(pfn)->allocated_pages -= count;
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
	    page_descriptor(pfn)->state == PAGE_ALLOCATED)
		count = page_descriptor(pfn)->references;
	mm_irq_restore(flags);
	return count;
}

int physical_page_get(uint32_t address)
{
	uint32_t flags = mm_irq_save(), pfn = address >> PAGE_SHIFT;
	int result = -1;

	if (!(address & 4095U) && physical_ready && pfn < allocation_limit &&
	    page_descriptor(pfn)->state == PAGE_ALLOCATED &&
	    page_descriptor(pfn)->references < UINT16_MAX) {
		page_descriptor(pfn)->references++;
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
	    page_descriptor(pfn)->state == PAGE_ALLOCATED) {
		if (page_descriptor(pfn)->references > 1) {
			page_descriptor(pfn)->references--;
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
		stats->free_blocks[order] = zones[0].areas[order].blocks +
					    zones[1].areas[order].blocks;
		if (stats->free_blocks[order])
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
			if (usable && start < end) {
				if ((end >> PAGE_SHIFT) > detected_page_count)
					detected_page_count = end >> PAGE_SHIFT;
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
	struct physical_zone *low = &zones[PHYSICAL_ZONE_NORMAL];
	uint32_t i, start = 0, run = 0;

	if (physical_ready)
		return 0;
	if (boot_map_invalid || !num_region ||
	    boot_kernel_end <= boot_kernel_start ||
	    kernel_virt_end <= kernel_virt_start ||
	    pa(kernel_virt_end) > BOOT_DIRECT_MAP_SIZE)
		return -1;
	init_mem_regions();
	page_count = detected_page_count;
	if (page_count > LOWMEM_PAGE_COUNT)
		page_count = LOWMEM_PAGE_COUNT;
	if (page_count < allocation_limit)
		allocation_limit = page_count;
	metadata_pages =
		(page_count * sizeof(struct physical_page) + 4095U) >> PAGE_SHIFT;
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
	low->pages = direct_map_pointer(start << PAGE_SHIFT);
	if (!low->pages)
		return -1;
	for (i = 0; i < page_count; i++)
		low->pages[i] = (struct physical_page){0};
	for (i = 0; i < PHYSICAL_BUDDY_ORDERS; i++) {
		zones[0].areas[i].head = NO_PAGE;
		zones[1].areas[i].head = NO_PAGE;
	}
	zones[0].end = allocation_limit;
	zones[1].start = LOWMEM_PAGE_COUNT;
	zones[1].end = LOWMEM_PAGE_COUNT;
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
		zones[0].end = page_count;
		activate_range(old_limit, allocation_limit);
	}
	mm_irq_restore(flags);
}

int physical_memory_enable_highmem(void)
{
	struct physical_zone *high = &zones[PHYSICAL_ZONE_HIGHMEM];
	uint32_t physical, count, i, irq_flags;

	if (!physical_ready || !direct_map_is_ready())
		return -1;
	if (high->pages || detected_page_count <= LOWMEM_PAGE_COUNT)
		return 0;
	count = ((detected_page_count - LOWMEM_PAGE_COUNT) *
		 sizeof(struct physical_page) + 4095U) >> PAGE_SHIFT;
	/* Low metadata is allocated first; high metadata can now live above 8 MiB. */
	physical = alloc_pages(count, GFP_KERNEL);
	if (!physical)
		return -1;
	high->pages = direct_map_pointer(physical);
	for (i = 0; i < detected_page_count - LOWMEM_PAGE_COUNT; i++)
		high->pages[i] = (struct physical_page){0};
	irq_flags = mm_irq_save();
	/* Metadata becomes permanently reserved, rather than a live allocation. */
	for (i = physical >> PAGE_SHIFT; i < (physical >> PAGE_SHIFT) + count;
	     i++) {
		page_descriptor(i)->state = PAGE_RESERVED;
		page_descriptor(i)->references = 0;
	}
	allocated_page_count -= count;
	zones[PHYSICAL_ZONE_NORMAL].allocated_pages -= count;
	metadata_pages += count;
	allocation_limit = detected_page_count;
	high->end = detected_page_count;
	activate_range(LOWMEM_PAGE_COUNT, detected_page_count);
	mm_irq_restore(irq_flags);
	return 0;
}

int physical_memory_get_zone_stats(enum physical_zone_id id,
				   physical_zone_stats_t *stats)
{
	uint32_t flags, order;
	struct physical_zone *zone;

	if (!stats || id < 0 || id >= PHYSICAL_ZONE_COUNT)
		return -1;
	flags = mm_irq_save();
	zone = &zones[id];
	stats->start_pfn = zone->start;
	stats->end_pfn = zone->end;
	stats->free_pages = zone->free_pages;
	stats->allocated_pages = zone->allocated_pages;
	for (order = 0; order < PHYSICAL_BUDDY_ORDERS; order++)
		stats->free_blocks[order] = zone->areas[order].blocks;
	mm_irq_restore(flags);
	return 0;
}

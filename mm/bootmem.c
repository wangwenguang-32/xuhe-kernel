#include <bootmem.h>
#include <direct_map.h>
#include <kernel.h>
#include <multiboot2.h>

#define PHYSICAL_PAGE_COUNT (1U << (32U - PAGE_SHIFT))
#define BOOT_PAGE_COUNT (BOOT_DIRECT_MAP_SIZE >> PAGE_SHIFT)
#define BOOT_RESERVATION_LIMIT 32U

enum bootmem_phase {
	BOOTMEM_COLLECTING,
	BOOTMEM_ACTIVE,
	BOOTMEM_SEALED,
	BOOTMEM_RETIRED
};

static enum bootmem_phase phase;
static uint8_t boot_bitmap[(PHYSICAL_PAGE_COUNT + 7) / 8];
static uint32_t next_pfn = 1;
static uint32_t detected_page_count;
static int boot_map_invalid;
static struct memory_region mem_regions[MAX_MAP_NUM];
static uint32_t num_region;
static struct {
	uint32_t start, end;
} boot_reservations[BOOT_RESERVATION_LIMIT];
static uint32_t reservation_count;

void reserve_boot_memory(uint32_t start, uint32_t end)
{
	if (phase != BOOTMEM_COLLECTING)
		return;
	if (end <= start || reservation_count == BOOT_RESERVATION_LIMIT) {
		boot_map_invalid = 1;
		return;
	}
	boot_reservations[reservation_count].start = start;
	boot_reservations[reservation_count].end = end;
	reservation_count++;
}

void setup_mmap(struct multiboot_tag_mmap *tag)
{
	uint32_t offset;

	if (phase != BOOTMEM_COLLECTING)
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

int bootmem_page_used(uint32_t pfn)
{
	if (phase == BOOTMEM_RETIRED || pfn >= detected_page_count)
		return 1;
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

static void init_mem_regions(void)
{
	uint32_t i, pass;

	for (i = 0; i < sizeof(boot_bitmap); i++)
		boot_bitmap[i] = 0xff;
	/* Reserved map entries win, even if the firmware supplies overlaps. */
	for (pass = 0; pass < 2; pass++) {
		for (i = 0; i < num_region; i++) {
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
	for (i = 0; i < reservation_count; i++)
		boot_reserve(boot_reservations[i].start,
			     boot_reservations[i].end);
}

int bootmem_init(void)
{
	if (phase != BOOTMEM_COLLECTING || boot_map_invalid || !num_region ||
	    boot_kernel_end <= boot_kernel_start ||
	    kernel_virt_end <= kernel_virt_start ||
	    pa(kernel_virt_end) > BOOT_DIRECT_MAP_SIZE)
		return -1;
	init_mem_regions();
	if (!detected_page_count)
		return -1;
	phase = BOOTMEM_ACTIVE;
	return 0;
}

uint32_t bootmem_page_count(void)
{
	return phase == BOOTMEM_ACTIVE ? detected_page_count : 0;
}

/* Find an exact contiguous range in mapped RAM. Never cross a reserved page. */
static uint32_t alloc_range(uint32_t first, uint32_t limit, uint32_t count)
{
	uint32_t pfn, run = 0;

	if (limit > detected_page_count)
		limit = detected_page_count;
	if (!count || count > limit)
		return 0;
	for (pfn = first; pfn < limit; pfn++) {
		if (bootmem_page_used(pfn)) {
			run = 0;
			continue;
		}
		if (++run == count) {
			first = pfn + 1 - count;
			boot_mark((uint64_t)first << PAGE_SHIFT,
				  (uint64_t)(pfn + 1) << PAGE_SHIFT, 1);
			return first << PAGE_SHIFT;
		}
	}
	return 0;
}

uint32_t bootmem_alloc_page(void)
{
	uint32_t physical;

	if (phase != BOOTMEM_ACTIVE || direct_map_is_ready())
		return 0;
	physical = alloc_range(next_pfn, BOOT_PAGE_COUNT, 1);
	if (physical)
		next_pfn = (physical >> PAGE_SHIFT) + 1;
	return physical;
}

/* Direct-map tables are the only allocations before the CR3 switch.
 * Rebuild the original reservations on failure, without freeing by address.
 */
void bootmem_reset_tables(void)
{
	if (phase != BOOTMEM_ACTIVE || direct_map_is_ready())
		return;
	init_mem_regions();
	next_pfn = 1;
}

/* Descriptor storage stays reserved for the lifetime of the kernel. */
uint32_t bootmem_alloc_metadata(uint32_t count)
{
	if (phase != BOOTMEM_ACTIVE || !direct_map_is_ready())
		return 0;
	return alloc_range(1, DIRECT_MAP_SIZE >> PAGE_SHIFT, count);
}

void bootmem_seal(void)
{
	if (phase == BOOTMEM_ACTIVE)
		phase = BOOTMEM_SEALED;
}

void bootmem_destroy(void)
{
	phase = BOOTMEM_RETIRED;
}

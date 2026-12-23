#include <physical_memory.h>
#include <bootmem.h>
#include <buddy.h>
#include <direct_map.h>
#include <highmem.h>
#include <irqflags.h>
#include <kernel.h>

#define LOWMEM_PAGE_COUNT (DIRECT_MAP_SIZE >> PAGE_SHIFT)
#define LOWMEM_USER_RESERVE 32U

static struct physical_zone zones[PHYSICAL_ZONE_COUNT];
static uint32_t metadata_pages, allocation_failures, invalid_frees;
static int physical_ready;

static struct physical_zone *zone_for(uint32_t pfn)
{
	return &zones[pfn >= LOWMEM_PAGE_COUNT ? PHYSICAL_ZONE_HIGHMEM
					       : PHYSICAL_ZONE_NORMAL];
}

static struct physical_page *page_descriptor(uint32_t pfn)
{
	return zone_page(zone_for(pfn), pfn);
}

uint32_t alloc_pages_range(uint32_t count, uint32_t align_pages,
			   uint64_t max_address, gfp_t flags)
{
	uint32_t irq_flags, address = 0, i;
	struct physical_zone *low = &zones[PHYSICAL_ZONE_NORMAL];

	if (!physical_ready || !count || !align_pages || !max_address ||
	    (align_pages & (align_pages - 1)) || (flags & ~GFP_SUPPORTED_MASK) ||
	    ((flags & __GFP_NOFALLBACK) && !(flags & __GFP_HIGHMEM)))
		return 0;
	irq_flags = local_irq_save();
	/* HIGHMEM is counted at handoff but cannot be mapped until PKMAP is ready. */
	if ((flags & __GFP_HIGHMEM) && highmem_is_ready())
		address = buddy_alloc_pages(&zones[PHYSICAL_ZONE_HIGHMEM],
					    count, align_pages, max_address);
	if (!address && !(flags & __GFP_NOFALLBACK) &&
	    (!(flags & __GFP_USER) ||
	     (count <= low->free_pages &&
	      low->free_pages - count >= LOWMEM_USER_RESERVE)))
		address = buddy_alloc_pages(low, count, align_pages, max_address);
	if (!address)
		allocation_failures++;
	local_irq_restore(irq_flags);
	if (!address || !(flags & __GFP_ZERO))
		return address;
	for (i = 0; i < count; i++) {
		uint32_t j;
		uint8_t *pointer = kmap_page(address + (i << PAGE_SHIFT));

		if (!pointer) {
			free_pages(address, count);
			return 0;
		}
		for (j = 0; j < PAGE_SIZE; j++)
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

int32_t free_pages_checked(uint32_t address, uint32_t count)
{
	uint32_t flags = local_irq_save(), pfn = address >> PAGE_SHIFT, i;
	struct physical_zone *zone = zone_for(pfn);

	if (!physical_ready || !address || !count || (address & (PAGE_SIZE - 1U)) ||
	    pfn >= zone->end || count > zone->end - pfn)
		goto invalid;
	/* Validate the entire range before changing any page or counter. */
	for (i = pfn; i < pfn + count; i++)
		if (zone_page(zone, i)->state != PAGE_ALLOCATED ||
		    zone_page(zone, i)->references != 1)
			goto invalid;
	for (i = pfn; i < pfn + count; i++) {
		zone_page(zone, i)->state = PAGE_RESERVED;
		zone_page(zone, i)->references = 0;
	}
	buddy_release_range(zone, pfn, count);
	zone->free_pages += count;
	zone->allocated_pages -= count;
	local_irq_restore(flags);
	return 0;
invalid:
	invalid_frees++;
	local_irq_restore(flags);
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
	uint32_t flags = local_irq_save(), pfn = address >> PAGE_SHIFT, count = 0;

	if (physical_ready && pfn < zone_for(pfn)->end &&
	    page_descriptor(pfn)->state == PAGE_ALLOCATED)
		count = page_descriptor(pfn)->references;
	local_irq_restore(flags);
	return count;
}

int32_t physical_page_get(uint32_t address)
{
	uint32_t flags = local_irq_save(), pfn = address >> PAGE_SHIFT;
	int result = -1;

	if (!(address & (PAGE_SIZE - 1U)) && physical_ready &&
	    pfn < zone_for(pfn)->end &&
	    page_descriptor(pfn)->state == PAGE_ALLOCATED &&
	    page_descriptor(pfn)->references < UINT16_MAX) {
		page_descriptor(pfn)->references++;
		result = 0;
	}
	local_irq_restore(flags);
	return result;
}

int32_t physical_page_put(uint32_t address)
{
	uint32_t flags = local_irq_save(), pfn = address >> PAGE_SHIFT;
	int result = -1;

	if (!(address & (PAGE_SIZE - 1U)) && physical_ready &&
	    pfn < zone_for(pfn)->end &&
	    page_descriptor(pfn)->state == PAGE_ALLOCATED) {
		if (page_descriptor(pfn)->references > 1) {
			page_descriptor(pfn)->references--;
			result = 0;
		} else {
			result = free_pages_checked(address, 1);
		}
	}
	local_irq_restore(flags);
	return result;
}

void physical_memory_get_stats(physical_memory_stats_t *stats)
{
	uint32_t flags, order;

	if (!stats)
		return;
	flags = local_irq_save();
	*stats = (physical_memory_stats_t){0};
	for (uint32_t i = 0; i < PHYSICAL_ZONE_COUNT; i++) {
		stats->allocated_pages += zones[i].allocated_pages;
		stats->free_pages += zones[i].free_pages;
	}
	stats->managed_pages = stats->allocated_pages + stats->free_pages;
	stats->allocation_failures = allocation_failures;
	stats->invalid_frees = invalid_frees;
	stats->metadata_pages = metadata_pages;
	for (order = 0; order < PHYSICAL_BUDDY_ORDERS; order++) {
		stats->free_blocks[order] = zones[0].areas[order].blocks +
					    zones[1].areas[order].blocks;
		if (stats->free_blocks[order])
			stats->largest_free_pages = 1U << order;
	}
	local_irq_restore(flags);
}

/* Both descriptor arrays must be reserved before releasing any low RAM. */
static int prepare_zone(struct physical_zone *zone, uint32_t start, uint32_t end)
{
	uint32_t count, physical;
	struct physical_page *pages = 0;

	if (end > start) {
		count = PAGE_ALIGN_UP((end - start) * sizeof(*pages)) >> PAGE_SHIFT;
		physical = bootmem_alloc_metadata(count);
		if (!physical)
			return -1;
		pages = direct_map_pointer(physical);
		if (!pages)
			return -1;
		metadata_pages += count;
	}
	buddy_init(zone, start, end, pages);
	return 0;
}

/* The active directory already records every direct-map table frame. */
static int import_direct_map_tables(struct physical_zone *low)
{
	uint32_t first = KERNEL_VIRT_BASE >> 22;
	uint32_t i;

	if (!kernel_page_directory)
		return -1;
	for (i = 0; i < DIRECT_MAP_SIZE / PAGE_TABLE_MAP_SIZE; i++) {
		uint32_t entry = kernel_page_directory->entries[first + i];
		uint32_t pfn = entry >> PAGE_SHIFT;
		struct physical_page *page;

		if (!(entry & PAGE_PRESENT) || !pfn || pfn >= low->end ||
		    !bootmem_page_used(pfn))
			return -1;
		page = zone_page(low, pfn);
		if (page->state != PAGE_RESERVED)
			return -1;
		page->state = PAGE_ALLOCATED;
		page->references = 1;
		low->allocated_pages++;
	}
	return 0;
}

static void activate_zone(struct physical_zone *zone)
{
	uint32_t pfn = zone->start;

	while (pfn < zone->end) {
		uint32_t first = pfn;

		if (bootmem_page_used(pfn)) {
			pfn++;
			continue;
		}
		while (pfn < zone->end && !bootmem_page_used(pfn))
			pfn++;
		zone->free_pages += pfn - first;
		buddy_release_range(zone, first, pfn - first);
	}
}

int physical_memory_init(void)
{
	struct physical_zone *low = &zones[PHYSICAL_ZONE_NORMAL];
	struct physical_zone *high = &zones[PHYSICAL_ZONE_HIGHMEM];
	uint32_t total = bootmem_page_count();
	uint32_t low_end = total < LOWMEM_PAGE_COUNT ? total : LOWMEM_PAGE_COUNT;
	uint32_t high_end = total > LOWMEM_PAGE_COUNT ? total : LOWMEM_PAGE_COUNT;

	if (physical_ready)
		return 0;
	if (!direct_map_is_ready() || !low_end)
		return -1;
	if (prepare_zone(low, 0, low_end) ||
	    prepare_zone(high, LOWMEM_PAGE_COUNT, high_end))
		return -1;

	if (import_direct_map_tables(low))
		return -1;
	bootmem_seal();
	activate_zone(low);
	activate_zone(high);
	if (!low->free_pages)
		return -1;
	physical_ready = 1;
	return 0;
}

int physical_memory_get_zone_stats(enum physical_zone_id id,
				   physical_zone_stats_t *stats)
{
	uint32_t flags, order;
	struct physical_zone *zone;

	if (!stats || id < 0 || id >= PHYSICAL_ZONE_COUNT)
		return -1;
	flags = local_irq_save();
	zone = &zones[id];
	stats->start_pfn = zone->start;
	stats->end_pfn = zone->end;
	stats->free_pages = zone->free_pages;
	stats->allocated_pages = zone->allocated_pages;
	for (order = 0; order < PHYSICAL_BUDDY_ORDERS; order++)
		stats->free_blocks[order] = zone->areas[order].blocks;
	local_irq_restore(flags);
	return 0;
}

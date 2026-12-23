#ifndef XUHE_BUDDY_H
#define XUHE_BUDDY_H

#include <physical_memory.h>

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

struct physical_zone {
	struct physical_page *pages;
	uint32_t start, end, free_pages, allocated_pages;
	struct free_area areas[PHYSICAL_BUDDY_ORDERS];
};

static inline struct physical_page *zone_page(struct physical_zone *zone,
					      uint32_t pfn)
{
	return &zone->pages[pfn - zone->start];
}

/* Callers serialize zone access and validate PFNs before changing lists. */
void buddy_init(struct physical_zone *zone, uint32_t start, uint32_t end,
		struct physical_page *pages);
void buddy_release_range(struct physical_zone *zone, uint32_t pfn, uint32_t count);
uint32_t buddy_alloc_pages(struct physical_zone *zone, uint32_t count,
			   uint32_t align_pages, uint64_t max_address);

#endif

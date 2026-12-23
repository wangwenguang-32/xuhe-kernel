#ifndef XUHE_PHYSICAL_MEMORY_H
#define XUHE_PHYSICAL_MEMORY_H

#include <stdint.h>
#include <gfp.h>

/* Valid orders are 0..18 (4 KiB..1 GiB), independently within each zone. */
#define PHYSICAL_BUDDY_ORDERS 19U

#define PAGE_ALIGN_DOWN(addr) ((addr) & ~0xFFFU)
#define PAGE_ALIGN_UP(addr) (((addr) + 0xFFFU) & ~0xFFFU)

/* All allocation APIs require GFP placement flags and return physical addresses.
 * count is an exact page count, not a Linux allocation order.
 */
uint32_t alloc_page(gfp_t flags);
uint32_t alloc_pages(uint32_t count, gfp_t flags);
/* Power-of-two page alignment, exclusive physical address ceiling. */
uint32_t alloc_pages_range(uint32_t count, uint32_t align_pages,
			   uint64_t max_address, gfp_t flags);
void free_page(uint32_t addr);
void free_pages(uint32_t start_addr, uint32_t count);

typedef struct {
	uint32_t
		managed_pages; /* Active low/high RAM pages, excludes reservations. */
	uint32_t allocated_pages;
	uint32_t free_pages;
	uint32_t allocation_failures;
	uint32_t invalid_frees;
	uint32_t metadata_pages;
	uint32_t largest_free_pages;
	uint32_t free_blocks[PHYSICAL_BUDDY_ORDERS];
} physical_memory_stats_t;

enum physical_zone_id {
	PHYSICAL_ZONE_NORMAL,
	PHYSICAL_ZONE_HIGHMEM,
	PHYSICAL_ZONE_COUNT
};

typedef struct {
	uint32_t start_pfn;
	uint32_t end_pfn;
	uint32_t free_pages;
	uint32_t allocated_pages;
	uint32_t free_blocks[PHYSICAL_BUDDY_ORDERS];
} physical_zone_stats_t;

int physical_memory_get_zone_stats(enum physical_zone_id zone,
				   physical_zone_stats_t *stats);
/* Atomic validation; live subranges are allowed, shared pages are rejected. */
int free_pages_checked(uint32_t start_addr, uint32_t count);
void physical_memory_get_stats(physical_memory_stats_t *stats);

/* Allocations start with one reference. put() reclaims the last reference. */
int physical_page_get(uint32_t address);
int physical_page_put(uint32_t address);
uint32_t physical_page_refcount(uint32_t address);

/* Import both zones from bootmem. HIGHMEM allocation waits for PKMAP. */
int physical_memory_init(void);

#endif

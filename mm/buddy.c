#include <buddy.h>
#include <paging.h>

#define NO_PAGE 0xffffffffU

void buddy_init(struct physical_zone *zone, uint32_t start, uint32_t end,
		struct physical_page *pages)
{
	uint32_t i;

	zone->start = start;
	zone->end = end;
	zone->pages = pages;
	zone->free_pages = 0;
	zone->allocated_pages = 0;
	for (i = 0; i < PHYSICAL_BUDDY_ORDERS; i++) {
		zone->areas[i].head = NO_PAGE;
		zone->areas[i].blocks = 0;
	}
	for (i = 0; i < end - start; i++)
		pages[i] = (struct physical_page){0};
}

static void free_list_add(struct physical_zone *zone, uint32_t pfn,
			  unsigned int order)
{
	struct free_area *area = &zone->areas[order];

	zone_page(zone, pfn)->state = PAGE_BUDDY;
	zone_page(zone, pfn)->order = order;
	zone_page(zone, pfn)->previous = NO_PAGE;
	zone_page(zone, pfn)->next = area->head;
	if (area->head != NO_PAGE)
		zone_page(zone, area->head)->previous = pfn;
	area->head = pfn;
	area->blocks++;
}

static void free_list_remove(struct physical_zone *zone, uint32_t pfn,
			     unsigned int order)
{
	struct physical_page *page = zone_page(zone, pfn);
	struct free_area *area = &zone->areas[order];

	if (page->previous == NO_PAGE)
		area->head = page->next;
	else
		zone_page(zone, page->previous)->next = page->next;
	if (page->next != NO_PAGE)
		zone_page(zone, page->next)->previous = page->previous;
	page->state = PAGE_RESERVED;
	area->blocks--;
}

static void release_block(struct physical_zone *zone, uint32_t pfn,
			  unsigned int order)
{
	while (order + 1 < PHYSICAL_BUDDY_ORDERS) {
		uint32_t buddy = pfn ^ (1U << order);

		if (buddy < zone->start || buddy >= zone->end ||
		    zone_page(zone, buddy)->state != PAGE_BUDDY ||
		    zone_page(zone, buddy)->order != order)
			break;
		free_list_remove(zone, buddy, order);
		if (buddy < pfn)
			pfn = buddy;
		order++;
	}
	free_list_add(zone, pfn, order);
}

/* Decompose an exact range into aligned blocks, then merge its buddies. */
void buddy_release_range(struct physical_zone *zone, uint32_t pfn,
			 uint32_t count)
{
	while (count) {
		unsigned int order = 0;

		while (order + 1 < PHYSICAL_BUDDY_ORDERS &&
		       (1U << (order + 1)) <= count &&
		       !(pfn & ((1U << (order + 1)) - 1)))
			order++;
		release_block(zone, pfn, order);
		pfn += 1U << order;
		count -= 1U << order;
	}
}

uint32_t buddy_alloc_pages(struct physical_zone *zone, uint32_t count,
			   uint32_t align_pages, uint64_t max_address)
{
	unsigned int wanted = 0, order;
	uint32_t pfn = NO_PAGE, i;
	uint64_t limit = max_address >> PAGE_SHIFT;

	if (!count || !align_pages || (align_pages & (align_pages - 1)))
		return 0;
	if (count > zone->free_pages ||
	    count > (1U << (PHYSICAL_BUDDY_ORDERS - 1)) ||
	    align_pages > (1U << (PHYSICAL_BUDDY_ORDERS - 1)))
		return 0;
	while ((1U << wanted) < count || (1U << wanted) < align_pages)
		wanted++;
	for (order = wanted; order < PHYSICAL_BUDDY_ORDERS; order++) {
		for (i = zone->areas[order].head; i != NO_PAGE;
		     i = zone_page(zone, i)->next) {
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
		return 0;
	free_list_remove(zone, pfn, order);
	while (order > wanted) {
		order--;
		free_list_add(zone, pfn + (1U << order), order);
	}
	for (i = pfn; i < pfn + count; i++) {
		zone_page(zone, i)->state = PAGE_ALLOCATED;
		zone_page(zone, i)->references = 1;
	}
	/* Keep the existing exact-count and partial-release API. */
	if (count < (1U << wanted))
		buddy_release_range(zone, pfn + count, (1U << wanted) - count);
	zone->free_pages -= count;
	zone->allocated_pages += count;
	return pfn << PAGE_SHIFT;
}

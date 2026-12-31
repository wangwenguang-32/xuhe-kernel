#include <assert.h>
#include <stdlib.h>
#include <direct_map.h>
#include <physical_memory.h>

/* The cache allocates two page ranges. Use page numbers as host handles. */
static void *pages[2];

int host_pages_in_use(void)
{
	return pages[0] || pages[1];
}

uint32_t alloc_pages(uint32_t count, gfp_t flags)
{
	assert(flags == GFP_KERNEL);
	for (uint32_t i = 0; i < 2; i++) {
		if (!pages[i]) {
			pages[i] = calloc(count, PAGE_SIZE);
			assert(pages[i]);
			return (i + 1) * PAGE_SIZE;
		}
	}
	abort();
}

void *direct_map_pointer(uint32_t physical)
{
	assert(physical == PAGE_SIZE || physical == 2 * PAGE_SIZE);
	return pages[physical / PAGE_SIZE - 1];
}

void free_pages(uint32_t physical, uint32_t count)
{
	(void)count;
	free(direct_map_pointer(physical));
	pages[physical / PAGE_SIZE - 1] = NULL;
}

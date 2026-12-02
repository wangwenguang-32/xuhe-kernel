#include <highmem.h>
#include <direct_map.h>
#include <physical_memory.h>
#include <paging.h>
#include <kernel.h>
#include <mm_lock.h>

#define KMAP_SLOTS 16U

static page_table_t kmap_table __attribute__((aligned(4096)));
static struct {
	uint32_t physical;
	uint32_t flags;
} mappings[KMAP_SLOTS];
static uint32_t depth;
static int ready;

int highmem_init(void)
{
	uint32_t index = FIXMAP_START >> 22, i;

	if (ready)
		return 0;
	if (!_pdt || !direct_map_is_ready() || _pdt->entries[index])
		return -1;
	for (i = 0; i < PAGE_TABLE_ENTRIES; i++)
		kmap_table.entries[i] = 0;
	_pdt->entries[index] = ((uint32_t)&kmap_table - PAGE_OFFSET) |
			       PAGE_PRESENT | PAGE_WRITE;
	ready = 1;
	return 0;
}

void *kmap_page(uint32_t physical)
{
	uint32_t flags, address;
	void *pointer;

	if ((physical & 4095U) || !physical_page_refcount(physical))
		return 0;
	pointer = direct_map_pointer(physical);
	if (pointer)
		return pointer;
	flags = mm_irq_save();
	if (!ready || depth == KMAP_SLOTS || physical_page_get(physical)) {
		mm_irq_restore(flags);
		return 0;
	}
	address = FIXMAP_START + depth * PAGE_SIZE;
	mappings[depth].physical = physical;
	mappings[depth].flags = flags;
	kmap_table.entries[depth++] = physical | PAGE_PRESENT | PAGE_WRITE;
	__asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
	/* Keep IRQs disabled until the corresponding high mapping is removed. */
	return (void *)address;
}

int kunmap_page(void *pointer)
{
	uint32_t address = (uint32_t)pointer, physical, flags;

	if (!direct_map_physical(pointer, &physical))
		return 0;
	if (!ready || !depth ||
	    address != FIXMAP_START + (depth - 1) * PAGE_SIZE)
		return -1;
	depth--;
	physical = mappings[depth].physical;
	flags = mappings[depth].flags;
	kmap_table.entries[depth] = 0;
	__asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
	physical_page_put(physical);
	mm_irq_restore(flags);
	return 0;
}

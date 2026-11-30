#include <page_refcount.h>
#include <physical_memory.h>

/* Compatibility entry point: alloc_page(s) already installs reference one. */
void insert_count_node(uint32_t address)
{
	(void)address;
}

uint8_t add_count(uint32_t address)
{
	return physical_page_get(address & ~4095U) == 0;
}

uint8_t del_count(uint32_t address)
{
	return physical_page_put(address & ~4095U) == 0;
}

uint32_t get_count(uint32_t address)
{
	return physical_page_refcount(address & ~4095U);
}

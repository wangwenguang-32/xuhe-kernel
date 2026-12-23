#ifndef XUHE_BOOTMEM_H
#define XUHE_BOOTMEM_H

#include <stdint.h>

#define AddressRangeMemory 1
#define AddressRangeReserved 2
#define AddressRangeACPI 3
#define AddressRangeNVS 4
#define AddressRangeUnusable 5
#define AddressRangeDisabled 6

#define MAX_MAP_NUM 20

struct memory_region {
	uint64_t base_addr;
	uint64_t length;
	unsigned int type;
};

static inline const char *addr_range_type_str(unsigned type)
{
	switch (type) {
	case AddressRangeMemory:
		return "usable";
	case AddressRangeReserved:
		return "reserved";
	case AddressRangeACPI:
		return "acpi";
	case AddressRangeNVS:
		return "nvs";
	case AddressRangeUnusable:
		return "unusable";
	case AddressRangeDisabled:
		return "disabled";
	default:
		return "invalid memory type";
	}
}

struct multiboot_tag_mmap;
void reserve_boot_memory(uint32_t start, uint32_t end);
void setup_mmap(struct multiboot_tag_mmap *tag);

/* Single-threaded startup only. Allocation returns a physical address or 0. */
int bootmem_init(void);
uint32_t bootmem_page_count(void);
uint32_t bootmem_alloc_page(void);
void bootmem_reset_tables(void);
uint32_t bootmem_alloc_metadata(uint32_t count);

/* Stop allocations before the first zone takes ownership of any free page. */
void bootmem_seal(void);
int bootmem_page_used(uint32_t pfn);
void bootmem_destroy(void);

#endif

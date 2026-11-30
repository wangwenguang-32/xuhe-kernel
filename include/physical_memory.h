#ifndef MYOS_PHYSICAL_MEMORY_H
#define MYOS_PHYSICAL_MEMORY_H

#include <stdint.h>

#define AddressRangeMemory 1   // 操作系统可用的内存
#define AddressRangeReserved 2 // 已占用/保留的内存
#define AddressRangeACPI 3     //ACPI解析后可用的内存
#define AddressRangeNVS 4      //ACPI NVS专用内存（不可分配）
#define AddressRangeUnusable 5 //硬件错误导致的不可用内存
#define AddressRangeDisabled 6 //未启用的内存区域

#define MAX_MAP_NUM 20

/* Valid orders are 0..18 (4 KiB..1 GiB); allocation stays in mapped RAM. */
#define PHYSICAL_BUDDY_ORDERS 19U

struct memory_region //memory_region
{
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

#define PAGE_ALIGN_DOWN(addr) ((addr) & ~0xFFFU)
#define PAGE_ALIGN_UP(addr) (((addr) + 0xFFFU) & ~0xFFFU)

uint32_t alloc_page(void);
void free_page(uint32_t addr);

uint32_t alloc_pages(uint32_t count);
/* Exact page count, power-of-two alignment, exclusive address ceiling. */
uint32_t alloc_pages_range(uint32_t count, uint32_t align_pages,
			   uint64_t max_address);
void free_pages(uint32_t start_addr, uint32_t count);

typedef struct {
	uint32_t
		managed_pages; /* Currently accessible allocatable RAM, excludes reservations. */
	uint32_t allocated_pages;
	uint32_t free_pages;
	uint32_t allocation_failures;
	uint32_t invalid_frees;
	uint32_t metadata_pages;
	uint32_t largest_free_pages;
	uint32_t free_blocks[PHYSICAL_BUDDY_ORDERS];
} physical_memory_stats_t;
/* Atomic validation; live subranges are allowed, shared pages are rejected. */
int free_pages_checked(uint32_t start_addr, uint32_t count);
void physical_memory_get_stats(physical_memory_stats_t *stats);

/* Allocations start with one reference. put() reclaims the last reference. */
int physical_page_get(uint32_t address);
int physical_page_put(uint32_t address);
uint32_t physical_page_refcount(uint32_t address);

struct multiboot_tag_mmap;
void reserve_boot_memory(uint32_t start, uint32_t end);
void setup_mmap(struct multiboot_tag_mmap *tag);
int _init_phy_mem(void);
void physical_memory_enable_direct_map(void);

#endif

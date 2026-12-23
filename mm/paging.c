#include <stdint.h>
#include <physical_memory.h>
#include <printf.h>
#include <paging.h>
#include <direct_map.h>
#include <sections.h>
#include <kernel.h>
#include <memory.h>

extern uint32_t page_directory_base[];

page_directory_t *kernel_page_directory DATA;

// 从虚拟地址解析出各部分
void parse_virtual_address(uint32_t virtual_addr, virtual_addr_t *va)
{
	va->page_dir_index = (virtual_addr >> 22) & 0x3FF;
	va->page_table_index = (virtual_addr >> 12) & 0x3FF;
	va->offset = virtual_addr & 0xFFF;
}

// 将虚拟地址映射到物理地址
int map_virtual_to_physical(page_directory_t *pdt, uint32_t virtual_addr,
			    uint32_t physical_addr, uint32_t flags)
{
	if (!pdt)
		return -1;
	if ((virtual_addr | physical_addr) & (PAGE_SIZE - 1))
		return -1;
	virtual_addr_t va;
	parse_virtual_address(virtual_addr, &va);

	if (va.page_dir_index >= PAGE_DIR_ENTRIES) {
		return -1;
	}

	if (!((pdt->entries[va.page_dir_index]) & PAGE_PRESENT)) {
		uint32_t page_table_phys = alloc_page(GFP_KERNEL);
		if (!page_table_phys)
			return -1;
		MEM_ZERO(va(page_table_phys), PAGE_SIZE);
		pdt->entries[va.page_dir_index] = page_table_phys |
						  PAGE_PRESENT | PAGE_WRITE |
						  (flags & PAGE_USER);
	}

	if (va.page_table_index >= PAGE_TABLE_ENTRIES) {
		return -1;
	}

	page_table_t *pt = (page_table_t *)((pdt->entries[va.page_dir_index]) &
					    0xFFFFF000u);
	pdt->entries[va.page_dir_index] |= flags & (PAGE_USER | PAGE_WRITE);
	va(pt)->entries[va.page_table_index] = physical_addr | flags;
	__asm__ volatile("invlpg (%0)" ::"r"(virtual_addr) : "memory");

	return 0;
}

int map_virtual_range_to_physical(page_directory_t *pdt, uint32_t virtual_addr,
				  uint32_t physical_addr, uint32_t page_count,
				  uint32_t flags)
{
	if (!pdt ||
	    (uint64_t)virtual_addr + (uint64_t)page_count * PAGE_SIZE >
		    (1ULL << 32) ||
	    (uint64_t)physical_addr + (uint64_t)page_count * PAGE_SIZE >
		    (1ULL << 32) ||
	    (virtual_addr & (PAGE_SIZE - 1)) ||
	    (physical_addr & (PAGE_SIZE - 1)) || page_count == 0) {
		return -1;
	}
	uint32_t i = 0;

	for (i; i < page_count; ++i) {
		uint32_t vaddr = virtual_addr + i * PAGE_SIZE;
		uint32_t paddr = physical_addr + i * PAGE_SIZE;
		if (map_virtual_to_physical(pdt, vaddr, paddr, flags) != 0) {
			return -1;
		}
	}

	return 0;
}

// 查找虚拟地址对应的物理地址
int translate_virtual_to_physical(page_directory_t *pdt, uint32_t virtual_addr,
				  uint32_t *physical_addr)
{
	if (!pdt)
		return -1;
	virtual_addr_t va;
	parse_virtual_address(virtual_addr, &va);

	if (va.page_dir_index >= PAGE_DIR_ENTRIES) {
		return -1;
	}

	page_entry_t dir_entry = pdt->entries[va.page_dir_index];
	if (!(dir_entry & PAGE_PRESENT)) {
		return -1;
	}

	if (!((pdt->entries[va.page_dir_index]) & PAGE_PRESENT)) {
		return -1;
	}

	if (va.page_table_index >= PAGE_TABLE_ENTRIES) {
		return -1;
	}

	page_table_t *pt = (page_table_t *)((pdt->entries[va.page_dir_index]) &
					    0xFFFFF000u);
	page_entry_t page_entry = va(pt)->entries[va.page_table_index];

	if (!(page_entry & PAGE_PRESENT)) {
		return -1;
	}

	uint32_t phys_page = page_entry & 0xFFFFF000;

	if (!physical_addr)
		return -1;
	*physical_addr = phys_page + va.offset;

	return 0;
}

// 取消虚拟地址映射
int unmap_virtual_address(page_directory_t *pdt, uint32_t virtual_addr)
{
	if (!pdt)
		return -1;
	virtual_addr_t va;
	parse_virtual_address(virtual_addr, &va);

	if (va.page_dir_index >= PAGE_DIR_ENTRIES ||
	    va.page_table_index >= PAGE_TABLE_ENTRIES) {
		return -1;
	}

	if (!((pdt->entries[va.page_dir_index]) & PAGE_PRESENT)) {
		return -1;
	}

	page_table_t *pt = (page_table_t *)((pdt->entries[va.page_dir_index]) &
					    0xFFFFF000u);

	va(pt)->entries[va.page_table_index] = 0;
	__asm__ volatile("invlpg (%0)" ::"r"(virtual_addr) : "memory");

	return 0;
}

int unmap_virtual_address_range(page_directory_t *pdt, uint32_t virtual_addr,
				uint32_t page_count)
{
	uint32_t i = 0;
	for (i; i < page_count; ++i) {
		uint32_t vaddr = virtual_addr + i * PAGE_SIZE;
		if (unmap_virtual_address(pdt, vaddr) != 0) {
			return -1;
		}
	}

	return 0;
}

/* A dedicated directory avoids overwriting boot text or active boot tables. */
static page_directory_t kernel_directory __attribute__((aligned(4096)));
static int paging_ready;

int paging_init(void)
{
	uint32_t physical;
	if (paging_ready)
		return 0;
	MEM_ZERO(&kernel_directory, sizeof(kernel_directory));
	kernel_page_directory = &kernel_directory;
	if (direct_map_build(kernel_page_directory)) {
		kernel_page_directory = 0;
		return -1;
	}
	physical = (uint32_t)&kernel_directory - KERNEL_VIRT_BASE;
	__asm__ volatile("movl %0, %%cr3" ::"r"(physical) : "memory");
	direct_map_activate();
	paging_ready = 1;
	return 0;
}

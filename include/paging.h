#ifndef XUHE_PAGING_H
#define XUHE_PAGING_H

#include <stdint.h>
#define PAGE_SHIFT 12U
#define PAGE_SIZE 4096		// 页大小：4096字节
#define PAGE_DIR_ENTRIES 1024	// 页目录项数
#define PAGE_TABLE_ENTRIES 1024 // 页表项数
#define VIRTUAL_ADDR_BITS 32	// 虚拟地址位数

// 页表项标志位
#define PAGE_PRESENT 0x01  // 页存在位
#define PAGE_WRITE 0x02	   // 写权限位
#define PAGE_USER 0x04	   // 用户模式位
#define PAGE_ACCESSED 0x20 // 访问位
#define PAGE_DIRTY 0x40	   // 脏位
#define PAGE_COW 0x200

#define PAGE_TABLE_MAP_SIZE 0x400000

typedef uint32_t page_entry_t;

typedef struct {
	page_entry_t entries[PAGE_TABLE_ENTRIES];
} page_table_t;

typedef struct {
	page_entry_t entries[PAGE_TABLE_ENTRIES];
} page_directory_t;

typedef struct {
	page_entry_t entries[PAGE_TABLE_ENTRIES];
} table_t;

typedef struct {
	uint32_t page_dir_index : 10;	// 页目录索引 (10位)
	uint32_t page_table_index : 10; // 页表索引 (10位)
	uint32_t offset : 12;		// 页内偏移 (12位)
} virtual_addr_t;

/* Global kernel page directory, accessed through its kernel virtual address.
 * This pointer does not track the active process; CR3 selects the active PGD. */
extern page_directory_t *kernel_page_directory;

void parse_virtual_address(uint32_t virtual_addr, virtual_addr_t *va);
/* Raw mapping helpers do not own target RAM references. Process mappings
 * must use user_vm.h to track ownership, permissions and COW. */
int map_virtual_to_physical(page_directory_t *pdt, uint32_t virtual_addr,
			    uint32_t physical_addr, uint32_t flags);
int translate_virtual_to_physical(page_directory_t *pdt, uint32_t virtual_addr,
				  uint32_t *physical_addr);
int unmap_virtual_address(page_directory_t *pdt, uint32_t virtual_addr);
int map_virtual_range_to_physical(page_directory_t *pdt, uint32_t virtual_addr,
				  uint32_t physical_addr, uint32_t page_count,
				  uint32_t flags);

int paging_init(void);
int unmap_virtual_address_range(page_directory_t *pdt, uint32_t address,
				uint32_t count);

#endif
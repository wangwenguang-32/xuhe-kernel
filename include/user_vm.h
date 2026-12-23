#ifndef XUHE_USER_VM_H
#define XUHE_USER_VM_H

#include <stdint.h>
#include <list.h>
#include <paging.h>

/* VMA permissions are software policy, never hardware PTE flags. */
#define VM_READ 0x01U
#define VM_WRITE 0x02U
#define VM_EXEC 0x04U
#define VM_SHARED 0x08U
#define VM_PRIVATE 0x10U
#define VM_ANON 0x20U
#define VM_FILE 0x40U
#define VM_GROWSDOWN 0x80U
#define USER_SPACE_START 0x00001000U
#define USER_SPACE_END 0xc0000000U
/* One downward-growing user stack: 1 MiB maximum, plus an unmapped guard.
 * Other VMAs must stay below the reserved growth window and its guard page.
 */
#define USER_STACK_START USER_SPACE_END /* Exclusive upper bound. */
#define USER_STACK_END 0xbff00000U      /* Lowest permitted stack page. */
#define USER_STACK_GUARD_START (USER_STACK_END - PAGE_SIZE)
#define USER_STACK_FAULT_SLOP 32U /* Allow push/pusha accesses below user ESP. */
#define USER_HEAP_START 0x08000000U
#define USER_MMAP_START 0x40000000U

#define VM_FAULT_PRESENT 0x01U
#define VM_FAULT_WRITE 0x02U
#define VM_FAULT_USER 0x04U
#define VM_FAULT_RESERVED 0x08U
#define VM_FAULT_INSTRUCTION 0x10U

typedef enum {
	VMA_TYPE_ANON,
	VMA_TYPE_FILE,
	VMA_TYPE_STACK,
	VMA_TYPE_HEAP,
	VMA_TYPE_CODE,
	VMA_TYPE_DATA
} vma_type_t;

typedef struct vm_area {
	uint32_t vm_start;
	uint32_t vm_end; /* Exclusive, page aligned. */
	uint32_t vm_flags;
	vma_type_t vm_type;
	uint32_t vm_file_offset; /* Reserved for future file-backed mappings. */
	list_node_t vm_list;
} vm_area_t;

typedef struct mm_struct {
	page_directory_t *pgd;
	list_node_t vm_area_list;
	uint32_t vm_start;
	uint32_t vm_end;
	uint32_t code_start;
	uint32_t code_end;
	uint32_t data_start;
	uint32_t data_end;
	uint32_t heap_start;
	uint32_t heap_end; /* Byte-granular break; VMA end is rounded up. */
	uint32_t stack_start; /* Current mapped/reserved VMA lower bound. */
	uint32_t stack_end;
	uint32_t vma_count;
} mm_struct_t;

/* UP only. No allocation here sleeps. Low-level VMA lookup/mutation requires
 * serialized callers; returned VMAs are borrowed. No shared mm/thread support.
 * A present user PTE owns one physical-page reference. User page tables are
 * private to each mm; kernel page tables are shared and never freed here.
 */
mm_struct_t *mm_create(void);
void mm_destroy(mm_struct_t *mm); /* Clear user mappings and VMAs; retain pgd. */
void mm_release(mm_struct_t *mm); /* Also free pgd/mm; must be inactive. */
int mm_copy(mm_struct_t *dst, mm_struct_t *src);
vm_area_t *alloc_vma(void);
void free_vma(vm_area_t *vma);
vm_area_t *find_vma(mm_struct_t *mm, uint32_t address);
vm_area_t *find_vma_intersection(mm_struct_t *mm, uint32_t start, uint32_t end);
int insert_vma(mm_struct_t *mm, vm_area_t *vma);
void remove_vma(mm_struct_t *mm, vm_area_t *vma);
void merge_vma(mm_struct_t *mm, vm_area_t *vma);
/* Reserves private anonymous space only; physical pages are allocated on use. */
vm_area_t *vm_alloc(mm_struct_t *mm, uint32_t size, uint32_t flags,
		    vma_type_t type);
int vm_free(mm_struct_t *mm, uint32_t address, uint32_t size);
/* On success mapping takes ownership of the caller's physical-page reference;
 * on failure the caller retains it. flags are PAGE_*, not VM_*.
 */
int vm_map_page(mm_struct_t *mm, uint32_t address, uint32_t physical,
		uint32_t flags);
int vm_unmap_page(mm_struct_t *mm, uint32_t address);
int vm_unmap_range(mm_struct_t *mm, uint32_t address, uint32_t size);
int vm_brk(mm_struct_t *mm, uint32_t new_break);
uint32_t vm_get_brk(mm_struct_t *mm);
int vm_check_range(mm_struct_t *mm, uint32_t address, uint32_t size);
int vm_handle_fault(mm_struct_t *mm, uint32_t address, uint32_t error,
		    uint32_t user_sp);
/* Resolve demand/COW pages for kernel copies. user_sp is the ESP saved on
 * CPL3 entry; passing zero disables growth outside existing VMAs.
 */
int vm_resolve_user_page(mm_struct_t *mm, uint32_t address, int writable,
			 uint32_t user_sp, uint32_t *physical);
#endif

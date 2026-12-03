#include <process.h>
#include <physical_memory.h>
#include <heap.h>
#include <kernel.h>
#include <printf.h>
#include <highmem.h>
#include <direct_map.h>

#define INIT_ENTRY 0x08048000U
#define INIT_STACK_PAGE 0xbffff000U
extern const uint8_t user_init_start[], user_init_end[];
extern void enter_user_init(void);

int prepare_user_init(task_t *task)
{
	uint32_t directory = 0, code = 0, stack = 0, i;
	uint8_t *code_pointer;
	uint32_t length = user_init_end - user_init_start;
	mm_struct_t *mm = (void *)kzalloc(sizeof(*mm));
	if (!mm || !length || length > PAGE_SIZE) {
		kfree(mm);
		return -1;
	}
	directory = alloc_page(GFP_KERNEL);
	code = alloc_page(GFP_HIGHUSER | __GFP_ZERO);
	stack = alloc_page(GFP_HIGHUSER | __GFP_ZERO);
	if (!directory || !code || !stack)
		goto failed;
	mm->pgd = (void *)(directory + PAGE_OFFSET);
	for (i = 0; i < PAGE_DIR_ENTRIES; i++)
		mm->pgd->entries[i] = 0;
	for (i = PAGE_OFFSET >> 22; i < PAGE_DIR_ENTRIES; i++)
		mm->pgd->entries[i] = _pdt->entries[i];
	code_pointer = kmap_page(code);
	if (!code_pointer)
		goto failed;
	for (i = 0; i < length; i++)
		code_pointer[i] = user_init_start[i];
	kunmap_page(code_pointer);
	if (map_virtual_to_physical(mm->pgd, INIT_ENTRY, code,
				    PAGE_PRESENT | PAGE_USER) ||
	    map_virtual_to_physical(mm->pgd, INIT_STACK_PAGE, stack,
				    PAGE_PRESENT | PAGE_WRITE | PAGE_USER))
		goto failed_tables;
	INIT_LIST_HEAD(&mm->vm_area_list);
	mm->code_start = INIT_ENTRY;
	mm->code_end = INIT_ENTRY + length;
	mm->stack_start = INIT_STACK_PAGE;
	mm->stack_end = INIT_STACK_PAGE + PAGE_SIZE;
	task->mm = mm;
	return 0;
failed_tables:
	for (i = 0; i < (PAGE_OFFSET >> 22); i++)
		if (mm->pgd->entries[i] & PAGE_PRESENT)
			free_page(mm->pgd->entries[i] & ~4095U);
failed:
	if (directory)
		free_page(directory);
	if (code)
		free_page(code);
	if (stack)
		free_page(stack);
	kfree(mm);
	return -1;
}

static int check_user_init(void)
{
	uint32_t cr3, pde, pte, physical, i;
	uint32_t length = user_init_end - user_init_start;
	uint8_t *code;
	page_directory_t *directory = current->mm->pgd;
	uint32_t *table;

	__asm__ volatile("movl %%cr3, %0" : "=r"(cr3));
	printf("[user-entry v2] CR3=0x%x expected=0x%x\n",
	       cr3, (uint32_t)directory - PAGE_OFFSET);
	if ((cr3 & ~4095U) != (uint32_t)directory - PAGE_OFFSET)
		return -1;
	pde = directory->entries[INIT_ENTRY >> 22];
	printf("[user-entry v2] code PDE=0x%x\n", pde);
	if ((pde & (PAGE_PRESENT | PAGE_USER)) !=
	    (PAGE_PRESENT | PAGE_USER) || (pde & 0x80U))
		return -1;
	table = direct_map_pointer(pde & ~4095U);
	if (!table)
		return -1;
	pte = table[(INIT_ENTRY >> 12) & 1023U];
	printf("[user-entry v2] code PTE=0x%x length=%u\n", pte, length);
	if ((pte & (PAGE_PRESENT | PAGE_USER)) !=
	    (PAGE_PRESENT | PAGE_USER) || !length || length > PAGE_SIZE)
		return -1;
	code = kmap_page(pte & ~4095U);
	if (!code)
		return -1;
	for (i = 0; i < length && code[i] == user_init_start[i]; i++)
		;
	kunmap_page(code);
	if (i != length) {
		printf("[user-entry v2] code mismatch at byte %u\n", i);
		return -1;
	}
	pde = directory->entries[INIT_STACK_PAGE >> 22];
	if ((pde & 7U) != 7U || (pde & 0x80U))
		return -1;
	table = direct_map_pointer(pde & ~4095U);
	if (!table)
		return -1;
	pte = table[(INIT_STACK_PAGE >> 12) & 1023U];
	printf("[user-entry v2] stack PDE=0x%x PTE=0x%x\n", pde, pte);
	physical = pte & ~4095U;
	if ((pte & 7U) != 7U || !physical_page_refcount(physical))
		return -1;
	printf("[user-entry v2] image verified; next instruction enters ring 3.\n");
	return 0;
}

void init_main(void *argument)
{
	(void)argument;
	printf("[task] Entering user init, pid=%d\n", current->pid);
	__asm__ volatile("cli" ::: "memory");
	if (check_user_init()) {
		printf("[user-entry v2] validation FAILED.\n");
		for (;;)
			__asm__ volatile("hlt");
	}
	enter_user_init();
	for (;;)
		__asm__ volatile("cli; hlt");
}

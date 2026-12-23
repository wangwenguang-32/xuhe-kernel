#include <process.h>
#include <physical_memory.h>
#include <kernel.h>
#include <printf.h>
#include <highmem.h>
#include <direct_map.h>

#define INIT_ENTRY 0x08048000U
#define INIT_STACK_PAGE (USER_STACK_START - PAGE_SIZE)
extern const uint8_t user_init_start[], user_init_end[];
extern void enter_user_init(void);

static int register_init_area(mm_struct_t *mm, uint32_t start,
			      uint32_t flags, vma_type_t type)
{
	vm_area_t *vma = alloc_vma();

	if (!vma)
		return -1;
	vma->vm_start = start;
	vma->vm_end = start + PAGE_SIZE;
	vma->vm_flags = flags | VM_PRIVATE | VM_ANON;
	vma->vm_type = type;
	if (insert_vma(mm, vma)) {
		free_vma(vma);
		return -1;
	}
	return 0;
}

int prepare_user_init(task_t *task)
{
	uint32_t code = 0, stack = 0, i;
	uint8_t *code_pointer;
	uint32_t length = user_init_end - user_init_start;
	mm_struct_t *mm;

	if (!task || !length || length > PAGE_SIZE)
		return -1;
	mm = mm_create();
	if (!mm)
		return -1;
	if (register_init_area(mm, INIT_ENTRY, VM_READ | VM_EXEC, VMA_TYPE_CODE) ||
	    register_init_area(mm, INIT_STACK_PAGE,
			       VM_READ | VM_WRITE | VM_GROWSDOWN, VMA_TYPE_STACK))
		goto failed;
	code = alloc_page(GFP_HIGHUSER | __GFP_ZERO);
	stack = alloc_page(GFP_HIGHUSER | __GFP_ZERO);
	if (!code || !stack)
		goto failed;
	code_pointer = kmap_page(code);
	if (!code_pointer)
		goto failed;
	for (i = 0; i < length; i++)
		code_pointer[i] = user_init_start[i];
	kunmap_page(code_pointer);
	if (vm_map_page(mm, INIT_ENTRY, code, PAGE_PRESENT | PAGE_USER))
		goto failed;
	code = 0; /* The PTE now owns this reference. */
	if (vm_map_page(mm, INIT_STACK_PAGE, stack,
			PAGE_PRESENT | PAGE_WRITE | PAGE_USER))
		goto failed;
	stack = 0;
	mm->code_start = INIT_ENTRY;
	mm->code_end = INIT_ENTRY + length;
	mm->heap_start = INIT_ENTRY + PAGE_SIZE;
	mm->heap_end = mm->heap_start;
	mm->stack_start = INIT_STACK_PAGE;
	mm->stack_end = INIT_STACK_PAGE + PAGE_SIZE;
	task->mm = mm;
	return 0;
failed:
	if (code)
		physical_page_put(code);
	if (stack)
		physical_page_put(stack);
	mm_release(mm);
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
	if ((cr3 & ~4095U) != (uint32_t)directory - PAGE_OFFSET)
		return -1;
	pde = directory->entries[INIT_ENTRY >> 22];
	if ((pde & (PAGE_PRESENT | PAGE_USER)) !=
	    (PAGE_PRESENT | PAGE_USER) || (pde & 0x80U))
		return -1;
	table = direct_map_pointer(pde & ~4095U);
	if (!table)
		return -1;
	pte = table[(INIT_ENTRY >> 12) & 1023U];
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
		printf("[init] user code mismatch at byte %u\n", i);
		return -1;
	}
	pde = directory->entries[INIT_STACK_PAGE >> 22];
	if ((pde & 7U) != 7U || (pde & 0x80U))
		return -1;
	table = direct_map_pointer(pde & ~4095U);
	if (!table)
		return -1;
	pte = table[(INIT_STACK_PAGE >> 12) & 1023U];
	physical = pte & ~4095U;
	if ((pte & 7U) != 7U || !physical_page_refcount(physical))
		return -1;
	return 0;
}

void init_main(void *argument)
{
	(void)argument;
	printf("[task] Entering user init, pid=%d\n", current->pid);
	__asm__ volatile("cli" ::: "memory");
	if (check_user_init()) {
		printf("[init] user entry validation failed.\n");
		for (;;)
			__asm__ volatile("hlt");
	}
	enter_user_init();
	for (;;)
		__asm__ volatile("cli; hlt");
}

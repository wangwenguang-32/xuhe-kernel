#include <user_vm.h>
#include <physical_memory.h>
#include <direct_map.h>
#include <highmem.h>
#include <heap.h>
#include <irqflags.h>

#define PAGE_MASK (~(PAGE_SIZE - 1U))
#define USER_DIRECTORY_ENTRIES (USER_SPACE_END >> 22)
#define VM_ACCESS_MASK (VM_READ | VM_WRITE | VM_EXEC)
#define VM_PRIVATE_ANON (VM_PRIVATE | VM_ANON)

static void invalidate_page(uint32_t address)
{
	__asm__ volatile("invlpg (%0)" :: "r"(address) : "memory");
}

static int valid_mm(mm_struct_t *mm)
{
	return mm && mm->pgd && mm->pgd != kernel_page_directory;
}

static int valid_range(uint32_t address, uint32_t size)
{
	return address >= USER_SPACE_START && address < USER_SPACE_END &&
	       !(address & (PAGE_SIZE - 1U)) && size &&
	       !(size & (PAGE_SIZE - 1U)) && size <= USER_SPACE_END - address;
}

static int private_anon(uint32_t flags)
{
	return (flags & VM_PRIVATE_ANON) == VM_PRIVATE_ANON &&
	       !(flags & ~(VM_ACCESS_MASK | VM_PRIVATE_ANON | VM_GROWSDOWN));
}

/* Page tables always reside in directly mapped low memory. */
static uint32_t *user_table(mm_struct_t *mm, uint32_t address)
{
	uint32_t entry;

	if (!valid_mm(mm) || address >= USER_SPACE_END)
		return 0;
	entry = mm->pgd->entries[address >> 22];
	if ((entry & (PAGE_PRESENT | PAGE_USER | PAGE_WRITE)) !=
	    (PAGE_PRESENT | PAGE_USER | PAGE_WRITE) || (entry & 0x80U))
		return 0;
	return direct_map_pointer(entry & PAGE_MASK);
}

static uint32_t *user_pte(mm_struct_t *mm, uint32_t address)
{
	uint32_t *table = user_table(mm, address);

	return table ? &table[(address >> 12) & 1023U] : 0;
}

mm_struct_t *mm_create(void)
{
	mm_struct_t *mm;
	uint32_t physical, i;

	if (!kernel_page_directory)
		return 0;
	mm = (void *)kzalloc(sizeof(*mm));
	if (!mm)
		return 0;
	INIT_LIST_HEAD(&mm->vm_area_list);
	physical = alloc_page(GFP_KERNEL | __GFP_ZERO);
	if (!physical) {
		kfree(mm);
		return 0;
	}
	mm->pgd = direct_map_pointer(physical);
	for (i = USER_DIRECTORY_ENTRIES; i < PAGE_DIR_ENTRIES; i++)
		mm->pgd->entries[i] = kernel_page_directory->entries[i];
	mm->vm_start = USER_SPACE_START;
	mm->vm_end = USER_SPACE_END;
	return mm;
}

vm_area_t *alloc_vma(void)
{
	vm_area_t *vma = (void *)kzalloc(sizeof(*vma));

	if (vma)
		INIT_LIST_HEAD(&vma->vm_list);
	return vma;
}

void free_vma(vm_area_t *vma)
{
	kfree(vma);
}

vm_area_t *find_vma(mm_struct_t *mm, uint32_t address)
{
	list_node_t *node;
	vm_area_t *vma;

	if (!mm)
		return 0;
	for (node = mm->vm_area_list.next; node != &mm->vm_area_list;
	     node = node->next) {
		vma = list_entry(node, vm_area_t, vm_list);
		if (address < vma->vm_start)
			break;
		if (address < vma->vm_end)
			return vma;
	}
	return 0;
}

vm_area_t *find_vma_intersection(mm_struct_t *mm, uint32_t start, uint32_t end)
{
	list_node_t *node;
	vm_area_t *vma;

	if (!mm || start >= end)
		return 0;
	for (node = mm->vm_area_list.next; node != &mm->vm_area_list;
	     node = node->next) {
		vma = list_entry(node, vm_area_t, vm_list);
		if (vma->vm_start >= end)
			break;
		if (vma->vm_end > start)
			return vma;
	}
	return 0;
}

int insert_vma(mm_struct_t *mm, vm_area_t *vma)
{
	list_node_t *node;
	vm_area_t *other;

	if (!valid_mm(mm) || !vma || vma->vm_end <= vma->vm_start ||
	    !valid_range(vma->vm_start, vma->vm_end - vma->vm_start) ||
	    !private_anon(vma->vm_flags) ||
	    find_vma_intersection(mm, vma->vm_start, vma->vm_end))
		return -1;
	if ((vma->vm_flags & VM_GROWSDOWN) && vma->vm_type != VMA_TYPE_STACK)
		return -1;
	if (vma->vm_type == VMA_TYPE_STACK) {
		if (vma->vm_start < USER_STACK_END ||
		    vma->vm_end != USER_STACK_START ||
		    (vma->vm_flags & (VM_READ | VM_WRITE)) != (VM_READ | VM_WRITE))
			return -1;
	} else if (vma->vm_end > USER_STACK_GUARD_START) {
		return -1;
	}
	for (node = mm->vm_area_list.next; node != &mm->vm_area_list;
	     node = node->next) {
		other = list_entry(node, vm_area_t, vm_list);
		if (vma->vm_start < other->vm_start)
			break;
	}
	list_add_tail(&vma->vm_list, node);
	mm->vma_count++;
	return 0;
}

void remove_vma(mm_struct_t *mm, vm_area_t *vma)
{
	list_del_init(&vma->vm_list);
	mm->vma_count--;
}

void merge_vma(mm_struct_t *mm, vm_area_t *vma)
{
	vm_area_t *next;

	/* Only anonymous allocation regions may be merged. Heap/code/stack
	 * boundaries have independent meaning even with identical permissions.
	 */
	if (!mm || !vma || vma->vm_type != VMA_TYPE_ANON)
		return;
	if (vma->vm_list.prev != &mm->vm_area_list) {
		next = list_entry(vma->vm_list.prev, vm_area_t, vm_list);
		if (next->vm_end == vma->vm_start &&
		    next->vm_flags == vma->vm_flags &&
		    next->vm_type == vma->vm_type) {
			next->vm_end = vma->vm_end;
			remove_vma(mm, vma);
			free_vma(vma);
			vma = next;
		}
	}
	if (vma->vm_list.next == &mm->vm_area_list)
		return;
	next = list_entry(vma->vm_list.next, vm_area_t, vm_list);
	if (vma->vm_end == next->vm_start &&
	    vma->vm_flags == next->vm_flags && next->vm_type == vma->vm_type) {
		vma->vm_end = next->vm_end;
		remove_vma(mm, next);
		free_vma(next);
	}
}

vm_area_t *vm_alloc(mm_struct_t *mm, uint32_t size, uint32_t flags, vma_type_t type)
{
	uint32_t irq, start = USER_MMAP_START;
	list_node_t *node;
	vm_area_t *vma, *other;

	if (!valid_mm(mm) || !size || size > USER_STACK_GUARD_START - start ||
	    !private_anon(flags) || (flags & VM_GROWSDOWN) ||
	    type != VMA_TYPE_ANON)
		return 0;
	size = PAGE_ALIGN_UP(size);
	irq = local_irq_save();
	for (node = mm->vm_area_list.next; node != &mm->vm_area_list;
	     node = node->next) {
		other = list_entry(node, vm_area_t, vm_list);
		if (other->vm_start >= USER_STACK_GUARD_START)
			break;
		if (other->vm_end <= start)
			continue;
		if (other->vm_start >= start && other->vm_start - start >= size)
			break;
		start = other->vm_end;
	}
	vma = 0;
	if (start > USER_STACK_GUARD_START ||
	    size > USER_STACK_GUARD_START - start)
		goto out;
	vma = alloc_vma();
	if (!vma)
		goto out;
	vma->vm_start = start;
	vma->vm_end = start + size;
	vma->vm_flags = flags;
	vma->vm_type = type;
	if (insert_vma(mm, vma)) {
		free_vma(vma);
		vma = 0;
	}
out:
	local_irq_restore(irq);
	return vma;
}

static int map_page(mm_struct_t *mm, uint32_t address, uint32_t physical,
		    uint32_t flags)
{
	vm_area_t *vma = find_vma(mm, address);
	uint32_t *table, index = address >> 22, allocated;

	if (!valid_mm(mm) || !valid_range(address, PAGE_SIZE) || !vma ||
	    !physical || (physical & (PAGE_SIZE - 1U)) ||
	    !physical_page_refcount(physical) ||
	    (flags & ~(PAGE_PRESENT | PAGE_USER | PAGE_WRITE | PAGE_COW)) ||
	    ((flags & (PAGE_WRITE | PAGE_COW)) && !(vma->vm_flags & VM_WRITE)) ||
	    ((flags & (PAGE_WRITE | PAGE_COW)) == (PAGE_WRITE | PAGE_COW)))
		return -1;
	table = user_table(mm, address);
	if (!table) {
		if (mm->pgd->entries[index])
			return -1;
		allocated = alloc_page(GFP_KERNEL | __GFP_ZERO);
		if (!allocated)
			return -1;
		table = direct_map_pointer(allocated);
		mm->pgd->entries[index] = allocated | PAGE_PRESENT | PAGE_WRITE |
					   PAGE_USER;
	}
	index = (address >> 12) & 1023U;
	if (table[index])
		return -1;
	table[index] = physical | flags | PAGE_PRESENT | PAGE_USER;
	invalidate_page(address);
	return 0;
}

int vm_map_page(mm_struct_t *mm, uint32_t address, uint32_t physical,
		uint32_t flags)
{
	uint32_t irq = local_irq_save();
	int result = map_page(mm, address, physical, flags);

	local_irq_restore(irq);
	return result;
}

static void unmap_page(mm_struct_t *mm, uint32_t address)
{
	uint32_t *table = user_table(mm, address);
	uint32_t index = (address >> 12) & 1023U, entry, i;

	if (!table || !(table[index] & PAGE_PRESENT))
		return;
	entry = table[index];
	table[index] = 0;
	invalidate_page(address);
	physical_page_put(entry & PAGE_MASK);
	for (i = 0; i < PAGE_TABLE_ENTRIES; i++)
		if (table[i])
			return;
	entry = mm->pgd->entries[address >> 22];
	mm->pgd->entries[address >> 22] = 0;
	physical_page_put(entry & PAGE_MASK);
}

int vm_unmap_page(mm_struct_t *mm, uint32_t address)
{
	uint32_t irq;

	if (!valid_mm(mm) || !valid_range(address, PAGE_SIZE))
		return -1;
	irq = local_irq_save();
	unmap_page(mm, address);
	local_irq_restore(irq);
	return 0;
}

int vm_unmap_range(mm_struct_t *mm, uint32_t address, uint32_t size)
{
	uint32_t irq, end;

	if (!valid_mm(mm) || !valid_range(address, size))
		return -1;
	irq = local_irq_save();
	end = address + size;
	for (; address < end; address += PAGE_SIZE)
		unmap_page(mm, address);
	local_irq_restore(irq);
	return 0;
}

int vm_free(mm_struct_t *mm, uint32_t address, uint32_t size)
{
	uint32_t irq, end, start, limit;
	vm_area_t *vma, *split = 0;
	list_node_t *node, *next;

	if (!valid_mm(mm) || !size || size > USER_SPACE_END ||
	    !valid_range(address, PAGE_ALIGN_UP(size)))
		return -1;
	end = address + PAGE_ALIGN_UP(size);
	irq = local_irq_save();
	vma = find_vma(mm, address);
	/* Reserve a possible split before changing any PTE or VMA. */
	if (vma && vma->vm_start < address && vma->vm_end > end) {
		split = alloc_vma();
		if (!split) {
			local_irq_restore(irq);
			return -1;
		}
	}
	for (node = mm->vm_area_list.next; node != &mm->vm_area_list;
	     node = next) {
		next = node->next;
		vma = list_entry(node, vm_area_t, vm_list);
		if (vma->vm_start >= end)
			break;
		if (vma->vm_end <= address)
			continue;
		start = vma->vm_start > address ? vma->vm_start : address;
		limit = vma->vm_end < end ? vma->vm_end : end;
		vm_unmap_range(mm, start, limit - start);
		if (start == vma->vm_start && limit == vma->vm_end) {
			remove_vma(mm, vma);
			free_vma(vma);
		} else if (start == vma->vm_start) {
			vma->vm_file_offset += limit - vma->vm_start;
			vma->vm_start = limit;
		} else if (limit == vma->vm_end) {
			vma->vm_end = start;
		} else {
			*split = *vma;
			INIT_LIST_HEAD(&split->vm_list);
			split->vm_start = limit;
			split->vm_file_offset += limit - vma->vm_start;
			vma->vm_end = start;
			list_add(&split->vm_list, &vma->vm_list);
			mm->vma_count++;
			split = 0;
		}
	}
	free_vma(split);
	local_irq_restore(irq);
	return 0;
}

int vm_brk(mm_struct_t *mm, uint32_t new_break)
{
	uint32_t irq, old_end, new_end;
	vm_area_t *heap;
	int result = -1;

	if (!valid_mm(mm) || mm->heap_start < USER_SPACE_START ||
	    (mm->heap_start & (PAGE_SIZE - 1U)) ||
	    new_break < mm->heap_start || new_break > USER_STACK_GUARD_START)
		return -1;
	irq = local_irq_save();
	old_end = PAGE_ALIGN_UP(mm->heap_end);
	new_end = PAGE_ALIGN_UP(new_break);
	heap = find_vma(mm, mm->heap_start);
	if (heap && heap->vm_type != VMA_TYPE_HEAP)
		goto out;
	if (new_end > old_end) {
		if (find_vma_intersection(mm, old_end, new_end))
			goto out;
		if (!heap) {
			heap = alloc_vma();
			if (!heap)
				goto out;
			heap->vm_start = mm->heap_start;
			heap->vm_end = new_end;
			heap->vm_flags = VM_READ | VM_WRITE | VM_PRIVATE_ANON;
			heap->vm_type = VMA_TYPE_HEAP;
			if (insert_vma(mm, heap)) {
				free_vma(heap);
				goto out;
			}
		} else {
			heap->vm_end = new_end;
		}
	} else if (new_end < old_end) {
		vm_unmap_range(mm, new_end, old_end - new_end);
		if (heap) {
			if (new_end == mm->heap_start) {
				remove_vma(mm, heap);
				free_vma(heap);
			} else {
				heap->vm_end = new_end;
			}
		}
	}
	mm->heap_end = new_break;
	result = 0;
out:
	local_irq_restore(irq);
	return result;
}

uint32_t vm_get_brk(mm_struct_t *mm)
{
	return mm ? mm->heap_end : 0;
}

int vm_check_range(mm_struct_t *mm, uint32_t address, uint32_t size)
{
	vm_area_t *vma;
	uint32_t take;

	if (!valid_mm(mm) || address < USER_SPACE_START ||
	    address >= USER_SPACE_END || size > USER_SPACE_END - address)
		return 0;
	while (size) {
		vma = find_vma(mm, address);
		if (!vma)
			return 0;
		take = vma->vm_end - address;
		if (take > size)
			take = size;
		address += take;
		size -= take;
	}
	return 1;
}

/* Resolve COW through temporary kernel aliases, including high-memory pages. */
static int copy_on_write(uint32_t *pte, uint32_t address)
{
	uint32_t old = *pte & PAGE_MASK, physical, i;
	uint8_t *source, *target;

	if (!physical_page_refcount(old))
		return -1;
	if (physical_page_refcount(old) == 1) {
		*pte = (*pte | PAGE_WRITE) & ~PAGE_COW;
		invalidate_page(address);
		return 0;
	}
	physical = alloc_page(GFP_HIGHUSER);
	if (!physical)
		return -1;
	source = kmap_page(old);
	if (!source) {
		physical_page_put(physical);
		return -1;
	}
	target = kmap_page(physical);
	if (!target) {
		kunmap_page(source);
		physical_page_put(physical);
		return -1;
	}
	for (i = 0; i < PAGE_SIZE; i++)
		target[i] = source[i];
	kunmap_page(target);
	kunmap_page(source);
	*pte = physical | PAGE_PRESENT | PAGE_USER | PAGE_WRITE;
	invalidate_page(address);
	physical_page_put(old);
	return 0;
}

/* Return a growth candidate without changing metadata. Only a real stack
 * pointer authorizes new stack addresses; arbitrary user-copy pointers do not.
 */
static vm_area_t *stack_for_growth(mm_struct_t *mm, uint32_t address,
				   uint32_t access, uint32_t user_sp)
{
	vm_area_t *stack;
	uint32_t start = address & PAGE_MASK, *pte;

	if (address < USER_STACK_END || address >= USER_STACK_START ||
	    user_sp < USER_STACK_END || user_sp > USER_STACK_START ||
	    (address < user_sp && user_sp - address > USER_STACK_FAULT_SLOP) ||
	    access == VM_EXEC)
		return 0;
	stack = find_vma(mm, mm->stack_start);
	if (!stack || stack->vm_type != VMA_TYPE_STACK ||
	    !(stack->vm_flags & VM_GROWSDOWN) ||
	    !(stack->vm_flags & access) || !private_anon(stack->vm_flags) ||
	    stack->vm_start != mm->stack_start ||
	    stack->vm_end != mm->stack_end || stack->vm_end != USER_STACK_START ||
	    address >= stack->vm_start)
		return 0;
	/* Leave at least one unmapped page below the new stack boundary. */
	if (find_vma_intersection(mm, start - PAGE_SIZE, stack->vm_start))
		return 0;
	pte = user_pte(mm, address);
	if (pte && *pte)
		return 0;
	return stack;
}

static int resolve_page(mm_struct_t *mm, uint32_t address, uint32_t access,
			uint32_t user_sp, uint32_t *physical)
{
	vm_area_t *vma;
	uint32_t *pte, page, old_start = 0;
	uint32_t flags = PAGE_PRESENT | PAGE_USER;
	int mapped = 0;

	if (!valid_mm(mm))
		return -1;
	vma = find_vma(mm, address);
	if (!vma) {
		vma = stack_for_growth(mm, address, access, user_sp);
		if (!vma)
			return -1;
		old_start = vma->vm_start;
		vma->vm_start = address & PAGE_MASK;
		mm->stack_start = vma->vm_start;
	}
	if (!(vma->vm_flags & access))
		goto failed;
	pte = user_pte(mm, address);
	if (!pte || !(*pte & PAGE_PRESENT)) {
		if (!private_anon(vma->vm_flags))
			goto failed;
		page = alloc_page(GFP_HIGHUSER | __GFP_ZERO);
		if (!page)
			goto failed;
		if (vma->vm_flags & VM_WRITE)
			flags |= PAGE_WRITE;
		if (map_page(mm, address & PAGE_MASK, page, flags)) {
			physical_page_put(page);
			goto failed;
		}
		mapped = 1;
		pte = user_pte(mm, address);
	}
	if (!(*pte & PAGE_USER))
		goto failed;
	if (access == VM_WRITE && !(*pte & PAGE_WRITE)) {
		if (!(*pte & PAGE_COW) || !(vma->vm_flags & VM_PRIVATE) ||
		    copy_on_write(pte, address))
			goto failed;
	}
	if (!physical_page_refcount(*pte & PAGE_MASK))
		goto failed;
	*physical = (*pte & PAGE_MASK) | (address & (PAGE_SIZE - 1U));
	return 0;
failed:
	if (old_start) {
		if (mapped)
			unmap_page(mm, address & PAGE_MASK);
		vma->vm_start = old_start;
		mm->stack_start = old_start;
	}
	return -1;
}

int vm_resolve_user_page(mm_struct_t *mm, uint32_t address, int writable,
			 uint32_t user_sp, uint32_t *physical)
{
	uint32_t irq;
	int result;

	if (!physical || address < USER_SPACE_START || address >= USER_SPACE_END)
		return -1;
	irq = local_irq_save();
	result = resolve_page(mm, address, writable ? VM_WRITE : VM_READ,
			      user_sp, physical);
	local_irq_restore(irq);
	return result;
}

int vm_handle_fault(mm_struct_t *mm, uint32_t address, uint32_t error,
		    uint32_t user_sp)
{
	uint32_t irq, physical, *pte;
	uint32_t access = error & VM_FAULT_WRITE ? VM_WRITE : VM_READ;
	int result = -1;

	if (!(error & VM_FAULT_USER) || (error & VM_FAULT_RESERVED) ||
	    address < USER_SPACE_START || address >= USER_SPACE_END)
		return -1;
	if (error & VM_FAULT_INSTRUCTION)
		access = VM_EXEC;
	irq = local_irq_save();
	pte = user_pte(mm, address);
	/* Present-page protection faults are only recoverable as COW writes. */
	if ((error & VM_FAULT_PRESENT) &&
	    (!(error & VM_FAULT_WRITE) || !pte ||
	     ((*pte & (PAGE_PRESENT | PAGE_COW)) != (PAGE_PRESENT | PAGE_COW))))
		goto out;
	result = resolve_page(mm, address, access, user_sp, &physical);
out:
	local_irq_restore(irq);
	return result;
}

void mm_destroy(mm_struct_t *mm)
{
	uint32_t irq, i, j, entry, *table;
	list_node_t *node;
	vm_area_t *vma;

	if (!valid_mm(mm))
		return;
	irq = local_irq_save();
	/* Scan PTEs, not just VMAs: even partial creation/copy failures release
	 * every owned reference. Never touch shared kernel PDEs.
	 */
	for (i = 0; i < USER_DIRECTORY_ENTRIES; i++) {
		entry = mm->pgd->entries[i];
		if (!(entry & PAGE_PRESENT))
			continue;
		table = direct_map_pointer(entry & PAGE_MASK);
		for (j = 0; j < PAGE_TABLE_ENTRIES; j++) {
			if (!(table[j] & PAGE_PRESENT))
				continue;
			physical_page_put(table[j] & PAGE_MASK);
			table[j] = 0;
			invalidate_page((i << 22) | (j << 12));
		}
		mm->pgd->entries[i] = 0;
		physical_page_put(entry & PAGE_MASK);
	}
	while (!list_empty(&mm->vm_area_list)) {
		node = mm->vm_area_list.next;
		vma = list_entry(node, vm_area_t, vm_list);
		remove_vma(mm, vma);
		free_vma(vma);
	}
	mm->heap_end = mm->heap_start;
	local_irq_restore(irq);
}

void mm_release(mm_struct_t *mm)
{
	uint32_t physical;

	if (!valid_mm(mm))
		return;
	mm_destroy(mm);
	if (!direct_map_physical(mm->pgd, &physical))
		physical_page_put(physical);
	kfree(mm);
}

int mm_copy(mm_struct_t *dst, mm_struct_t *src)
{
	uint32_t irq, address, entry, flags, *pte;
	list_node_t *node;
	vm_area_t *vma, *copy;

	if (!valid_mm(dst) || !valid_mm(src) || dst == src || dst->vma_count)
		return -1;
	irq = local_irq_save();
	for (node = src->vm_area_list.next; node != &src->vm_area_list;
	     node = node->next) {
		vma = list_entry(node, vm_area_t, vm_list);
		copy = alloc_vma();
		if (!copy)
			goto failed;
		*copy = *vma;
		INIT_LIST_HEAD(&copy->vm_list);
		if (insert_vma(dst, copy)) {
			free_vma(copy);
			goto failed;
		}
		for (address = vma->vm_start; address < vma->vm_end;
		     address += PAGE_SIZE) {
			pte = user_pte(src, address);
			if (!pte || !(*pte & PAGE_PRESENT))
				continue;
			entry = *pte;
			flags = entry & (PAGE_PRESENT | PAGE_USER |
					 PAGE_WRITE | PAGE_COW);
			if (vma->vm_flags & VM_WRITE)
				flags = (flags & ~PAGE_WRITE) | PAGE_COW;
			if (physical_page_get(entry & PAGE_MASK))
				goto failed;
			if (map_page(dst, address, entry & PAGE_MASK, flags)) {
				physical_page_put(entry & PAGE_MASK);
				goto failed;
			}
		}
	}
	/* Commit parent write protection only after all fallible child work. */
	for (node = src->vm_area_list.next; node != &src->vm_area_list;
	     node = node->next) {
		vma = list_entry(node, vm_area_t, vm_list);
		if (!(vma->vm_flags & VM_WRITE))
			continue;
		for (address = vma->vm_start; address < vma->vm_end;
		     address += PAGE_SIZE) {
			pte = user_pte(src, address);
			if (pte && (*pte & PAGE_PRESENT)) {
				*pte = (*pte & ~PAGE_WRITE) | PAGE_COW;
				invalidate_page(address);
			}
		}
	}
	dst->code_start = src->code_start;
	dst->code_end = src->code_end;
	dst->data_start = src->data_start;
	dst->data_end = src->data_end;
	dst->heap_start = src->heap_start;
	dst->heap_end = src->heap_end;
	dst->stack_start = src->stack_start;
	dst->stack_end = src->stack_end;
	local_irq_restore(irq);
	return 0;
failed:
	mm_destroy(dst);
	local_irq_restore(irq);
	return -1;
}

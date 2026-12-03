#include <syscall.h>
#include <process.h>
#include <vfs.h>
#include <heap.h>
#include <kernel.h>
#include <direct_map.h>
#include <highmem.h>
#include <physical_memory.h>
#include <vga.h>
#include <mm_lock.h>

#define ERR_FAULT -14
#define ERR_BAD_FD -9
#define IO_LIMIT 4096U

/* Resolve user pages through their kernel aliases; never dereference a user
 * pointer in kernel mode. Demand paging/COW are not implemented here. */
static int user_page(uint32_t address, int writable, uint32_t *physical)
{
	uint32_t pde, pte, mask = PAGE_PRESENT | PAGE_USER;
	if (!current || !current->mm || !current->mm->pgd ||
	    address >= PAGE_OFFSET)
		return -1;
	if (writable)
		mask |= PAGE_WRITE;
	pde = current->mm->pgd->entries[address >> 22];
	if ((pde & mask) != mask || (pde & 0x80U))
		return -1;
	uint32_t *table = direct_map_pointer(pde & ~4095U);
	if (!table)
		return -1;
	pte = table[(address >> 12) & 1023U];
	if ((pte & mask) != mask)
		return -1;
	*physical = (pte & ~4095U) | (address & 4095U);
	return physical_page_refcount(*physical & ~4095U) ? 0 : -1;
}
static int user_range(uint32_t address, uint32_t size, int writable)
{
	if (!address || address >= PAGE_OFFSET || size > PAGE_OFFSET - address)
		return -1;
	while (size) {
		uint32_t physical, take = 4096U - (address & 4095U);
		if (take > size)
			take = size;
		if (user_page(address, writable, &physical))
			return -1;
		address += take;
		size -= take;
	}
	return 0;
}
static int copy_user(uint32_t address, uint8_t *buffer, uint32_t size,
		     int to_user)
{
	while (size) {
		uint32_t physical, take = 4096U - (address & 4095U);
		if (take > size)
			take = size;
		uint8_t *base, *alias;
		if (user_page(address, to_user, &physical))
			return -1;
		base = kmap_page(physical & ~4095U);
		if (!base)
			return -1;
		alias = base + (physical & 4095U);
		for (uint32_t i = 0; i < take; i++) {
			if (to_user)
				alias[i] = buffer[i];
			else
				buffer[i] = alias[i];
		}
		kunmap_page(base);
		address += take;
		buffer += take;
		size -= take;
	}
	return 0;
}
int32_t sys_open(uint32_t address, uint32_t flags)
{
	char path[VFS_PATH_MAX];
	uint32_t fd, i;
	if (!current)
		return ERR_BAD_FD;
	for (i = 0; i < sizeof(path); i++) {
		if (address >= PAGE_OFFSET || i >= PAGE_OFFSET - address)
			return ERR_FAULT;
		uint32_t physical;
		uint8_t *source;
		if (user_page(address + i, 0, &physical))
			return ERR_FAULT;
		source = kmap_page(physical & ~4095U);
		if (!source)
			return ERR_FAULT;
		path[i] = source[physical & 4095U];
		kunmap_page(source);
		if (!path[i])
			break;
	}
	if (i == sizeof(path))
		return VFS_ERR_INVALID;
	for (fd = 0; fd < TASK_MAX_FILES && current->files[fd]; fd++)
		;
	if (fd == TASK_MAX_FILES)
		return VFS_ERR_NO_SPACE;
	vfs_file_t *file;
	int result = vfs_open(path, flags, &file);
	if (result)
		return result;
	current->files[fd] = file;
	return fd;
}
static int32_t file_io(uint32_t fd, uint32_t address, uint32_t count, int write)
{
	if (!current || fd >= TASK_MAX_FILES || !current->files[fd])
		return ERR_BAD_FD;
	if (count > 0x7fffffffU)
		return VFS_ERR_INVALID;
	if (!count)
		return 0;
	if (count > IO_LIMIT)
		count = IO_LIMIT;
	if (user_range(address, count, !write))
		return ERR_FAULT;
	uint8_t *buffer = (void *)kmalloc(count);
	if (!buffer)
		return VFS_ERR_NO_SPACE;
	if (write && copy_user(address, buffer, count, 0)) {
		kfree(buffer);
		return ERR_FAULT;
	}
	int32_t result = write ? vfs_write(current->files[fd], buffer, count)
			       : vfs_read(current->files[fd], buffer, count);
	if (!write && result > 0 && (uint32_t)result <= count &&
	    copy_user(address, buffer, result, 1))
		result = ERR_FAULT;
	kfree(buffer);
	return result;
}
int32_t sys_read(uint32_t fd, uint32_t address, uint32_t count)
{
	return file_io(fd, address, count, 0);
}
int32_t sys_write(uint32_t fd, uint32_t address, uint32_t count)
{
	return file_io(fd, address, count, 1);
}
int32_t sys_close(uint32_t fd)
{
	if (!current || fd >= TASK_MAX_FILES || !current->files[fd])
		return ERR_BAD_FD;
	int result = vfs_close(current->files[fd]);
	if (!result)
		current->files[fd] = 0;
	return result;
}

/* Debug console path: validated user copy, then VGA; no file or fd lookup. */
int32_t sys_console_write(uint32_t address, uint32_t count)
{
	uint8_t buffer[128];
	uint32_t done = 0;

	if (count > IO_LIMIT)
		return -22;
	if (!count)
		return 0;
	if (user_range(address, count, 0))
		return ERR_FAULT;
	while (done < count) {
		uint32_t take = count - done, flags, i;

		if (take > sizeof(buffer))
			take = sizeof(buffer);
		if (copy_user(address + done, buffer, take, 0))
			return done ? (int32_t)done : ERR_FAULT;
		flags = mm_irq_save();
		for (i = 0; i < take; i++)
			vga_putchar(buffer[i]);
		mm_irq_restore(flags);
		done += take;
	}
	return done;
}

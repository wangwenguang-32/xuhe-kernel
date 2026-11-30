#include <syscall.h>
#include <process.h>
#include <vfs.h>
#include <heap.h>
#include <kernel.h>
#include <direct_map.h>

#define ERR_FAULT -14
#define ERR_BAD_FD -9
#define IO_LIMIT 4096U

/* Resolve user pages through their kernel aliases; never dereference a user
 * pointer in kernel mode. Demand paging/COW are not implemented here. */
static uint8_t *user_page(uint32_t address, int writable)
{
	uint32_t pde, pte, mask = PAGE_PRESENT | PAGE_USER;
	if (!current || !current->mm || !current->mm->pgd ||
	    address >= PAGE_OFFSET)
		return 0;
	if (writable)
		mask |= PAGE_WRITE;
	pde = current->mm->pgd->entries[address >> 22];
	if ((pde & mask) != mask || (pde & 0x80U))
		return 0;
	uint32_t *table = direct_map_pointer(pde & ~4095U);
	if (!table)
		return 0;
	pte = table[(address >> 12) & 1023U];
	if ((pte & mask) != mask)
		return 0;
	return direct_map_pointer((pte & ~4095U) | (address & 4095U));
}
static int user_range(uint32_t address, uint32_t size, int writable)
{
	if (!address || address >= PAGE_OFFSET || size > PAGE_OFFSET - address)
		return -1;
	while (size) {
		uint32_t take = 4096U - (address & 4095U);
		if (take > size)
			take = size;
		if (!user_page(address, writable))
			return -1;
		address += take;
		size -= take;
	}
	return 0;
}
static void copy_user(uint32_t address, uint8_t *buffer, uint32_t size,
		      int to_user)
{
	while (size) {
		uint32_t take = 4096U - (address & 4095U);
		if (take > size)
			take = size;
		uint8_t *alias = user_page(address, to_user);
		for (uint32_t i = 0; i < take; i++) {
			if (to_user)
				alias[i] = buffer[i];
			else
				buffer[i] = alias[i];
		}
		address += take;
		buffer += take;
		size -= take;
	}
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
		uint8_t *source = user_page(address + i, 0);
		if (!source)
			return ERR_FAULT;
		path[i] = *source;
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
	if (write)
		copy_user(address, buffer, count, 0);
	int32_t result = write ? vfs_write(current->files[fd], buffer, count)
			       : vfs_read(current->files[fd], buffer, count);
	if (!write && result > 0 && (uint32_t)result <= count)
		copy_user(address, buffer, result, 1);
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

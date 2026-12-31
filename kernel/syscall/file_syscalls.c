#include <syscall.h>
#include <uapi/stat.h>
#include <process.h>
#include <vfs.h>
#include <heap.h>
#include <kernel.h>
#include <highmem.h>
#include <vga.h>
#include <irqflags.h>

#define ERR_FAULT -14
#define ERR_BAD_FD -9
#define IO_LIMIT 4096U

/* Kernel copies use the same VMA permission/demand/COW path as user faults. */
static int user_page(uint32_t address, int writable, uint32_t *physical)
{
	if (!current)
		return -1;
	return vm_resolve_user_page(current->mm, address, writable,
				    current->user_stack_pointer, physical);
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

/* Stop at the terminator even if the next user page is unmapped. */
static int copy_user_path(uint32_t address, char path[VFS_PATH_MAX])
{
	uint32_t i;

	if (!address)
		return ERR_FAULT;
	for (i = 0; i < VFS_PATH_MAX; i++, address++) {
		if (address >= PAGE_OFFSET ||
		    copy_user(address, (uint8_t *)&path[i], 1, 0))
			return ERR_FAULT;
		if (!path[i])
			return 0;
	}
	return VFS_ERR_INVALID;
}

int32_t sys_open(uint32_t address, uint32_t flags)
{
	char path[VFS_PATH_MAX];
	vfs_file_t *file;
	uint32_t fd;
	int result;

	if (!current)
		return ERR_BAD_FD;
	result = copy_user_path(address, path);
	if (result)
		return result;
	for (fd = 0; fd < TASK_MAX_FILES && current->files[fd]; fd++)
		;
	if (fd == TASK_MAX_FILES)
		return VFS_ERR_NO_SPACE;
	result = vfs_open(path, flags, &file);
	if (result)
		return result;
	current->files[fd] = file;
	return fd;
}

_Static_assert(sizeof(struct xuhe_stat) == XUHE_STAT_SIZE, "stat ABI size");
_Static_assert(VFS_INODE_REGULAR == XUHE_STAT_REGULAR &&
		       VFS_INODE_DIRECTORY == XUHE_STAT_DIRECTORY &&
		       VFS_INODE_CHARACTER == XUHE_STAT_CHARACTER &&
		       VFS_INODE_BLOCK == XUHE_STAT_BLOCK,
	       "stat ABI inode types");

/* Remove the unused marker once the first stat handler calls this helper. */
static int __attribute__((unused)) copy_stat_to_user(uint32_t address,
						     const vfs_stat_t *info)
{
	struct xuhe_stat out;

	if (user_range(address, sizeof(out), 1))
		return ERR_FAULT;
	out.st_ino = info->number;
	out.st_size = info->size;
	out.st_blocks = info->blocks;
	out.st_atime = info->atime;
	out.st_mtime = info->mtime;
	out.st_ctime = info->ctime;
	out.st_type = info->type;
	out.st_mode = info->mode;
	out.st_uid = info->uid;
	out.st_gid = info->gid;
	out.st_nlink = info->links;
	out.st_dev = info->device;
	out.st_rdev = info->rdev;
	out.reserved = 0;
	if (copy_user(address, (uint8_t *)&out, sizeof(out), 1))
		return ERR_FAULT;
	return 0;
}

int32_t sys_fstat(uint32_t fd, uint32_t address)
{
	/* TODO 1: Check current, fd bounds and the slot in that order.
	 * Return ERR_BAD_FD for a missing handle. Use vfs_fstat() with a
	 * local vfs_stat_t. Only call copy_stat_to_user() on success.
	 */
	(void)fd;
	(void)address;
	return SYS_ERR_NOT_IMPLEMENTED;
}

int32_t sys_stat(uint32_t user_path, uint32_t address)
{
	/* TODO 2: Copy the path with copy_user_path() into a VFS_PATH_MAX
	 * kernel buffer. Query vfs_stat() and return copy_stat_to_user()
	 * on success. Propagate each error without opening the path.
	 */
	(void)user_path;
	(void)address;
	return SYS_ERR_NOT_IMPLEMENTED;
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
		flags = local_irq_save();
		for (i = 0; i < take; i++)
			vga_putchar(buffer[i]);
		local_irq_restore(flags);
		done += take;
	}
	return done;
}

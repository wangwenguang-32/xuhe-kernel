#include <vfs.h>
#include <char_device.h>
#include <block_device.h>
/* Device type is resolved at open; duplicate char/block names are ambiguous. */
static int open_device(void *context, const char *path, uint32_t flags,
		       vfs_file_t *file)
{
	(void)context;
	if (flags & (VFS_CREATE | VFS_TRUNCATE))
		return VFS_ERR_ACCESS;
	if (!path || *path++ != '/' || !*path)
		return VFS_ERR_NOT_FOUND;
	for (const char *p = path; *p; p++)
		if (*p == '/')
			return VFS_ERR_NOT_FOUND;
	char_device_t *character = char_device_find(path);
	block_device_t *block = blk_device_find(path);
	if (character && block)
		return VFS_ERR_INVALID;
	if (character) {
		file->private_data = character;
		file->device_kind = 1;
		return 0;
	}
	if (block) {
		file->private_data = block;
		file->device_kind = 2;
		return 0;
	}
	return VFS_ERR_NOT_FOUND;
}
static int32_t device_io(vfs_file_t *file, void *buffer, uint32_t size,
			 int write)
{
	if (file->device_kind == 1) {
		char_device_t *device = file->private_data;
		int32_t result =
			write ? char_write(device->device_id, buffer, size)
			      : char_read(device->device_id, buffer, size);
		return result == CHAR_ERR_AGAIN ? VFS_ERR_AGAIN : result;
	}
	block_device_t *device = file->private_data;
	uint64_t offset = file->position;
	if ((offset & 511U) || (size & 511U))
		return VFS_ERR_INVALID;
	if (offset / 512 >= device->sectors)
		return write ? VFS_ERR_NO_SPACE : 0;
	if (size / 512 > device->sectors - offset / 512)
		return VFS_ERR_INVALID;
	int result = write ? blk_write_device(device, offset / 512, buffer,
					      size / 512)
			   : blk_read_device(device, offset / 512, buffer,
					     size / 512);
	if (result)
		return result;
	file->position += size;
	return size;
}
static int32_t read_device(vfs_file_t *file, void *buffer, uint32_t size)
{
	return device_io(file, buffer, size, 0);
}
static int32_t write_device(vfs_file_t *file, const void *buffer, uint32_t size)
{
	return device_io(file, (void *)buffer, size, 1);
}
static int sync_devices(void *context)
{
	(void)context;
	return blk_device_count() ? blk_sync() : 0;
}
const vfs_operations_t devfs_operations = {
	open_device, read_device, write_device, 0, sync_devices, 0};

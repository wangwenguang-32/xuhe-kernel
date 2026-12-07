#include <vfs.h>
#include <char_device.h>
#include <block_device.h>

/* Registries and operation tables live permanently: no unplug/unregister. */
static int32_t character_result(int32_t result)
{
	if (result >= 0)
		return result;
	switch (result) {
	case CHAR_ERR_INVALID:
		return VFS_ERR_INVALID;
	case CHAR_ERR_NO_DEVICE:
		return VFS_ERR_NOT_FOUND;
	case CHAR_ERR_UNSUPPORTED:
		return VFS_ERR_UNSUPPORTED;
	case CHAR_ERR_AGAIN:
		return VFS_ERR_AGAIN;
	case CHAR_ERR_EXISTS:
		return VFS_ERR_EXISTS;
	case CHAR_ERR_NO_SPACE:
		return VFS_ERR_NO_SPACE;
	default:
		return VFS_ERR_IO;
	}
}

static int32_t character_read(vfs_file_t *file, void *buffer, uint32_t size)
{
	char_device_t *device = file->private_data;

	if (!device->operations->read)
		return VFS_ERR_UNSUPPORTED;
	return character_result(device->operations->read(device, buffer, size));
}

static int32_t character_write(vfs_file_t *file, const void *buffer,
			       uint32_t size)
{
	char_device_t *device = file->private_data;

	if (!device->operations->write)
		return VFS_ERR_UNSUPPORTED;
	return character_result(device->operations->write(device, buffer, size));
}

static int32_t block_io(vfs_file_t *file, void *buffer, uint32_t size,
			int write)
{
	block_device_t *device = file->private_data;
	uint64_t lba = file->position >> 9;
	uint32_t count = size >> 9;
	int error;

	if ((file->position & (BLK_SECTOR_SIZE - 1)) ||
	    (size & (BLK_SECTOR_SIZE - 1)))
		return VFS_ERR_INVALID;
	if (lba >= device->sectors)
		return write ? VFS_ERR_NO_SPACE : 0;
	if (count > device->sectors - lba)
		return VFS_ERR_INVALID;
	/* The block layer owns cache handling and partition offsets. */
	if (write)
		error = blk_write_device(device, lba, buffer, count);
	else
		error = blk_read_device(device, lba, buffer, count);
	if (error)
		return VFS_ERR_IO;
	file->position += size;
	return size;
}

static int32_t block_read(vfs_file_t *file, void *buffer, uint32_t size)
{
	return block_io(file, buffer, size, 0);
}

static int32_t block_write(vfs_file_t *file, const void *buffer,
			   uint32_t size)
{
	return block_io(file, (void *)buffer, size, 1);
}

/* All device handles enter here; inode type selects the IO adapter. */
static int32_t read_device(vfs_file_t *file, void *buffer, uint32_t size)
{
	switch (file->inode->type) {
	case VFS_INODE_CHARACTER:
		return character_read(file, buffer, size);
	case VFS_INODE_BLOCK:
		return block_read(file, buffer, size);
	default:
		return VFS_ERR_UNSUPPORTED;
	}
}

static int32_t write_device(vfs_file_t *file, const void *buffer, uint32_t size)
{
	switch (file->inode->type) {
	case VFS_INODE_CHARACTER:
		return character_write(file, buffer, size);
	case VFS_INODE_BLOCK:
		return block_write(file, buffer, size);
	default:
		return VFS_ERR_UNSUPPORTED;
	}
}

/* Bind once at open. Do not use inode->private_data: it belongs to its FS. */
static int devfs_open_inode(vfs_inode_t *inode, uint32_t flags, vfs_file_t *file)
{
	char_device_t *character;
	block_device_t *block;

	if (!inode || !file || inode->i_rdev == DEVICE_ID_INVALID)
		return VFS_ERR_INVALID;
	if (flags & (VFS_CREATE | VFS_TRUNCATE))
		return VFS_ERR_ACCESS;
	if (inode->type == VFS_INODE_CHARACTER) {
		character = char_device_lookup(inode->i_rdev);
		if (!character || !character->operations)
			return VFS_ERR_NOT_FOUND;
		file->private_data = character;
		file->seekable = 0;
	} else if (inode->type == VFS_INODE_BLOCK) {
		block = blk_device_lookup(inode->i_rdev);
		if (!block || !block->operations)
			return VFS_ERR_NOT_FOUND;
		if (block->sector_size != BLK_SECTOR_SIZE ||
		    block->sectors > (~0ULL >> 9))
			return VFS_ERR_UNSUPPORTED;
		file->private_data = block;
		file->seekable = 1;
	} else {
		return VFS_ERR_INVALID;
	}
	file->inode = inode;
	return 0;
}

/* Borrowed until open takes a reference. Registry objects are permanent. */
#define DEVFS_INODES 64U
static vfs_inode_t device_inodes[DEVFS_INODES];
static const struct vfs_inode_operations directory_operations;
static vfs_inode_t root = {
	.number = 1,
	.type = VFS_INODE_DIRECTORY,
	.mode = 0755,
	.links = 1,
	.operations = &directory_operations,
};

static int device_inode(uint32_t type, device_id_t id, uint64_t size, vfs_inode_t **result)
{
	vfs_inode_t *free_inode = 0;
	uint32_t i;

	for (i = 0; i < DEVFS_INODES; i++) {
		vfs_inode_t *inode = &device_inodes[i];

		if (inode->type == type && inode->i_rdev == id) {
			*result = inode;
			return 0;
		}
		if (!inode->references && !free_inode)
			free_inode = inode;
	}
	if (!free_inode)
		return VFS_ERR_NO_SPACE;
	*free_inode = (vfs_inode_t){0};
	/* Character and block numbers belong to separate namespaces. */
	free_inode->number = ((uint64_t)type << 32) | id;
	free_inode->type = type;
	free_inode->mode = 0600;
	free_inode->links = 1;
	free_inode->i_rdev = id;
	free_inode->size = size;
	*result = free_inode;
	return 0;
}

/* Lookup supplies metadata; devfs_open_inode binds the device by i_rdev. */
static int lookup(vfs_inode_t *directory, const char *name,
		  vfs_inode_t **result)
{
	char_device_t *character;
	block_device_t *block;
	const char *p;

	if (!result)
		return VFS_ERR_INVALID;
	*result = 0;
	if (directory != &root)
		return VFS_ERR_NOT_DIRECTORY;
	if (!name || !*name)
		return VFS_ERR_NOT_FOUND;
	for (p = name; *p; p++)
		if (*p == '/')
			return VFS_ERR_NOT_FOUND;
	character = char_device_find(name);
	block = blk_device_find(name);
	if (character && block)
		return VFS_ERR_INVALID;
	if (character)
		return device_inode(VFS_INODE_CHARACTER, character->device_id,
				    0, result);
	if (block) {
		if (block->sector_size != BLK_SECTOR_SIZE ||
		    block->sectors > (~0ULL >> 9))
			return VFS_ERR_UNSUPPORTED;
		return device_inode(VFS_INODE_BLOCK, block->device_id,
				    block->sectors << 9, result);
	}
	return VFS_ERR_NOT_FOUND;
}

static vfs_inode_t *root_inode(void *context)
{
	(void)context;
	return &root;
}

/* DEVFS has a flat namespace; all paths are relative to its mount. */
static int open_device(void *context, const char *path, uint32_t flags,
		       vfs_file_t *file)
{
	vfs_inode_t *inode;
	char name[VFS_PATH_MAX];
	uint32_t length = 0;
	int error;

	if (!path || *path != '/' || !file)
		return VFS_ERR_INVALID;
	while (*path == '/')
		path++;
	if (!*path)
		return VFS_ERR_BUSY;
	while (*path && *path != '/') {
		if (length == VFS_PATH_MAX - 1)
			return VFS_ERR_INVALID;
		name[length++] = *path++;
	}
	name[length] = 0;
	error = lookup(root_inode(context), name, &inode);
	if (error)
		return error;
	while (*path == '/')
		path++;
	if (*path)
		return VFS_ERR_NOT_DIRECTORY;
	return devfs_open_inode(inode, flags, file);
}

static int sync_devices(void *context)
{
	(void)context;
	return blk_device_count() ? blk_sync() : 0;
}

static const struct vfs_inode_operations directory_operations = {
	.lookup = lookup,
};

const vfs_operations_t devfs_operations = {
	.root = root_inode,
	.open = open_device,
	.read = read_device,
	.write = write_device,
	.sync = sync_devices,
};

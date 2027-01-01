#include <vfs.h>
#include <char_device.h>
#include <block_device.h>

#define DEVFS_INODES 64U
static vfs_inode_t device_inodes[DEVFS_INODES];

static int lookup(vfs_inode_t *directory, const char *name, vfs_inode_t **result);
static int open_device(vfs_superblock_t *super, const char *path, uint32_t flags, vfs_file_t *file);
static int devfs_readdir(vfs_file_t *file, vfs_dirent_t *entry);
static int read_device(vfs_file_t *file, void *buffer, uint32_t size);
static int write_device(vfs_file_t *file, const void *buffer, uint32_t size);
static int seek_device(vfs_file_t *file, uint64_t position);
static void close_device(vfs_file_t *file);
static int sync_devices(vfs_superblock_t *super);

static const struct vfs_inode_operations directory_operations = {
	.lookup = lookup,
};

static const struct vfs_super_operations devfs_super_operations = {
	.sync = sync_devices,
};

static const struct vfs_file_operations devfs_file_operations = {
	.open = open_device,
	.close = close_device,
	.readdir = devfs_readdir,
	.read = read_device,
	.write = write_device,
	.seek = seek_device,
};

static vfs_inode_t root = {
	.super = &devfs_superblock,
	.number = 1,
	.type = VFS_INODE_DIRECTORY,
	.mode = 0755,
	.links = 1,
	.operations = &directory_operations,
};

vfs_superblock_t devfs_superblock = {
	.root = &root,
	.operations = &devfs_super_operations,
	.file_ops = &devfs_file_operations,
};

static int devfs_get_sb(device_id_t device, uint32_t flags,
			vfs_superblock_t **result)
{
	if (!result || device != DEVICE_ID_INVALID || flags)
		return VFS_ERR_INVALID;
	*result = &devfs_superblock;
	return 0;
}

static file_system_type_t devfs_type = {
	.name = "devfs",
	.get_sb = devfs_get_sb,
};

int devfs_mount(const char *path)
{
	vfs_superblock_t *sb;
	int error;

	error = register_filesystem(&devfs_type);
	if (error)
		return error;
	error = devfs_type.get_sb(DEVICE_ID_INVALID, 0, &sb);
	if (!error)
		error = register_super(&devfs_type, sb);
	if (error)
		goto remove_type;

	error = vfs_mount(path, sb);
	if (!error)
		return 0;
	unregister_super(sb);
remove_type:
	unregister_filesystem(&devfs_type);
	return error;
}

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

static int32_t block_read(vfs_file_t *file, void *buffer, uint32_t size)
{
	block_device_t *device = file->inode->block_device;
	uint64_t lba = file->position >> 9;
	uint32_t count = size >> 9;
	int error;

	if ((file->position & (BLK_SECTOR_SIZE - 1)) ||
	    (size & (BLK_SECTOR_SIZE - 1)))
		return VFS_ERR_INVALID;
	if (lba >= device->sectors)
		return 0;
	if (count > device->sectors - lba)
		return VFS_ERR_INVALID;
	error = blk_read_device(device, lba, buffer, count);
	if (error)
		return VFS_ERR_IO;
	file->position += size;
	return size;
}

static int32_t block_write(vfs_file_t *file, const void *buffer,
			   uint32_t size)
{
	block_device_t *device = file->inode->block_device;
	uint64_t lba = file->position >> 9;
	uint32_t count = size >> 9;
	int error;

	if ((file->position & (BLK_SECTOR_SIZE - 1)) ||
	    (size & (BLK_SECTOR_SIZE - 1)))
		return VFS_ERR_INVALID;
	if (lba >= device->sectors)
		return VFS_ERR_NO_SPACE;
	if (count > device->sectors - lba)
		return VFS_ERR_INVALID;
	/* The block layer owns cache handling and partition offsets. */
	error = blk_write_device(device, lba, buffer, count);
	if (error)
		return VFS_ERR_IO;
	file->position += size;
	return size;
}

/* All device handles enter here; inode type selects the IO adapter. */
static int32_t read_device(vfs_file_t *file, void *buffer, uint32_t size)
{
	int32_t result;

	switch (file->inode->type) {
	case VFS_INODE_CHARACTER:
		result = char_read_device(file->inode->char_device, buffer, size);
		return character_result(result);
	case VFS_INODE_BLOCK:
		return block_read(file, buffer, size);
	default:
		return VFS_ERR_UNSUPPORTED;
	}
}

static int32_t write_device(vfs_file_t *file, const void *buffer, uint32_t size)
{
	int32_t result;

	switch (file->inode->type) {
	case VFS_INODE_CHARACTER:
		result = char_write_device(file->inode->char_device, buffer, size);
		return character_result(result);
	case VFS_INODE_BLOCK:
		return block_write(file, buffer, size);
	default:
		return VFS_ERR_UNSUPPORTED;
	}
}

static int device_inode(uint32_t type, device_id_t id, uint64_t size, vfs_inode_t **result)
{
	vfs_inode_t *free_inode = 0;
	uint32_t i;

	for (i = 0; i < DEVFS_INODES; i++) {
		vfs_inode_t *inode = &device_inodes[i];

		if (inode->type == type && inode->i_rdev == id) {
			/* An idle ID may have been reassigned to a new interface. */
			if (!inode->references) {
				inode->size = size;
				inode->char_device = 0;
			}
			*result = inode;
			return 0;
		}
		if (!inode->references && !free_inode)
			free_inode = inode;
	}
	if (!free_inode)
		return VFS_ERR_NO_SPACE;
	*free_inode = (vfs_inode_t){0};
	/* Preserve the DevFS inode format. i_rdev alone holds the device ID. */
	free_inode->number = ((uint64_t)type << 32) | id;
	free_inode->super = &devfs_superblock;
	free_inode->type = type;
	free_inode->mode = 0600;
	free_inode->links = 1;
	free_inode->i_rdev = id;
	free_inode->size = size;
	*result = free_inode;
	return 0;
}

/* Lookup and directory iteration use the same metadata. Binding is deferred
 * to devfs_open_inode() so stat and readdir need no open file. */
static int inode_for_device(char_device_t *character, block_device_t *block,
			    vfs_inode_t **result)
{
	if (character)
		return device_inode(VFS_INODE_CHARACTER, character->device_id,
				    0, result);
	if (!block)
		return VFS_ERR_NOT_FOUND;
	if (block->sector_size != BLK_SECTOR_SIZE ||
	    block->sectors > (~0ULL >> 9))
		return VFS_ERR_UNSUPPORTED;
	return device_inode(VFS_INODE_BLOCK, block->device_id,
			    block->sectors << 9, result);
}

static int lookup(vfs_inode_t *directory, const char *name,
		  vfs_inode_t **result)
{
	char_device_t *character;
	block_device_t *block = 0;

	if (!result)
		return VFS_ERR_INVALID;
	*result = 0;
	if (directory != &root)
		return VFS_ERR_NOT_DIRECTORY;
	character = char_device_find(name);
	if (!character)
		block = blk_device_find(name);
	return inode_for_device(character, block, result);
}

/* Preserve the /dev ordering even when a disk was registered first. */
static int devfs_readdir(vfs_file_t *file, vfs_dirent_t *entry)
{
	char_device_t *character = 0;
	block_device_t *block = 0;
	const char *name;
	vfs_inode_t *inode;
	uint32_t characters, index;
	uint32_t length = 0;
	int result;

	characters = char_device_count();
	if (file->position >= characters + blk_device_count())
		return 0;
	index = (uint32_t)file->position;
	if (index < characters)
		character = char_device_get(index);
	else
		block = blk_device_get(index - characters);
	if (!character && !block)
		return VFS_ERR_IO;
	name = character ? character->name : block->name;
	while (length < sizeof(entry->name) && name[length])
		length++;
	if (length == sizeof(entry->name))
		return VFS_ERR_INVALID;

	result = inode_for_device(character, block, &inode);
	if (result)
		return result;
	entry->number = inode->number;
	entry->type = inode->type;
	for (uint32_t i = 0; i <= length; i++)
		entry->name[i] = name[i];
	file->position++;
	return 1;
}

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
		if (char_device_get_ref(character))
			return VFS_ERR_BUSY;
		inode->char_device = character;
	} else if (inode->type == VFS_INODE_BLOCK) {
		block = blk_device_lookup(inode->i_rdev);
		if (!block || !block->operations)
			return VFS_ERR_NOT_FOUND;
		if (block->sector_size != BLK_SECTOR_SIZE ||
		    block->sectors > (~0ULL >> 9))
			return VFS_ERR_UNSUPPORTED;
		if (blk_device_get_ref(block))
			return VFS_ERR_BUSY;
		inode->block_device = block;
	} else {
		return VFS_ERR_INVALID;
	}
	file->inode = inode;
	return 0;
}

/* Each open file holds one device reference, shared by duplicate handles. */
static void close_device(vfs_file_t *file)
{
	vfs_inode_t *inode = file->inode;

	if (inode->type == VFS_INODE_CHARACTER)
		char_device_put_ref(inode->char_device);
	else if (inode->type == VFS_INODE_BLOCK)
		blk_device_put_ref(inode->block_device);
}

/* DEVFS has a flat namespace; all paths are relative to its mount. */
static int open_device(vfs_superblock_t *super, const char *path,
		       uint32_t flags, vfs_file_t *file)
{
	vfs_inode_t *inode;
	char name[VFS_PATH_MAX];
	uint32_t length = 0;
	int error;

	if (!path || *path != '/' || !file)
		return VFS_ERR_INVALID;
	while (*path == '/')
		path++;
	if (!*path) {
		if (flags != VFS_READ)
			return VFS_ERR_ACCESS;
		file->inode = super->root;
		return 0;
	}
	while (*path && *path != '/') {
		if (length == VFS_PATH_MAX - 1)
			return VFS_ERR_INVALID;
		name[length++] = *path++;
	}
	name[length] = 0;
	error = lookup(super->root, name, &inode);
	if (error)
		return error;
	while (*path == '/')
		path++;
	if (*path)
		return VFS_ERR_NOT_DIRECTORY;
	return devfs_open_inode(inode, flags, file);
}

static int seek_device(vfs_file_t *file, uint64_t position)
{
	if (file->inode->type == VFS_INODE_BLOCK) {
		if (position & (BLK_SECTOR_SIZE - 1))
			return VFS_ERR_INVALID;
	} else if (file->inode->type == VFS_INODE_DIRECTORY) {
		if (position != 0)
			return VFS_ERR_INVALID;
	} else {
		return VFS_ERR_UNSUPPORTED;
	}

	file->position = position;
	return 0;
}

static int sync_devices(vfs_superblock_t *super)
{
	(void)super;
	if (!blk_device_count())
		return 0;

	if (blk_sync())
		return VFS_ERR_IO;

	return 0;
}

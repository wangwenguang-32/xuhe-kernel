#include "vfs_internal.h"
#include <slab.h>

/* Buckets validate handles without dereferencing a freed slab object.
 * Chains grow on demand. The bucket count does not limit open files.
 */
#define FILE_BUCKETS 64U
static vfs_file_t *open_files[FILE_BUCKETS];
static struct kmem_cache file_cache;

int vfs_file_cache_init(void)
{
	return kmem_cache_init(&file_cache, "vfs_file", sizeof(vfs_file_t), 8);
}

static uint32_t file_bucket(vfs_file_t *file)
{
	return ((uintptr_t)file >> 3) & (FILE_BUCKETS - 1);
}

static vfs_file_t **file_slot(vfs_file_t *file)
{
	vfs_file_t **slot = &open_files[file_bucket(file)];

	while (*slot && *slot != file)
		slot = &(*slot)->next;
	return slot;
}

static int valid_file(vfs_file_t *file)
{
	return file && *file_slot(file) == file;
}

int vfs_open(const char *path, uint32_t flags, vfs_file_t **result)
{
	char normalized[VFS_PATH_MAX];
	const struct vfs_mount *mount;
	vfs_superblock_t *super;
	vfs_file_t *file;
	uint32_t bucket;
	int error;

	if (!result)
		return VFS_ERR_INVALID;
	*result = 0;
	if (vfs_normalize_path(path, normalized) < 0 ||
	    !(flags & (VFS_READ | VFS_WRITE)) ||
	    (flags & ~(VFS_READ | VFS_WRITE | VFS_CREATE | VFS_TRUNCATE)) ||
	    ((flags & VFS_TRUNCATE) && !(flags & VFS_WRITE)))
		return VFS_ERR_INVALID;
	mount = vfs_find_mount(normalized);
	if (!mount)
		return VFS_ERR_NOT_FOUND;
	super = mount->super;
	if (super->readonly && (flags & VFS_WRITE))
		return VFS_ERR_READ_ONLY;
	file = kmem_cache_alloc(&file_cache);
	if (!file)
		return VFS_ERR_NO_SPACE;
	*file = (vfs_file_t){0};
	file->flags = flags;
	file->operations = super->file_ops;
	vfs_begin_lookup(super);
	error = file->operations->open(
		super, vfs_mount_relative(mount, normalized), flags, file);
	if (error)
		goto free_file;
	if (!file->inode || file->inode->super != super ||
	    vfs_inode_get(file->inode)) {
		if (file->operations->close)
			file->operations->close(file);
		error = VFS_ERR_INVALID;
		goto free_file;
	}
	file->references = 1;
	bucket = file_bucket(file);
	file->next = open_files[bucket];
	open_files[bucket] = file;
	*result = file;
	return 0;

free_file:
	kmem_cache_free(&file_cache, file);
	return error;
}

int vfs_fstat(vfs_file_t *file, vfs_stat_t *result)
{
	if (!valid_file(file) || !result)
		return VFS_ERR_INVALID;
	vfs_inode_stat(file->inode, result);
	return 0;
}

int vfs_readdir(vfs_file_t *file, vfs_dirent_t *entry)
{
	if (!valid_file(file) || !entry)
		return VFS_ERR_INVALID;
	if (file->inode->type != VFS_INODE_DIRECTORY)
		return VFS_ERR_NOT_DIRECTORY;
	if (!(file->flags & VFS_READ))
		return VFS_ERR_ACCESS;
	if (!file->operations->readdir)
		return VFS_ERR_UNSUPPORTED;
	return file->operations->readdir(file, entry);
}

int32_t vfs_read(vfs_file_t *file, void *buffer, uint32_t size)
{
	if (!valid_file(file) || (!buffer && size) || size > 0x7fffffffU)
		return VFS_ERR_INVALID;
	if (!(file->flags & VFS_READ))
		return VFS_ERR_ACCESS;
	if (!size)
		return 0;
	return file->operations->read
		       ? file->operations->read(file, buffer, size)
		       : VFS_ERR_UNSUPPORTED;
}

int32_t vfs_write(vfs_file_t *file, const void *buffer, uint32_t size)
{
	if (!valid_file(file) || (!buffer && size) || size > 0x7fffffffU)
		return VFS_ERR_INVALID;
	if (!(file->flags & VFS_WRITE))
		return VFS_ERR_ACCESS;
	if (!size)
		return 0;
	if (file->inode->super->readonly)
		return VFS_ERR_READ_ONLY;
	return file->operations->write
		       ? file->operations->write(file, buffer, size)
		       : VFS_ERR_UNSUPPORTED;
}

int vfs_regular_seek(vfs_file_t *file, uint64_t position)
{
	file->position = position;
	return 0;
}

int vfs_seek(vfs_file_t *file, uint64_t position)
{
	if (!valid_file(file))
		return VFS_ERR_INVALID;
	if (!file->operations->seek)
		return VFS_ERR_UNSUPPORTED;
	return file->operations->seek(file, position);
}

int vfs_truncate(vfs_file_t *file, uint64_t size)
{
	vfs_inode_t *inode;

	if (!valid_file(file))
		return VFS_ERR_INVALID;
	if (!(file->flags & VFS_WRITE))
		return VFS_ERR_ACCESS;
	inode = file->inode;
	if (inode->super->readonly)
		return VFS_ERR_READ_ONLY;
	if (!inode->operations || !inode->operations->truncate)
		return VFS_ERR_UNSUPPORTED;
	return inode->operations->truncate(inode, size);
}

int vfs_file_get(vfs_file_t *file)
{
	if (!valid_file(file) || file->references == 0xffffffffU)
		return VFS_ERR_INVALID;
	file->references++;
	return 0;
}

int vfs_close(vfs_file_t *file)
{
	vfs_file_t **slot;
	vfs_inode_t *inode;

	if (!file)
		return VFS_ERR_INVALID;
	slot = file_slot(file);
	if (!*slot || !file->references)
		return VFS_ERR_INVALID;
	if (--file->references)
		return 0;
	*slot = file->next;
	inode = file->inode;
	if (file->operations->close)
		file->operations->close(file);
	vfs_inode_put(inode);
	kmem_cache_free(&file_cache, file);
	return 0;
}

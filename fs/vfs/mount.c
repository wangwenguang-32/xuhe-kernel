#include "vfs_internal.h"

#define MOUNTS 8U

static struct vfs_mount mounts[MOUNTS];
static uint32_t mount_count;
static int initialized;

/* Match the longest complete path prefix, so /dev never matches /device. */
const struct vfs_mount *vfs_find_mount(const char *path)
{
	int best = -1;

	for (uint32_t i = 0; i < mount_count; i++) {
		uint32_t j = 0;

		while (j < mounts[i].length && path[j] &&
		       path[j] == mounts[i].path[j])
			j++;
		if (j == mounts[i].length &&
		    (j == 1 || !path[j] || path[j] == '/') &&
		    (best < 0 || j > mounts[best].length))
			best = i;
	}
	return best < 0 ? 0 : &mounts[best];
}

const char *vfs_mount_relative(const struct vfs_mount *mount, const char *path)
{
	if (mount->length == 1)
		return path;
	path += mount->length;
	return *path ? path : "/";
}

int vfs_mount_path_busy(const char *path)
{
	uint32_t i, j;

	for (i = 0; i < mount_count; i++) {
		j = 0;
		while (path[j] && path[j] == mounts[i].path[j])
			j++;
		if (!path[j] &&
		    (!mounts[i].path[j] || mounts[i].path[j] == '/' || j == 1))
			return 1;
	}
	return 0;
}

int vfs_super_mounted(const vfs_superblock_t *super)
{
	for (uint32_t i = 0; i < mount_count; i++) {
		if (mounts[i].super == super)
			return 1;
	}
	return 0;
}

int vfs_mount(const char *path, vfs_superblock_t *super)
{
	char normalized[VFS_PATH_MAX];
	int length = vfs_normalize_path(path, normalized);
	const struct vfs_mount *existing;
	struct vfs_mount *mount;
	uint32_t i;

	if (length < 0 || !super || !super->root ||
	    super->root->super != super ||
	    super->root->type != VFS_INODE_DIRECTORY || !super->file_ops ||
	    !super->file_ops->open)
		return VFS_ERR_INVALID;
	if (mount_count == MOUNTS)
		return VFS_ERR_NO_SPACE;
	existing = vfs_find_mount(normalized);
	if (existing && existing->length == (uint32_t)length)
		return VFS_ERR_INVALID;
	/* The first mount precedes vfs_init(). Nothing can fail after this. */
	if (!mount_count && vfs_file_cache_init())
		return VFS_ERR_NO_SPACE;
	mount = &mounts[mount_count++];
	for (i = 0; i <= (uint32_t)length; i++)
		mount->path[i] = normalized[i];
	mount->length = length;
	mount->super = super;
	return 0;
}

int vfs_sync(void)
{
	uint32_t i;

	for (i = 0; i < mount_count; i++) {
		vfs_superblock_t *super = mounts[i].super;
		int error;

		if (!super->operations || !super->operations->sync)
			continue;
		error = super->operations->sync(super);
		if (error)
			return error;
	}
	return 0;
}

int vfs_init(void)
{
	const struct vfs_mount *root;
	vfs_inode_t *inode;
	int error;

	if (initialized)
		return 0;
	/* Boot code installs the real root before setting up device access. */
	root = vfs_find_mount("/");
	if (!root || root->length != 1)
		return VFS_ERR_NOT_FOUND;
	error = vfs_lookup_path("/", &inode);
	if (error)
		return error;
	if (inode->type != VFS_INODE_DIRECTORY)
		return VFS_ERR_NOT_DIRECTORY;
	error = vfs_lookup_path("/dev", &inode);
	if (error == VFS_ERR_NOT_FOUND) {
		error = vfs_mkdir("/dev");
		if (error)
			return error;
	} else if (error) {
		return error;
	} else if (inode->type != VFS_INODE_DIRECTORY) {
		return VFS_ERR_NOT_DIRECTORY;
	}
	error = devfs_mount("/dev");
	if (error)
		return error;
	initialized = 1;
	return 0;
}

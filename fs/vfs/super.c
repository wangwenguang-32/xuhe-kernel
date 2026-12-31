#include "vfs_internal.h"

/* Only register_filesystem() initializes the list head. */
static int type_registered(file_system_type_t *fs)
{
	return fs && get_fs_type(fs->name) == fs;
}

static vfs_superblock_t *lookup_instance(file_system_type_t *fs,
					 device_id_t device)
{
	struct list_head *node;

	__list_for_each(node, &fs->fs_supers)
	{
		vfs_superblock_t *sb =
			list_entry(node, vfs_superblock_t, fs_instance);

		if (sb->device == device)
			return sb;
	}
	return 0;
}

vfs_superblock_t *find_super(file_system_type_t *fs, device_id_t device)
{
	if (!type_registered(fs))
		return 0;
	return lookup_instance(fs, device);
}

int register_super(file_system_type_t *fs, vfs_superblock_t *sb)
{
	if (!fs || !sb)
		return VFS_ERR_INVALID;
	if (!type_registered(fs))
		return VFS_ERR_NOT_FOUND;
	if (sb->fs_type)
		return sb->fs_type == fs ? VFS_ERR_EXISTS : VFS_ERR_BUSY;
	if (lookup_instance(fs, sb->device))
		return VFS_ERR_EXISTS;
	/* A failed mount must be able to undo this registration. */
	if (vfs_super_mounted(sb))
		return VFS_ERR_BUSY;

	sb->fs_type = fs;
	list_add_tail(&sb->fs_instance, &fs->fs_supers);
	return 0;
}

int unregister_super(vfs_superblock_t *sb)
{
	if (!sb)
		return VFS_ERR_INVALID;
	if (find_super(sb->fs_type, sb->device) != sb)
		return VFS_ERR_NOT_FOUND;
	if (vfs_super_mounted(sb))
		return VFS_ERR_BUSY;

	list_del_init(&sb->fs_instance);
	sb->fs_type = 0;
	return 0;
}

int vfs_sync_type(file_system_type_t *fs)
{
	if (!fs)
		return VFS_ERR_INVALID;
	if (!type_registered(fs))
		return VFS_ERR_NOT_FOUND;
	if (list_empty(&fs->fs_supers))
		return 0;

	/* TODO: Walk fs_supers in registration order. Skip instances without
	 * a sync callback. Return the first error, or 0 after the last node.
	 * See lookup_instance() for the list and vfs_sync() for dispatch. */
	return VFS_ERR_UNSUPPORTED;
}

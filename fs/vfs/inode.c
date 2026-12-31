#include "vfs_internal.h"

/* Serialized UP callers only. References count active VFS file handles. */
int vfs_inode_get(vfs_inode_t *inode)
{
	if (!inode || inode->references == 0xffffffffU)
		return VFS_ERR_INVALID;
	inode->references++;
	return 0;
}

void vfs_inode_put(vfs_inode_t *inode)
{
	if (!inode || !inode->references)
		return;
	if (--inode->references || inode == inode->super->root)
		return;
	if (inode->super->operations && inode->super->operations->evict_inode)
		inode->super->operations->evict_inode(inode);
}

void vfs_begin_lookup(vfs_superblock_t *super)
{
	if (super->operations && super->operations->prune_inodes)
		super->operations->prune_inodes(super);
}

void vfs_inode_stat(const vfs_inode_t *inode, vfs_stat_t *result)
{
	result->number = inode->number;
	result->size = inode->size;
	result->blocks = inode->blocks;
	result->atime = inode->atime;
	result->mtime = inode->mtime;
	result->ctime = inode->ctime;
	result->type = inode->type;
	result->mode = inode->mode;
	result->uid = inode->uid;
	result->gid = inode->gid;
	result->links = inode->links;
	result->device = inode->super->device;
	result->rdev = DEVICE_ID_INVALID;
	if (inode->type == VFS_INODE_CHARACTER ||
	    inode->type == VFS_INODE_BLOCK)
		result->rdev = inode->i_rdev;
}

int vfs_stat(const char *path, vfs_stat_t *result)
{
	vfs_inode_t *inode;
	int error;

	if (!result)
		return VFS_ERR_INVALID;
	error = vfs_lookup_path(path, &inode);
	if (error)
		return error;
	/* Copy the borrowed inode before the next lookup can reclaim it. */
	vfs_inode_stat(inode, result);
	return 0;
}

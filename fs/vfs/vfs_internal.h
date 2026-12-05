#ifndef XUHE_VFS_INTERNAL_H
#define XUHE_VFS_INTERNAL_H

#include <vfs.h>

/* Mount storage stays private to vfs.c; returned records live permanently. */
struct vfs_mount {
	char path[VFS_PATH_MAX];
	uint32_t length;
	const vfs_operations_t *ops;
	void *context;
};

int vfs_normalize_path(const char *input, char *output);
const struct vfs_mount *vfs_find_mount(const char *normalized);
const char *vfs_mount_relative(const struct vfs_mount *mount,
			       const char *normalized);
int vfs_mount_path_busy(const char *normalized);
int vfs_open_by_inode(const struct vfs_mount *mount, const char *path,
		      uint32_t flags, vfs_file_t *file);
int vfs_lookup_path(const char *path, vfs_inode_t **result);
int vfs_inode_get(vfs_inode_t *inode);
void vfs_inode_put(vfs_inode_t *inode);

#endif

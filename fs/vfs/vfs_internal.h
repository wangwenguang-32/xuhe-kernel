#ifndef XUHE_VFS_INTERNAL_H
#define XUHE_VFS_INTERNAL_H

#include <vfs.h>

/* file.c */
int vfs_file_cache_init(void);

/* mount.c owns the permanent mount records. */
const struct vfs_mount *vfs_find_mount(const char *normalized);
const char *vfs_mount_relative(const struct vfs_mount *mount,
			       const char *normalized);
int vfs_mount_path_busy(const char *normalized);
int vfs_super_mounted(const vfs_superblock_t *super);

/* path.c returns a borrowed inode for the current serialized operation. */
int vfs_normalize_path(const char *input, char *output);
int vfs_lookup_path(const char *path, vfs_inode_t **result);

/* inode.c */
void vfs_begin_lookup(vfs_superblock_t *super);
void vfs_inode_stat(const vfs_inode_t *inode, vfs_stat_t *result);
int vfs_inode_get(vfs_inode_t *inode);
void vfs_inode_put(vfs_inode_t *inode);

#endif

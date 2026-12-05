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
	if (--inode->references == 0 && inode->evict)
		inode->evict(inode);
}

/* Resolve components inside the selected permanent mount. */
static int walk_inode(const struct vfs_mount *mount, const char *path,
		      int parent, vfs_inode_t **result, char *name)
{
	vfs_inode_t *inode = mount->ops->root(mount->context);
	char component[VFS_PATH_MAX];
	uint32_t length;
	int error;

	if (!inode)
		return VFS_ERR_INVALID;
	while (*path == '/')
		path++;
	while (*path) {
		length = 0;
		while (*path && *path != '/')
			component[length++] = *path++;
		component[length] = 0;
		while (*path == '/')
			path++;
		if (inode->type != VFS_INODE_DIRECTORY)
			return VFS_ERR_NOT_DIRECTORY;
		if (parent && !*path) {
			for (length = 0; component[length]; length++)
				name[length] = component[length];
			name[length] = 0;
			*result = inode;
			return 0;
		}
		if (!inode->operations || !inode->operations->lookup)
			return VFS_ERR_UNSUPPORTED;
		error = inode->operations->lookup(inode, component, &inode);
		if (error)
			return error;
	}
	if (parent)
		return VFS_ERR_BUSY;
	*result = inode;
	return 0;
}

/* Borrowed result: only valid during the current serialized VFS operation. */
int vfs_lookup_path(const char *path, vfs_inode_t **result)
{
	char normalized[VFS_PATH_MAX];
	const struct vfs_mount *mount;

	if (!result)
		return VFS_ERR_INVALID;
	*result = 0;
	if (vfs_normalize_path(path, normalized) < 0)
		return VFS_ERR_INVALID;
	mount = vfs_find_mount(normalized);
	if (!mount)
		return VFS_ERR_NOT_FOUND;
	if (!mount->ops->root)
		return VFS_ERR_UNSUPPORTED;
	return walk_inode(mount, vfs_mount_relative(mount, normalized), 0,
			  result, 0);
}

int vfs_open_by_inode(const struct vfs_mount *mount, const char *path,
		      uint32_t flags, vfs_file_t *file)
{
	vfs_inode_t *inode, *directory;
	char name[VFS_PATH_MAX];
	int error = walk_inode(mount, path, 1, &directory, name);

	if (error)
		return error;
	if (!directory->operations || !directory->operations->lookup)
		return VFS_ERR_UNSUPPORTED;
	error = directory->operations->lookup(directory, name, &inode);
	if (error == VFS_ERR_NOT_FOUND && (flags & VFS_CREATE)) {
		if (!directory->operations->create)
			return VFS_ERR_UNSUPPORTED;
		error = directory->operations->create(directory, name, &inode);
	}
	if (error)
		return error;
	return mount->ops->open_inode(inode, flags, file);
}

enum namespace_operation {
	NAMESPACE_MKDIR,
	NAMESPACE_UNLINK,
	NAMESPACE_RMDIR
};

static int change_namespace(const char *path, enum namespace_operation op)
{
	char normalized[VFS_PATH_MAX], name[VFS_PATH_MAX];
	vfs_inode_t *directory, *created;
	const struct vfs_inode_operations *operations;
	const struct vfs_mount *mount;
	int error;

	if (vfs_normalize_path(path, normalized) < 0)
		return VFS_ERR_INVALID;
	/* Protect mount roots and ancestors of mounted filesystems. */
	if (op != NAMESPACE_MKDIR && vfs_mount_path_busy(normalized))
		return VFS_ERR_BUSY;
	mount = vfs_find_mount(normalized);
	if (!mount)
		return VFS_ERR_NOT_FOUND;
	if (!mount->ops->root) {
		if (op == NAMESPACE_MKDIR && mount->ops->mkdir)
			return mount->ops->mkdir(mount->context,
					 vfs_mount_relative(mount, normalized));
		return VFS_ERR_UNSUPPORTED;
	}
	error = walk_inode(mount, vfs_mount_relative(mount, normalized), 1,
			   &directory, name);
	if (error)
		return error;
	operations = directory->operations;
	if (!operations)
		return VFS_ERR_UNSUPPORTED;
	if (op == NAMESPACE_MKDIR)
		return operations->mkdir ? operations->mkdir(directory, name,
							     &created) :
					   VFS_ERR_UNSUPPORTED;
	if (op == NAMESPACE_UNLINK)
		return operations->unlink ? operations->unlink(directory, name) :
					    VFS_ERR_UNSUPPORTED;
	return operations->rmdir ? operations->rmdir(directory, name) :
				   VFS_ERR_UNSUPPORTED;
}

int vfs_mkdir(const char *path)
{
	return change_namespace(path, NAMESPACE_MKDIR);
}

int vfs_unlink(const char *path)
{
	return change_namespace(path, NAMESPACE_UNLINK);
}

int vfs_rmdir(const char *path)
{
	return change_namespace(path, NAMESPACE_RMDIR);
}


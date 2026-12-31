#include "vfs_internal.h"

int vfs_normalize_path(const char *input, char *output)
{
	uint32_t used = 0;

	if (!input || *input != '/')
		return -1;
	output[used++] = '/';
	while (*input) {
		const char *part;
		uint32_t length = 0;

		while (*input == '/')
			input++;
		if (!*input)
			break;
		part = input;
		while (*input && *input != '/') {
			input++;
			length++;
		}
		if (length == 1 && part[0] == '.')
			continue;
		if (length == 2 && part[0] == '.' && part[1] == '.') {
			if (used > 1) {
				while (used > 1 && output[used - 1] != '/')
					used--;
				if (used > 1)
					used--;
			}
			continue;
		}
		if (used > 1) {
			if (used + 1 >= VFS_PATH_MAX)
				return -1;
			output[used++] = '/';
		}
		if (length >= VFS_PATH_MAX - used)
			return -1;
		for (uint32_t i = 0; i < length; i++)
			output[used++] = part[i];
	}
	output[used] = 0;
	return used;
}

/* Resolve components inside the selected permanent mount. */
static int walk_path(const struct vfs_mount *mount, const char *path,
		     int parent, vfs_inode_t **result, char *name)
{
	vfs_inode_t *inode = mount->super->root;
	char component[VFS_PATH_MAX];
	uint32_t length;
	int error;

	vfs_begin_lookup(mount->super);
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
	return walk_path(mount, vfs_mount_relative(mount, normalized), 0,
			 result, 0);
}

enum namespace_operation { NAMESPACE_MKDIR, NAMESPACE_UNLINK, NAMESPACE_RMDIR };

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
	if (mount->super->readonly)
		return VFS_ERR_READ_ONLY;
	error = walk_path(mount, vfs_mount_relative(mount, normalized), 1,
			  &directory, name);
	if (error)
		return error;
	operations = directory->operations;
	if (!operations)
		return VFS_ERR_UNSUPPORTED;
	if (op == NAMESPACE_MKDIR)
		return operations->mkdir
			       ? operations->mkdir(directory, name, &created)
			       : VFS_ERR_UNSUPPORTED;
	if (op == NAMESPACE_UNLINK)
		return operations->unlink ? operations->unlink(directory, name)
					  : VFS_ERR_UNSUPPORTED;
	return operations->rmdir ? operations->rmdir(directory, name)
				 : VFS_ERR_UNSUPPORTED;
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

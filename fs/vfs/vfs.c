#include "vfs_internal.h"
#define MOUNTS 8U
#define FILES 32U
static struct vfs_mount mounts[MOUNTS];
static uint32_t mount_count;
static vfs_file_t files[FILES];
static int initialized;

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
static int mount_for(const char *path)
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
	return best;
}
const struct vfs_mount *vfs_find_mount(const char *path)
{
	int index = mount_for(path);

	return index < 0 ? 0 : &mounts[index];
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

static int valid_file(vfs_file_t *file)
{
	for (uint32_t i = 0; i < FILES; i++)
		if (file == &files[i])
			return file->active;
	return 0;
}
int vfs_mount(const char *path, const vfs_operations_t *ops, void *context)
{
	char normalized[VFS_PATH_MAX];
	int length = vfs_normalize_path(path, normalized);
	if (length < 0 || !ops || !ops->open)
		return VFS_ERR_INVALID;
	if (mount_count == MOUNTS)
		return VFS_ERR_NO_SPACE;
	for (uint32_t i = 0; i < mount_count; i++) {
		uint32_t j = 0;
		while (normalized[j] && normalized[j] == mounts[i].path[j])
			j++;
		if (!normalized[j] && !mounts[i].path[j])
			return VFS_ERR_INVALID;
	}
	uint32_t index = mount_count++;
	for (int i = 0; i <= length; i++)
		mounts[index].path[i] = normalized[i];
	mounts[index].length = length;
	mounts[index].ops = ops;
	mounts[index].context = context;
	return 0;
}
int vfs_open(const char *path, uint32_t flags, vfs_file_t **result)
{
	char normalized[VFS_PATH_MAX];
	uint32_t i;
	if (!result)
		return VFS_ERR_INVALID;
	*result = 0;
	if (vfs_normalize_path(path, normalized) < 0 ||
	    !(flags & (VFS_READ | VFS_WRITE)) ||
	    (flags & ~(VFS_READ | VFS_WRITE | VFS_CREATE | VFS_TRUNCATE)) ||
	    ((flags & VFS_TRUNCATE) && !(flags & VFS_WRITE)))
		return VFS_ERR_INVALID;
	int mount = mount_for(normalized);
	if (mount < 0)
		return VFS_ERR_NOT_FOUND;
	for (i = 0; i < FILES && files[i].active; i++)
		;
	if (i == FILES)
		return VFS_ERR_NO_SPACE;
	vfs_file_t *file = &files[i];
	*file = (vfs_file_t){0};
	file->flags = flags;
	file->operations = mounts[mount].ops;
	int error;
	const char *relative = vfs_mount_relative(&mounts[mount], normalized);

	error = file->operations->open(mounts[mount].context, relative,
				       flags, file);
	if (error) {
		*file = (vfs_file_t){0};
		return error;
	}
	if (vfs_inode_get(file->inode)) {
		if (file->operations->close)
			file->operations->close(file);
		*file = (vfs_file_t){0};
		return VFS_ERR_INVALID;
	}
	file->references = 1;
	file->active = 1;
	*result = file;
	return 0;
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
	return file->operations->write
		       ? file->operations->write(file, buffer, size)
		       : VFS_ERR_UNSUPPORTED;
}
int vfs_seek(vfs_file_t *file, uint64_t position)
{
	if (!valid_file(file))
		return VFS_ERR_INVALID;
	if (!file->seekable)
		return VFS_ERR_UNSUPPORTED;
	if (file->inode->type == VFS_INODE_BLOCK && (position & 511U))
		return VFS_ERR_INVALID;
	file->position = position;
	return 0;
}
int vfs_truncate(vfs_file_t *file, uint64_t size)
{
	if (!valid_file(file))
		return VFS_ERR_INVALID;
	if (!(file->flags & VFS_WRITE))
		return VFS_ERR_ACCESS;
	if (file->inode->type != VFS_INODE_REGULAR ||
	    !file->operations->truncate)
		return VFS_ERR_UNSUPPORTED;
	return file->operations->truncate(file->inode, size);
}

int vfs_file_get(vfs_file_t *file)
{
	if (!valid_file(file) || !file->references ||
	    file->references == 0xffffffffU)
		return VFS_ERR_INVALID;
	file->references++;
	return 0;
}

int vfs_close(vfs_file_t *file)
{
	if (!valid_file(file) || !file->references)
		return VFS_ERR_INVALID;
	if (--file->references)
		return 0;
	if (file->operations->close)
		file->operations->close(file);
	vfs_inode_t *inode = file->inode;
	*file = (vfs_file_t){0};
	vfs_inode_put(inode);
	return 0;
}
int vfs_sync(void)
{
	for (uint32_t i = 0; i < mount_count; i++)
		if (mounts[i].ops->sync) {
			int error = mounts[i].ops->sync(mounts[i].context);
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
	error = vfs_mount("/dev", &devfs_operations, 0);
	if (error)
		return error;
	initialized = 1;
	return 0;
}

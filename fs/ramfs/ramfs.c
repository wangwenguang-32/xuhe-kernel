#include <vfs.h>
#include <heap.h>
#define NODES 64U
#define MAX_FILE_SIZE (64U * 1024)
static struct ram_node {
	char path[VFS_PATH_MAX];
	uint8_t *data;
	uint32_t size, directory;
} nodes[NODES];
static uint32_t used;
static int equal(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}
static struct ram_node *find(const char *path)
{
	for (uint32_t i = 0; i < used; i++)
		if (equal(nodes[i].path, path))
			return &nodes[i];
	return 0;
}
static int create(const char *path, uint32_t directory,
		  struct ram_node **result)
{
	char parent[VFS_PATH_MAX];
	uint32_t length = 0, slash = 0;
	while (path[length]) {
		if (path[length] == '/')
			slash = length;
		length++;
	}
	if (!length || length >= VFS_PATH_MAX || equal(path, "/"))
		return VFS_ERR_INVALID;
	for (uint32_t i = 0; i < slash; i++)
		parent[i] = path[i];
	parent[slash] = 0;
	if (slash) {
		struct ram_node *p = find(parent);
		if (!p || !p->directory)
			return VFS_ERR_NOT_FOUND;
	}
	if (used == NODES)
		return VFS_ERR_NO_SPACE;
	struct ram_node *node = &nodes[used++];
	for (uint32_t i = 0; i <= length; i++)
		node->path[i] = path[i];
	node->directory = directory;
	*result = node;
	return 0;
}
static int open_file(void *context, const char *path, uint32_t flags,
		     vfs_file_t *file)
{
	(void)context;
	struct ram_node *node = find(path);
	if (!node) {
		if (!(flags & VFS_CREATE))
			return VFS_ERR_NOT_FOUND;
		int error = create(path, 0, &node);
		if (error)
			return error;
	}
	if (node->directory)
		return VFS_ERR_ACCESS;
	if (flags & VFS_TRUNCATE) {
		kfree(node->data);
		node->data = 0;
		node->size = 0;
	}
	file->private_data = node;
	return 0;
}
static int32_t read_file(vfs_file_t *file, void *buffer, uint32_t size)
{
	struct ram_node *node = file->private_data;
	if (file->position >= node->size)
		return 0;
	if (size > node->size - file->position)
		size = node->size - file->position;
	for (uint32_t i = 0; i < size; i++)
		((uint8_t *)buffer)[i] =
			node->data[(uint32_t)file->position + i];
	file->position += size;
	return size;
}
static int32_t write_file(vfs_file_t *file, const void *buffer, uint32_t size)
{
	struct ram_node *node = file->private_data;
	if (file->position > MAX_FILE_SIZE ||
	    size > MAX_FILE_SIZE - file->position)
		return VFS_ERR_NO_SPACE;
	uint32_t end = (uint32_t)file->position + size;
	if (end > node->size) {
		uint8_t *data = (void *)kzalloc(end);
		if (!data)
			return VFS_ERR_NO_SPACE;
		for (uint32_t i = 0; i < node->size; i++)
			data[i] = node->data[i];
		kfree(node->data);
		node->data = data;
		node->size = end;
	}
	for (uint32_t i = 0; i < size; i++)
		node->data[(uint32_t)file->position + i] =
			((const uint8_t *)buffer)[i];
	file->position = end;
	return size;
}
static int mkdir_node(void *context, const char *path)
{
	(void)context;
	struct ram_node *node;
	if (equal(path, "/") || find(path))
		return VFS_ERR_INVALID;
	return create(path, 1, &node);
}
const vfs_operations_t ramfs_operations = {open_file,  read_file, write_file,
					   mkdir_node, 0,	  0};

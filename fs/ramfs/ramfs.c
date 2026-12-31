#include <vfs.h>
#include <heap.h>

#define NODES 64U
#define MAX_FILE_SIZE (64U * 1024)

struct ram_node {
	vfs_inode_t inode;
	struct ram_node *parent;
	char name[VFS_PATH_MAX];
	uint8_t *data;
};

static struct ram_node nodes[NODES];
static uint64_t next_number = 2;
static const struct vfs_inode_operations ramfs_inode_operations;
static struct ram_node root_node = {
	.inode = {
		.super = &ramfs_superblock,
		.number = 1,
		.type = VFS_INODE_DIRECTORY,
		.mode = 0755,
		.links = 1,
		.operations = &ramfs_inode_operations,
		.private_data = &root_node,
	},
};

static int equal(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static void evict_inode(vfs_inode_t *inode)
{
	struct ram_node *node = inode->private_data;

	if (inode->links || inode->references)
		return;
	kfree(node->data);
	*node = (struct ram_node){0};
}

static void init_node(struct ram_node *node, uint32_t type)
{
	node->inode.number = next_number++;
	node->inode.type = type;
	node->inode.mode = type == VFS_INODE_DIRECTORY ? 0755 : 0644;
	node->inode.links = 1;
	node->inode.operations = &ramfs_inode_operations;
	node->inode.private_data = node;
	node->inode.super = &ramfs_superblock;
}

static int lookup(vfs_inode_t *directory, const char *name,
		  vfs_inode_t **result)
{
	uint32_t i;

	*result = 0;
	if (directory->type != VFS_INODE_DIRECTORY)
		return VFS_ERR_NOT_DIRECTORY;
	for (i = 0; i < NODES; i++) {
		if (nodes[i].inode.links &&
		    nodes[i].parent == directory->private_data &&
		    equal(nodes[i].name, name)) {
			*result = &nodes[i].inode;
			return 0;
		}
	}
	return VFS_ERR_NOT_FOUND;
}

static int create_node(vfs_inode_t *directory, const char *name,
		       uint32_t type, vfs_inode_t **result)
{
	vfs_inode_t *existing;
	struct ram_node *node = 0;
	uint32_t i, length = 0;
	int error;

	*result = 0;
	if (directory->super->readonly)
		return VFS_ERR_READ_ONLY;
	while (name[length]) {
		if (name[length] == '/' || length >= VFS_PATH_MAX - 1)
			return VFS_ERR_INVALID;
		length++;
	}
	if (!length || equal(name, ".") || equal(name, ".."))
		return VFS_ERR_INVALID;
	error = lookup(directory, name, &existing);
	if (!error)
		return VFS_ERR_EXISTS;
	if (error != VFS_ERR_NOT_FOUND)
		return error;
	for (i = 0; i < NODES; i++) {
		if (!nodes[i].inode.number) {
			node = &nodes[i];
			break;
		}
	}
	if (!node)
		return VFS_ERR_NO_SPACE;
	init_node(node, type);
	node->parent = directory->private_data;
	for (i = 0; i <= length; i++)
		node->name[i] = name[i];
	*result = &node->inode;
	return 0;
}

static int create_file(vfs_inode_t *directory, const char *name,
		       vfs_inode_t **result)
{
	return create_node(directory, name, VFS_INODE_REGULAR, result);
}

static int create_directory(vfs_inode_t *directory, const char *name,
			    vfs_inode_t **result)
{
	return create_node(directory, name, VFS_INODE_DIRECTORY, result);
}

static int remove_node(vfs_inode_t *directory, const char *name, int is_dir)
{
	vfs_inode_t *inode;
	uint32_t i;
	int error = lookup(directory, name, &inode);

	if (error)
		return error;
	if ((inode->type == VFS_INODE_DIRECTORY) != is_dir)
		return VFS_ERR_ACCESS;
	if (is_dir) {
		for (i = 0; i < NODES; i++) {
			if (nodes[i].inode.links &&
			    nodes[i].parent == inode->private_data)
				return VFS_ERR_NOT_EMPTY;
		}
	}
	inode->links = 0;
	if (!inode->references)
		evict_inode(inode);
	return 0;
}

static int unlink_node(vfs_inode_t *directory, const char *name)
{
	return remove_node(directory, name, 0);
}

static int rmdir_node(vfs_inode_t *directory, const char *name)
{
	return remove_node(directory, name, 1);
}

static int open_inode(vfs_inode_t *inode, uint32_t flags, vfs_file_t *file)
{
	struct ram_node *node = inode->private_data;

	if (inode->type != VFS_INODE_REGULAR)
		return VFS_ERR_ACCESS;
	if (flags & VFS_TRUNCATE) {
		kfree(node->data);
		node->data = 0;
		inode->size = 0;
	}
	file->inode = inode;
	return 0;
}

/* Resolve this filesystem's relative path before preparing the handle. */
static int open_file(vfs_superblock_t *super, const char *path,
		     uint32_t flags, vfs_file_t *file)
{
	vfs_inode_t *directory, *inode;
	char name[VFS_PATH_MAX];
	uint32_t length;
	int error;

	if (!path || *path != '/' || !file)
		return VFS_ERR_INVALID;
	directory = super->root;
	if (!directory)
		return VFS_ERR_INVALID;
	while (*path == '/')
		path++;
	if (!*path)
		return VFS_ERR_BUSY;
	for (;;) {
		length = 0;
		while (*path && *path != '/') {
			if (length == VFS_PATH_MAX - 1)
				return VFS_ERR_INVALID;
			name[length++] = *path++;
		}
		name[length] = 0;
		while (*path == '/')
			path++;
		if (directory->type != VFS_INODE_DIRECTORY)
			return VFS_ERR_NOT_DIRECTORY;
		error = lookup(directory, name, &inode);
		if (!*path) {
			if (error == VFS_ERR_NOT_FOUND && (flags & VFS_CREATE))
				error = create_file(directory, name, &inode);
			if (error)
				return error;
			return open_inode(inode, flags, file);
		}
		if (error)
			return error;
		directory = inode;
	}
}

static int32_t read_file(vfs_file_t *file, void *buffer, uint32_t size)
{
	struct ram_node *node = file->inode->private_data;
	if (file->position >= node->inode.size)
		return 0;
	if (size > node->inode.size - file->position)
		size = node->inode.size - file->position;
	for (uint32_t i = 0; i < size; i++)
		((uint8_t *)buffer)[i] =
			node->data[(uint32_t)file->position + i];
	file->position += size;
	return size;
}
static int32_t write_file(vfs_file_t *file, const void *buffer, uint32_t size)
{
	struct ram_node *node = file->inode->private_data;
	if (file->position > MAX_FILE_SIZE ||
	    size > MAX_FILE_SIZE - file->position)
		return VFS_ERR_NO_SPACE;
	uint32_t end = (uint32_t)file->position + size;
	if (end > node->inode.size) {
		uint8_t *data = (void *)kzalloc(end);
		if (!data)
			return VFS_ERR_NO_SPACE;
		for (uint32_t i = 0; i < node->inode.size; i++)
			data[i] = node->data[i];
		kfree(node->data);
		node->data = data;
		node->inode.size = end;
	}
	for (uint32_t i = 0; i < size; i++)
		node->data[(uint32_t)file->position + i] =
			((const uint8_t *)buffer)[i];
	file->position = end;
	return size;
}

static const struct vfs_inode_operations ramfs_inode_operations = {
	.lookup = lookup,
	.create = create_file,
	.mkdir = create_directory,
	.unlink = unlink_node,
	.rmdir = rmdir_node,
};

static const struct vfs_super_operations ramfs_super_operations = {
	.evict_inode = evict_inode,
};

static const struct vfs_file_operations ramfs_file_operations = {
	.open = open_file,
	.read = read_file,
	.write = write_file,
	.seek = vfs_regular_seek,
};

vfs_superblock_t ramfs_superblock = {
	.root = &root_node.inode,
	.operations = &ramfs_super_operations,
	.file_ops = &ramfs_file_operations,
};

#include "ext2_internal.h"
#include <heap.h>

int ext2_read_disk_inode(struct ext2_instance *fs, uint32_t number,
		      ext2_inode_t *inode)
{
	if (!number || number > fs->super.inodes_count || !inode)
		return -1;
	uint32_t group = (number - 1) / fs->fs.inodes_per_group;
	if (group >= fs->fs.groups_count)
		return -1;
	uint32_t offset =
		((number - 1) % fs->fs.inodes_per_group) * fs->fs.inode_size;
	uint64_t block = (uint64_t)fs->fs.group_descs[group].inode_table +
			 offset / fs->fs.block_size;
	uint32_t within = (uint32_t)(offset % fs->fs.block_size);
	if (block >= fs->super.blocks_count ||
	    within + sizeof(*inode) > fs->fs.block_size)
		return -1;
	uint8_t *buffer = (void *)kmalloc(fs->fs.block_size);
	if (!buffer)
		return -1;
	int result = ext2_read_block(fs, block, buffer);
	if (!result) {
		for (uint32_t i = 0; i < sizeof(*inode); i++)
			((uint8_t *)inode)[i] = buffer[within + i];
	}
	kfree(buffer);
	return result;
}
struct ext2_inode_info {
	vfs_inode_t vfs_inode;
	struct ext2_inode_info *next;
	uint32_t block[15];
	uint32_t orphan;
	uint32_t flags;
	uint32_t generation;
	uint32_t file_acl;
	uint32_t dir_acl;
	uint32_t dtime;
	uint32_t faddr;
	uint32_t osd1;
	uint8_t osd2[12];
};
static void evict_inode(vfs_inode_t *inode)
{
	struct ext2_inode_info *opened = inode->private_data;
	struct ext2_instance *fs = ext2_inode_instance(inode);
	struct ext2_inode_info **link = &fs->inodes;

	if (opened->orphan) {
		if (ext2_reap_inode(fs, inode->number))
			return;
		fs->orphans--;
	}
	while (*link && *link != opened)
		link = &(*link)->next;
	if (*link)
		*link = opened->next;
	kfree(opened);
}
static const struct vfs_inode_operations ext2_directory_operations;
static const struct vfs_inode_operations ext2_regular_operations = {
	.truncate = ext2_resize_inode,
};

static void decode_inode(struct ext2_inode_info *opened, uint32_t number,
			 const ext2_inode_t *disk_inode)
{
	struct ext2_instance *fs = ext2_inode_instance(&opened->vfs_inode);
	uint32_t type = disk_inode->mode & EXT2_TYPE_MASK, i;

	opened->vfs_inode.number = number;
	opened->vfs_inode.size = disk_inode->size;
	opened->vfs_inode.links = disk_inode->links_count;
	opened->vfs_inode.mode = disk_inode->mode & ~EXT2_TYPE_MASK;
	opened->vfs_inode.uid = disk_inode->uid;
	opened->vfs_inode.gid = disk_inode->gid;
	/* Linux Ext2 stores the high halves of IDs in its OS-dependent tail. */
	if (fs->super.creator_os == 0) {
		opened->vfs_inode.uid |= ((uint32_t)disk_inode->osd2[4] |
					 ((uint32_t)disk_inode->osd2[5] << 8)) << 16;
		opened->vfs_inode.gid |= ((uint32_t)disk_inode->osd2[6] |
					 ((uint32_t)disk_inode->osd2[7] << 8)) << 16;
	}
	opened->vfs_inode.blocks = disk_inode->blocks;
	opened->vfs_inode.atime = disk_inode->atime;
	opened->vfs_inode.mtime = disk_inode->mtime;
	opened->vfs_inode.ctime = disk_inode->ctime;
	for (i = 0; i < 15; i++)
		opened->block[i] = disk_inode->block[i];
	opened->flags = disk_inode->flags;
	opened->generation = disk_inode->generation;
	opened->file_acl = disk_inode->file_acl;
	opened->dir_acl = disk_inode->dir_acl;
	opened->dtime = disk_inode->dtime;
	opened->faddr = disk_inode->faddr;
	opened->osd1 = disk_inode->osd1;
	for (i = 0; i < 12; i++)
		opened->osd2[i] = disk_inode->osd2[i];
	opened->vfs_inode.type = type == EXT2_S_IFDIR ? VFS_INODE_DIRECTORY :
						     VFS_INODE_REGULAR;
	if (type == EXT2_S_IFDIR)
		opened->vfs_inode.operations = &ext2_directory_operations;
	else
		opened->vfs_inode.operations = &ext2_regular_operations;
	opened->vfs_inode.private_data = opened;
}


int ext2_get_inode(struct ext2_instance *fs, uint32_t number,
		     vfs_inode_t **result)
{
	struct ext2_inode_info *opened;
	ext2_inode_t disk_inode;
	uint32_t type;

	*result = 0;
	for (opened = fs->inodes; opened; opened = opened->next) {
		if (opened->vfs_inode.number == number) {
			*result = &opened->vfs_inode;
			return 0;
		}
	}
	opened = (void *)kzalloc(sizeof(*opened));
	if (!opened)
		return VFS_ERR_NO_SPACE;
	opened->vfs_inode.super = &fs->vfs;
	if (ext2_read_disk_inode(fs, number, &disk_inode)) {
		kfree(opened);
		return VFS_ERR_IO;
	}
	type = disk_inode.mode & EXT2_TYPE_MASK;
	if ((type != EXT2_S_IFREG && type != EXT2_S_IFDIR) ||
	    (type == EXT2_S_IFREG && disk_inode.dir_acl)) {
		kfree(opened);
		return VFS_ERR_UNSUPPORTED;
	}
	decode_inode(opened, number, &disk_inode);
	opened->next = fs->inodes;
	fs->inodes = opened;
	*result = &opened->vfs_inode;
	return 0;
}

/* Borrowed lookup objects remain valid for the whole serialized VFS call.
 * Reclaim unused traversal objects only when the next traversal starts.
 */
static void prune_inodes(vfs_superblock_t *super)
{
	struct ext2_instance *fs = super->private_data;
	struct ext2_inode_info *opened = fs->inodes;

	while (opened) {
		struct ext2_inode_info *next = opened->next;

		if (!opened->vfs_inode.references &&
		    &opened->vfs_inode != super->root)
			evict_inode(&opened->vfs_inode);
		opened = next;
	}
}

static int lookup_inode(vfs_inode_t *directory, const char *name,
			vfs_inode_t **result)
{
	struct ext2_instance *fs = ext2_inode_instance(directory);
	ext2_dir_entry_t entry;
	uint32_t length = 0;
	int count;

	*result = 0;
	if (directory->type != VFS_INODE_DIRECTORY)
		return VFS_ERR_NOT_DIRECTORY;
	if (!name || !*name)
		return VFS_ERR_INVALID;
	while (name[length]) {
		if (name[length] == '/' || length == 255)
			return VFS_ERR_INVALID;
		length++;
	}
	count = ext2_scan_directory(fs, directory->number, name, &entry, 1);
	if (count < 0)
		return VFS_ERR_IO;
	if (!count)
		return VFS_ERR_NOT_FOUND;
	return ext2_get_inode(fs, entry.inode, result);
}

static int create_file(vfs_inode_t *directory, const char *name,
		       vfs_inode_t **result)
{
	return ext2_create_node(directory, name, result, 0);
}

static int create_directory(vfs_inode_t *directory, const char *name,
			    vfs_inode_t **result)
{
	return ext2_create_node(directory, name, result, 1);
}

static int unlink_file(vfs_inode_t *directory, const char *name)
{
	return ext2_remove_node(directory, name, 0);
}

static int remove_directory(vfs_inode_t *directory, const char *name)
{
	return ext2_remove_node(directory, name, 1);
}

static const struct vfs_inode_operations ext2_directory_operations = {
	.lookup = lookup_inode,
	.create = create_file,
	.mkdir = create_directory,
	.unlink = unlink_file,
	.rmdir = remove_directory,
};

static int open_inode(vfs_inode_t *inode, uint32_t flags, vfs_file_t *file)
{
	struct ext2_instance *fs = ext2_inode_instance(inode);
	int error;

	if ((flags & (VFS_WRITE | VFS_TRUNCATE)) && (fs->vfs.readonly || fs->failed))
		return VFS_ERR_READ_ONLY;
	if (inode->type != VFS_INODE_REGULAR)
		return VFS_ERR_ACCESS;
	if (flags & VFS_TRUNCATE) {
		error = ext2_truncate_inode(inode);
		if (error)
			return error;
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
		error = lookup_inode(directory, name, &inode);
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

int ext2_read_inode_contents(vfs_inode_t *inode, uint64_t offset,
			     void *buffer, uint32_t size)
{
	struct ext2_inode_info *info = inode->private_data;

	return ext2_read_contents(ext2_inode_instance(inode), inode->size,
				  info->block, offset, buffer, size);
}

static int32_t read_open(vfs_file_t *file, void *buffer, uint32_t size)
{
	int result = ext2_read_inode_contents(file->inode, file->position,
					      buffer, size);

	if (result > 0)
		file->position += result;
	return result < 0 ? VFS_ERR_IO : result;
}
static int32_t write_open(vfs_file_t *file, const void *buffer, uint32_t size)
{
	int result = ext2_write_contents(file->inode, file->position, buffer, size);

	if (result > 0)
		file->position += result;
	return result;
}

struct ext2_instance *ext2_inode_instance(vfs_inode_t *inode)
{
	return inode->super->private_data;
}

int ext2_refresh_inode(struct ext2_instance *fs, uint32_t number)
{
	struct ext2_inode_info *info;
	ext2_inode_t disk;

	for (info = fs->inodes; info; info = info->next) {
		if (info->vfs_inode.number != number)
			continue;
		if (ext2_read_disk_inode(fs, number, &disk)) {
			fs->failed = 1;
			fs->vfs.readonly = 1;
			return VFS_ERR_IO;
		}
		decode_inode(info, number, &disk);
		if (!disk.links_count && info->vfs_inode.references)
			info->orphan = 1;
		if (!disk.links_count && !info->vfs_inode.references)
			evict_inode(&info->vfs_inode);
		return 0;
	}
	return 0;
}

const struct vfs_super_operations ext2_super_operations = {
	.sync = ext2_sync_instance,
	.evict_inode = evict_inode,
	.prune_inodes = prune_inodes,
};

const struct vfs_file_operations ext2_file_operations = {
	.open = open_file,
	.read = read_open,
	.write = write_open,
	.seek = vfs_regular_seek,
};

/* Only for teardown of an unpublished mount with no live file handles. */
void ext2_release_inodes(struct ext2_instance *fs)
{
	while (fs->inodes)
		evict_inode(&fs->inodes->vfs_inode);
}

#include <ext2.h>
#include <block_device.h>
#include <heap.h>
#include <vfs.h>
#include <printf.h>
#include <stddef.h>

#define MAX_EXT2_MOUNTS 4U
#define TYPE_MASK 0xf000U
struct ext2_instance {
	device_id_t device;
	ext2_fs_t fs;
	ext2_superblock_t super;
};
static struct ext2_instance *instances[MAX_EXT2_MOUNTS], *legacy;
static uint32_t instance_count;
static const vfs_operations_t ext2_operations;
typedef char super_size_check[(sizeof(ext2_superblock_t) == 1024) ? 1 : -1];
typedef char
	super_magic_check[(offsetof(ext2_superblock_t, magic) == 56) ? 1 : -1];
typedef char inode_size_check[(sizeof(ext2_inode_t) == 128) ? 1 : -1];
typedef char group_size_check[(sizeof(ext2_group_desc_t) == 32) ? 1 : -1];

static void copy_bytes(void *destination, const void *source, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++)
		((uint8_t *)destination)[i] = ((const uint8_t *)source)[i];
}
static int read_block(struct ext2_instance *fs, uint32_t number, void *buffer)
{
	if (number >= fs->super.blocks_count)
		return -1;
	uint32_t sectors = fs->fs.block_size >> 9;
	return blk_read_id(fs->device, (uint64_t)number * sectors, buffer,
			   sectors);
}
static int read_inode(struct ext2_instance *fs, uint32_t number,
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
	int result = read_block(fs, block, buffer);
	if (!result)
		copy_bytes(inode, buffer + within, sizeof(*inode));
	kfree(buffer);
	return result;
}
/* Resolve direct, single, double and triple indirect pointers. Zero is a hole.
 */
static int data_block(struct ext2_instance *fs, const ext2_inode_t *inode,
		      uint32_t logical, uint32_t *result)
{
	uint32_t fanout = fs->fs.block_size / 4, level, pointer, span = fanout;
	if (logical < 12) {
		*result = inode->block[logical];
		return *result < fs->super.blocks_count ? 0 : -1;
	}
	logical -= 12;
	for (level = 1; level <= 3; level++) {
		if (logical < span)
			break;
		logical -= span;
		if (level < 3)
			span *= fanout;
	}
	if (level > 3)
		return -1;
	pointer = inode->block[11 + level];
	uint32_t *buffer = (void *)kmalloc(fs->fs.block_size);
	if (!buffer)
		return -1;
	while (level && pointer) {
		if (read_block(fs, pointer, buffer)) {
			kfree(buffer);
			return -1;
		}
		span /= fanout;
		uint32_t index = logical / span;
		logical %= span;
		pointer = buffer[index];
		level--;
	}
	kfree(buffer);
	*result = pointer;
	return pointer < fs->super.blocks_count ? 0 : -1;
}
static int read_contents(struct ext2_instance *fs, const ext2_inode_t *inode,
			 uint64_t offset, void *buffer, uint32_t size)
{
	uint32_t copied = 0;
	if (offset >= inode->size)
		return 0;
	if (size > inode->size - offset)
		size = inode->size - offset;
	if (size > 0x7fffffffU)
		return -1;
	uint8_t *scratch = (void *)kmalloc(fs->fs.block_size);
	if (!scratch)
		return -1;
	while (copied < size) {
		uint32_t block, within = (uint32_t)offset % fs->fs.block_size;
		uint32_t take = fs->fs.block_size - within;
		if (take > size - copied)
			take = size - copied;
		if (data_block(fs, inode, (uint32_t)offset / fs->fs.block_size,
			       &block) ||
		    (block && read_block(fs, block, scratch))) {
			kfree(scratch);
			return -1;
		}
		for (uint32_t i = 0; i < take; i++)
			((uint8_t *)buffer)[copied + i] =
				block ? scratch[within + i] : 0;
		offset += take;
		copied += take;
	}
	kfree(scratch);
	return copied;
}
/* Scan block-local variable-length directory entries; never copy past rec_len.
 */
static int directory_scan(struct ext2_instance *fs, uint32_t number,
			  const char *name, ext2_dir_entry_t *entries,
			  uint32_t capacity)
{
	ext2_inode_t inode;
	if (read_inode(fs, number, &inode) ||
	    (inode.mode & TYPE_MASK) != EXT2_S_IFDIR)
		return -1;
	uint8_t *buffer = (void *)kmalloc(fs->fs.block_size);
	if (!buffer)
		return -1;
	uint32_t output = 0;
	for (uint32_t offset = 0; offset < inode.size;) {
		uint32_t take = inode.size - offset;
		if (take > fs->fs.block_size)
			take = fs->fs.block_size;
		if (read_contents(fs, &inode, offset, buffer, take) !=
		    (int)take)
			goto invalid;
		for (uint32_t position = 0; position < take;) {
			if (take - position < 8)
				goto invalid;
			uint8_t *entry = buffer + position;
			uint32_t ino = *(uint32_t *)entry;
			uint16_t length = *(uint16_t *)(entry + 4);
			uint16_t namesize = (fs->super.feature_incompat & 2)
						    ? entry[6]
						    : *(uint16_t *)(entry + 6);
			if (length < 8 || (length & 3) ||
			    length > take - position || namesize > 255 ||
			    namesize > length - 8 ||
			    ino > fs->super.inodes_count)
				goto invalid;
			if (ino) {
				int match = 1;
				if (name) {
					uint32_t i = 0;
					while (i < namesize && name[i] &&
					       name[i] == entry[8 + i])
						i++;
					match = i == namesize && !name[i];
				}
				if (match && output < capacity) {
					ext2_dir_entry_t *out =
						&entries[output++];
					*out = (ext2_dir_entry_t){0};
					out->inode = ino;
					out->rec_len = length;
					out->name_len = namesize;
					out->file_type =
						(fs->super.feature_incompat & 2)
							? entry[7]
							: 0;
					copy_bytes(out->name, entry + 8,
						   namesize);
					if (name || output == capacity) {
						kfree(buffer);
						return output;
					}
				}
			}
			position += length;
		}
		offset += take;
	}
	kfree(buffer);
	return output;
invalid:
	kfree(buffer);
	return -1;
}
static struct ext2_instance *load_instance(device_id_t device)
{
	block_device_t *disk = blk_device_lookup(device);
	if (!disk || disk->sector_size != 512)
		return 0;
	struct ext2_instance *fs = (void *)kzalloc(sizeof(*fs));
	if (!fs)
		return 0;
	fs->device = device;
	if (blk_read_id(device, 2, (uint8_t *)&fs->super, 2))
		goto invalid;
	ext2_superblock_t *sb = &fs->super;
	if (sb->magic != 0xef53 || sb->revision_level > 1 ||
	    sb->block_size > 2 || !sb->blocks_per_group ||
	    !sb->inodes_per_group || !sb->inodes_count ||
	    sb->blocks_count <= sb->first_data_block ||
	    (sb->feature_incompat & ~2U) || (sb->feature_ro_compat & ~3U) ||
	    (sb->feature_compat & 4U) || !(sb->state & 1U))
		goto invalid;
	fs->fs.block_size = 1024U << sb->block_size;
	fs->fs.inode_size = sb->revision_level ? sb->inode_size : 128;
	if (sb->first_data_block != (fs->fs.block_size == 1024 ? 1U : 0U) ||
	    fs->fs.inode_size < 128 || fs->fs.inode_size > fs->fs.block_size ||
	    (fs->fs.inode_size & (fs->fs.inode_size - 1)) ||
	    sb->blocks_per_group > fs->fs.block_size * 8 ||
	    sb->inodes_per_group > fs->fs.block_size * 8 ||
	    (uint64_t)sb->blocks_count * (fs->fs.block_size >> 9) >
		    disk->sectors)
		goto invalid;
	fs->fs.blocks_per_group = sb->blocks_per_group;
	fs->fs.inodes_per_group = sb->inodes_per_group;
	fs->fs.groups_count = (sb->blocks_count - sb->first_data_block - 1) /
				      sb->blocks_per_group +
			      1;
	if (fs->fs.groups_count > 65536 ||
	    (uint64_t)fs->fs.groups_count * sb->inodes_per_group <
		    sb->inodes_count)
		goto invalid;
	fs->fs.superblock = sb;
	uint32_t bytes = fs->fs.groups_count * sizeof(ext2_group_desc_t);
	fs->fs.group_descs = (void *)kmalloc(bytes);
	if (!fs->fs.group_descs)
		goto invalid;
	uint8_t *scratch = (void *)kmalloc(fs->fs.block_size);
	if (!scratch)
		goto invalid;
	for (uint32_t offset = 0; offset < bytes;) {
		uint32_t take = bytes - offset;
		if (take > fs->fs.block_size)
			take = fs->fs.block_size;
		if (read_block(fs,
			       sb->first_data_block + 1 +
				       offset / fs->fs.block_size,
			       scratch)) {
			kfree(scratch);
			goto invalid;
		}
		copy_bytes((uint8_t *)fs->fs.group_descs + offset, scratch,
			   take);
		offset += take;
	}
	kfree(scratch);
	for (uint32_t i = 0; i < fs->fs.groups_count; i++) {
		uint32_t table = fs->fs.group_descs[i].inode_table;
		uint64_t table_blocks =
			((uint64_t)sb->inodes_per_group * fs->fs.inode_size +
			 fs->fs.block_size - 1) >>
			(10 + sb->block_size);
		if (!table || table >= sb->blocks_count ||
		    table_blocks > sb->blocks_count - table)
			goto invalid;
	}
	ext2_inode_t root;
	if (read_inode(fs, 2, &root) || (root.mode & TYPE_MASK) != EXT2_S_IFDIR)
		goto invalid;
	return fs;
invalid:
	kfree(fs->fs.group_descs);
	kfree(fs);
	return 0;
}
struct open_inode {
	struct ext2_instance *fs;
	ext2_inode_t inode;
};
static int open_path(void *context, const char *path, uint32_t flags,
		     vfs_file_t *file)
{
	struct ext2_instance *fs = context;
	uint32_t number = 2;
	if (flags & (VFS_WRITE | VFS_CREATE | VFS_TRUNCATE))
		return VFS_ERR_ACCESS;
	while (*path) {
		while (*path == '/')
			path++;
		if (!*path)
			break;
		char name[256];
		uint32_t length = 0;
		while (*path && *path != '/') {
			if (length == 255)
				return VFS_ERR_INVALID;
			name[length++] = *path++;
		}
		name[length] = 0;
		ext2_dir_entry_t entry;
		if (directory_scan(fs, number, name, &entry, 1) != 1)
			return VFS_ERR_NOT_FOUND;
		number = entry.inode;
	}
	struct open_inode *opened = (void *)kmalloc(sizeof(*opened));
	if (!opened)
		return VFS_ERR_NO_SPACE;
	opened->fs = fs;
	if (read_inode(fs, number, &opened->inode) ||
	    (opened->inode.mode & TYPE_MASK) != EXT2_S_IFREG ||
	    opened->inode.dir_acl) {
		kfree(opened);
		return VFS_ERR_UNSUPPORTED;
	}
	file->private_data = opened;
	file->seekable = 1;
	return 0;
}
static int32_t read_open(vfs_file_t *file, void *buffer, uint32_t size)
{
	struct open_inode *opened = file->private_data;
	int result = read_contents(opened->fs, &opened->inode, file->position,
				   buffer, size);
	if (result > 0)
		file->position += result;
	return result;
}
static void close_open(vfs_file_t *file)
{
	kfree(file->private_data);
}
static const vfs_operations_t ext2_operations = {open_path, read_open, 0, 0,
						 0,	    close_open};
int ext2_mount(const char *path, device_id_t device)
{
	if (instance_count == MAX_EXT2_MOUNTS)
		return -1;
	struct ext2_instance *fs = load_instance(device);
	if (!fs)
		return -1;
	int error = vfs_mount(path, &ext2_operations, fs);
	if (error) {
		kfree(fs->fs.group_descs);
		kfree(fs);
		return error;
	}
	instances[instance_count++] = fs;
	return 0;
}
int ext2_init(device_id_t device)
{
	if (legacy)
		return legacy->device == device ? 0 : -1;
	legacy = load_instance(device);
	return legacy ? 0 : -1;
}
int ext2_read_inode(uint32_t number, ext2_inode_t *inode)
{
	return legacy ? read_inode(legacy, number, inode) : -1;
}
int ext2_read_file(uint32_t number, uint32_t offset, uint8_t *buffer,
		   uint32_t size)
{
	ext2_inode_t inode;
	if (!legacy || (!buffer && size) ||
	    read_inode(legacy, number, &inode) ||
	    (inode.mode & TYPE_MASK) == EXT2_S_IFLNK ||
	    ((inode.mode & TYPE_MASK) == EXT2_S_IFREG && inode.dir_acl))
		return -1;
	return read_contents(legacy, &inode, offset, buffer, size);
}
int ext2_find_entry(uint32_t number, const char *name, ext2_dir_entry_t *entry)
{
	return legacy && name && entry &&
			       directory_scan(legacy, number, name, entry, 1) ==
				       1
		       ? 0
		       : -1;
}
int ext2_list_dir(uint32_t number, ext2_dir_entry_t *entries, uint32_t capacity)
{
	return legacy && entries && capacity
		       ? directory_scan(legacy, number, 0, entries, capacity)
		       : -1;
}
int ext2_write_inode(uint32_t n, ext2_inode_t *i)
{
	(void)n;
	(void)i;
	return VFS_ERR_UNSUPPORTED;
}
int ext2_write_file(uint32_t n, uint32_t o, uint8_t *b, uint32_t s)
{
	(void)n;
	(void)o;
	(void)b;
	(void)s;
	return VFS_ERR_UNSUPPORTED;
}
int ext2_create_file(uint32_t n, const char *s, uint16_t m)
{
	(void)n;
	(void)s;
	(void)m;
	return VFS_ERR_UNSUPPORTED;
}
int ext2_create_dir(uint32_t n, const char *s)
{
	(void)n;
	(void)s;
	return VFS_ERR_UNSUPPORTED;
}
int ext2_delete(uint32_t n, const char *s)
{
	(void)n;
	(void)s;
	return VFS_ERR_UNSUPPORTED;
}
ext2_fs_t *ext2_get_fs(void)
{
	return legacy ? &legacy->fs : 0;
}
void ext2_print_info(void)
{
	if (legacy)
		printf("[ext2] block=%u inode=%u groups=%u (read-only)\n",
		       legacy->fs.block_size, legacy->fs.inode_size,
		       legacy->fs.groups_count);
}

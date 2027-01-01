#include "ext2_internal.h"
#include <block_device.h>
#include <heap.h>
#include <vfs.h>
#include <printf.h>
#include <stddef.h>

#define MAX_EXT2_MOUNTS 4U
static struct ext2_instance *instances[MAX_EXT2_MOUNTS], *legacy;
static uint32_t instance_count;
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
int ext2_read_block(struct ext2_instance *fs, uint32_t number, void *buffer)
{
	if (number >= fs->super.blocks_count)
		return -1;
	uint32_t sectors = fs->fs.block_size >> 9;
	return blk_read_id(fs->vfs.device, (uint64_t)number * sectors, buffer,
			   sectors);
}
/* Resolve direct, single, double and triple indirect pointers. Zero is a hole.
 */
static int data_block(struct ext2_instance *fs, const uint32_t *blocks,
		      uint32_t logical, uint32_t *result)
{
	uint32_t fanout = fs->fs.block_size / 4, level, pointer, span = fanout;
	if (logical < 12) {
		*result = blocks[logical];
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
	pointer = blocks[11 + level];
	uint32_t *buffer = (void *)kmalloc(fs->fs.block_size);
	if (!buffer)
		return -1;
	while (level && pointer) {
		if (ext2_read_block(fs, pointer, buffer)) {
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
int ext2_read_contents(struct ext2_instance *fs, uint64_t file_size,
		       const uint32_t *blocks, uint64_t offset,
		       void *buffer, uint32_t size)
{
	uint32_t copied = 0;
	if (offset >= file_size)
		return 0;
	if (size > file_size - offset)
		size = file_size - offset;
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
		if (data_block(fs, blocks, (uint32_t)offset / fs->fs.block_size,
			       &block) ||
		    (block && ext2_read_block(fs, block, scratch))) {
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
int ext2_scan_directory(struct ext2_instance *fs, uint32_t number,
			  const char *name, ext2_dir_entry_t *entries,
			  uint32_t capacity)
{
	vfs_inode_t *inode;
	if (ext2_get_inode(fs, number, &inode) ||
	    inode->type != VFS_INODE_DIRECTORY)
		return -1;
	uint8_t *buffer = (void *)kmalloc(fs->fs.block_size);
	if (!buffer)
		return -1;
	uint32_t output = 0;
	for (uint32_t offset = 0; offset < inode->size;) {
		uint32_t take = inode->size - offset;
		if (take > fs->fs.block_size)
			take = fs->fs.block_size;
		if (ext2_read_inode_contents(inode, offset, buffer, take) !=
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
static struct ext2_instance *load_instance(device_id_t device, uint32_t flags)
{
	block_device_t *disk = blk_device_lookup(device);
	if (!disk || disk->sector_size != 512)
		return 0;
	struct ext2_instance *fs = (void *)kzalloc(sizeof(*fs));
	if (!fs)
		return 0;
	fs->vfs.device = device;
	fs->vfs.private_data = fs;
	fs->vfs.operations = &ext2_super_operations;
	fs->vfs.file_ops = &ext2_file_operations;
	fs->vfs.readonly = !!(flags & EXT2_MOUNT_READ_ONLY);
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
	/* Writable support excludes journals, non-Linux inode tails and extensions
	 * whose allocation or write semantics are not implemented here.
	 */
	if (!fs->vfs.readonly && (sb->creator_os != 0 ||
	    (sb->feature_compat & ~0x38U) || sb->fragment_size != sb->block_size ||
	    (sb->revision_level && (sb->first_ino < 11 ||
				    sb->first_ino > sb->inodes_count))))
		goto invalid;
	if (sb->inodes_count > 0x7fffffffU)
		goto invalid;
	fs->fs.block_size = 1024U << sb->block_size;
	fs->vfs.block_size = fs->fs.block_size;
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
		if (ext2_read_block(fs,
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
		if (!fs->vfs.readonly) {
			ext2_group_desc_t *gd = &fs->fs.group_descs[i];
			uint32_t first = sb->first_data_block + i * sb->blocks_per_group;
			uint32_t count = sb->blocks_count - first;

			if (count > sb->blocks_per_group)
				count = sb->blocks_per_group;
			if (ext2_group_has_super(fs, i)) {
				uint32_t prefix = 1 + (bytes + fs->fs.block_size - 1) /
						      fs->fs.block_size;

				if (sb->feature_compat & 0x10)
					prefix += sb->reserved[2] | (sb->reserved[3] << 8);
				if (prefix > count || table < first + prefix ||
				    gd->block_bitmap < first + prefix ||
				    gd->inode_bitmap < first + prefix)
					goto invalid;
			}
			if (table < first || table >= first + count ||
			    table_blocks > first + count - table ||
			    gd->block_bitmap < first || gd->block_bitmap >= first + count ||
			    gd->inode_bitmap < first || gd->inode_bitmap >= first + count ||
			    gd->block_bitmap == gd->inode_bitmap ||
			    (gd->block_bitmap >= table && gd->block_bitmap - table < table_blocks) ||
			    (gd->inode_bitmap >= table && gd->inode_bitmap - table < table_blocks) ||
			    gd->free_blocks_count > count ||
			    gd->free_inodes_count > sb->inodes_per_group)
				goto invalid;
		}
	}
	ext2_inode_t root;
	if (ext2_read_disk_inode(fs, 2, &root) ||
	    (root.mode & EXT2_TYPE_MASK) != EXT2_S_IFDIR)
		goto invalid;
	/* This instance retains its block ID for all subsequent I/O. */
	if (blk_device_get_ref(disk))
		goto invalid;
	return fs;
invalid:
	kfree(fs->fs.group_descs);
	kfree(fs);
	return 0;
}
struct ext2_instance *ext2_find_instance(device_id_t device)
{
	uint32_t i;

	if (legacy && legacy->vfs.device == device)
		return legacy;
	for (i = 0; i < instance_count; i++) {
		if (instances[i]->vfs.device == device)
			return instances[i];
	}
	return 0;
}

int ext2_mount_flags(const char *path, device_id_t device, uint32_t flags)
{
	if (flags & ~EXT2_MOUNT_READ_ONLY)
		return VFS_ERR_INVALID;
	if (legacy && legacy->vfs.device == device)
		return VFS_ERR_BUSY;
	for (uint32_t i = 0; i < instance_count; i++) {
		if (instances[i]->vfs.device == device)
			return VFS_ERR_BUSY;
	}
	if (instance_count == MAX_EXT2_MOUNTS)
		return -1;
	struct ext2_instance *fs = load_instance(device, flags);
	if (!fs)
		return -1;
	int error = ext2_get_inode(fs, 2, &fs->vfs.root);

	if (!error)
		error = vfs_mount(path, &fs->vfs);
	if (error) {
		ext2_release_inodes(fs);
		blk_device_put_ref(blk_device_lookup(device));
		kfree(fs->fs.group_descs);
		kfree(fs);
		return error;
	}
	instances[instance_count++] = fs;
	return 0;
}
int ext2_mount(const char *path, device_id_t device)
{
	return ext2_mount_flags(path, device, 0);
}

int ext2_init(device_id_t device)
{
	if (legacy)
		return legacy->vfs.device == device ? 0 : -1;
	for (uint32_t i = 0; i < instance_count; i++) {
		if (instances[i]->vfs.device == device) {
			legacy = instances[i];
			return 0;
		}
	}
	legacy = load_instance(device, 0);
	return legacy ? 0 : -1;
}
int ext2_read_inode(uint32_t number, ext2_inode_t *inode)
{
	return legacy ? ext2_read_disk_inode(legacy, number, inode) : -1;
}
int ext2_read_file(uint32_t number, uint32_t offset, uint8_t *buffer,
		   uint32_t size)
{
	ext2_inode_t inode;
	if (!legacy || (!buffer && size) ||
	    ext2_read_disk_inode(legacy, number, &inode) ||
	    (inode.mode & EXT2_TYPE_MASK) == EXT2_S_IFLNK ||
	    ((inode.mode & EXT2_TYPE_MASK) == EXT2_S_IFREG && inode.dir_acl))
		return -1;
	return ext2_read_contents(legacy, inode.size, inode.block, offset, buffer,
				  size);
}
int ext2_find_entry(uint32_t number, const char *name, ext2_dir_entry_t *entry)
{
	return legacy && name && entry &&
			       ext2_scan_directory(legacy, number, name, entry, 1) ==
				       1
		       ? 0
		       : -1;
}
int ext2_list_dir(uint32_t number, ext2_dir_entry_t *entries, uint32_t capacity)
{
	return legacy && entries && capacity
		       ? ext2_scan_directory(legacy, number, 0, entries, capacity)
		       : -1;
}
/* Raw callers may update attributes, never bypass allocation bookkeeping. */
int ext2_write_inode(uint32_t number, ext2_inode_t *inode)
{
	struct ext2_transaction *tx;
	ext2_inode_t old;
	uint32_t i;
	int error;

	if (!legacy || !inode)
		return VFS_ERR_INVALID;
	if (legacy->vfs.readonly || legacy->failed)
		return VFS_ERR_READ_ONLY;
	tx = ext2_tx_begin(legacy);
	if (!tx)
		return VFS_ERR_NO_SPACE;
	error = ext2_tx_inode(tx, number, &old, 0);
	if (!error && (!old.links_count || old.flags ||
	    old.size != inode->size || old.blocks != inode->blocks ||
	    old.links_count != inode->links_count || old.flags != inode->flags ||
	    old.file_acl != inode->file_acl || old.dir_acl != inode->dir_acl ||
	    (old.mode & EXT2_TYPE_MASK) != (inode->mode & EXT2_TYPE_MASK)))
		error = VFS_ERR_INVALID;
	for (i = 0; !error && i < 15; i++) {
		if (old.block[i] != inode->block[i])
			error = VFS_ERR_INVALID;
	}
	if (!error) {
		old.mode = inode->mode;
		old.uid = inode->uid;
		old.gid = inode->gid;
		old.osd2[4] = inode->osd2[4];
		old.osd2[5] = inode->osd2[5];
		old.osd2[6] = inode->osd2[6];
		old.osd2[7] = inode->osd2[7];
		old.atime = inode->atime;
		old.mtime = inode->mtime;
		old.ctime = inode->ctime;
		error = ext2_tx_inode(tx, number, &old, 1);
	}
	if (error) {
		ext2_tx_abort(tx);
		return error;
	}
	error = ext2_tx_commit(tx);
	return error ? error : ext2_refresh_inode(legacy, number);
}

int ext2_write_file(uint32_t number, uint32_t offset, uint8_t *buffer,
		    uint32_t size)
{
	vfs_inode_t *inode;
	int error;

	if (!legacy)
		return VFS_ERR_INVALID;
	error = ext2_get_inode(legacy, number, &inode);
	if (error)
		return error;
	if (inode->type != VFS_INODE_REGULAR)
		return VFS_ERR_ACCESS;
	return ext2_write_contents(inode, offset, buffer, size);
}

int ext2_create_file(uint32_t parent, const char *name, uint16_t mode)
{
	vfs_inode_t *directory, *inode;
	ext2_inode_t disk;
	int error;

	if (!legacy)
		return VFS_ERR_INVALID;
	error = ext2_get_inode(legacy, parent, &directory);
	if (!error)
		error = ext2_create_node(directory, name, &inode, 0);
	if (error)
		return error;
	error = ext2_read_disk_inode(legacy, inode->number, &disk);
	if (!error) {
		disk.mode = EXT2_S_IFREG | (mode & 07777);
		error = ext2_write_inode(inode->number, &disk);
	}
	return error ? error : (int)inode->number;
}

int ext2_create_dir(uint32_t parent, const char *name)
{
	vfs_inode_t *directory, *inode;
	int error;

	if (!legacy)
		return VFS_ERR_INVALID;
	error = ext2_get_inode(legacy, parent, &directory);
	if (!error)
		error = ext2_create_node(directory, name, &inode, 1);
	return error ? error : (int)inode->number;
}

int ext2_delete(uint32_t parent, const char *name)
{
	vfs_inode_t *directory, *inode;
	ext2_dir_entry_t entry;
	int error;

	if (!legacy)
		return VFS_ERR_INVALID;
	error = ext2_get_inode(legacy, parent, &directory);
	if (!error && ext2_scan_directory(legacy, parent, name, &entry, 1) != 1)
		error = VFS_ERR_NOT_FOUND;
	if (!error)
		error = ext2_get_inode(legacy, entry.inode, &inode);
	return error ? error : ext2_remove_node(directory, name,
					 inode->type == VFS_INODE_DIRECTORY);
}

int ext2_sync(void)
{
	return legacy ? ext2_sync_instance(&legacy->vfs) : VFS_ERR_INVALID;
}

ext2_fs_t *ext2_get_fs(void)
{
	return legacy ? &legacy->fs : 0;
}
void ext2_print_info(void)
{
	if (legacy)
		printf("[ext2] block=%u inode=%u groups=%u\n",
		       legacy->fs.block_size, legacy->fs.inode_size,
		       legacy->fs.groups_count);
}

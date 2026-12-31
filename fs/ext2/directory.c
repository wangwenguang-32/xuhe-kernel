#include "ext2_internal.h"
#include <heap.h>

static uint16_t get16(const uint8_t *p)
{
	return p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get32(const uint8_t *p)
{
	return get16(p) | ((uint32_t)get16(p + 2) << 16);
}

static void put16(uint8_t *p, uint16_t value)
{
	p[0] = value;
	p[1] = value >> 8;
}

static void put32(uint8_t *p, uint32_t value)
{
	put16(p, value);
	put16(p + 2, value >> 16);
}

static uint32_t name_length(const char *name)
{
	uint32_t length = 0;

	if (!name || !*name)
		return 0;
	while (name[length]) {
		if (name[length] == '/' || length == 255)
			return 0;
		length++;
	}
	if ((length == 1 && name[0] == '.') ||
	    (length == 2 && name[0] == '.' && name[1] == '.'))
		return 0;
	return length;
}

static uint32_t entry_name(struct ext2_instance *fs, uint8_t *entry)
{
	return fs->super.feature_incompat & 2 ? entry[6] : get16(entry + 6);
}

static int valid_entry(struct ext2_instance *fs, uint8_t *entry, uint32_t left)
{
	uint32_t length, names;

	if (left < 8)
		return 0;
	length = get16(entry + 4);
	names = entry_name(fs, entry);
	return length >= 8 && !(length & 3) && length <= left &&
	       names <= 255 && names <= length - 8 &&
	       get32(entry) <= fs->super.inodes_count;
}

static void set_entry(struct ext2_instance *fs, uint8_t *entry, uint32_t number,
		      const char *name, uint32_t length, uint32_t record,
		      int directory)
{
	uint32_t i;

	for (i = 0; i < record; i++)
		entry[i] = 0;
	put32(entry, number);
	put16(entry + 4, record);
	put16(entry + 6, length);
	if (fs->super.feature_incompat & 2)
		entry[7] = directory ? 2 : 1;
	for (i = 0; i < length; i++)
		entry[8 + i] = name[i];
}

static int match(struct ext2_instance *fs, uint8_t *entry, const char *name,
		 uint32_t length)
{
	uint32_t i;

	if (!get32(entry) || entry_name(fs, entry) != length)
		return 0;
	for (i = 0; i < length; i++) {
		if (entry[8 + i] != (uint8_t)name[i])
			return 0;
	}
	return 1;
}

static int insert_entry(struct ext2_transaction *tx, struct ext2_instance *fs,
			ext2_inode_t *parent, const char *name, uint32_t number,
			int directory)
{
	uint32_t length = name_length(name), needed = (8 + length + 3) & ~3U;
	uint32_t logical, block, position, record, used, size = fs->fs.block_size;
	uint8_t *data, *slot;
	int error;

	if (!length || parent->size % size || parent->flags ||
	    parent->size > 0x7fffffffU - size)
		return VFS_ERR_UNSUPPORTED;
	for (logical = 0; logical <= parent->size / size; logical++) {
		error = ext2_map_write(tx, parent, logical, 1, &block);
		if (error)
			return error;
		data = ext2_tx_block(tx, block);
		if (!data)
			return VFS_ERR_NO_SPACE;
		if (logical == parent->size / size) {
			set_entry(fs, data, number, name, length, size, directory);
			parent->size += size;
			return 0;
		}
		for (position = 0; position < size; position += record) {
			slot = data + position;
			if (!valid_entry(fs, slot, size - position))
				return VFS_ERR_IO;
			record = get16(slot + 4);
			used = get32(slot) ? (8 + entry_name(fs, slot) + 3) & ~3U : 0;
			if (record - used < needed)
				continue;
			if (used)
				put16(slot + 4, used);
			set_entry(fs, slot + used, number, name, length,
				  record - used, directory);
			return 0;
		}
	}
	return VFS_ERR_NO_SPACE;
}

/* Return the matched inode and optionally remove its name in staged data. */
static int find_entry(struct ext2_transaction *tx, struct ext2_instance *fs,
		      ext2_inode_t *parent, const char *name, uint32_t *number)
{
	uint32_t length = name_length(name), logical, block, position, record;
	uint32_t previous, size = fs->fs.block_size;
	uint8_t *data;
	int error;

	if (!length)
		return VFS_ERR_INVALID;
	if (parent->size % size || parent->flags)
		return VFS_ERR_UNSUPPORTED;
	for (logical = 0; logical < parent->size / size; logical++) {
		error = ext2_map_write(tx, parent, logical, 0, &block);
		if (error || !block)
			return error ? error : VFS_ERR_IO;
		data = ext2_tx_block(tx, block);
		if (!data)
			return VFS_ERR_NO_SPACE;
		previous = size;
		for (position = 0; position < size; position += record) {
			if (!valid_entry(fs, data + position, size - position))
				return VFS_ERR_IO;
			record = get16(data + position + 4);
			if (match(fs, data + position, name, length)) {
				*number = get32(data + position);
				if (previous != size)
					put16(data + previous + 4,
					      get16(data + previous + 4) + record);
				else
					put32(data + position, 0);
				return 0;
			}
			previous = position;
		}
	}
	return VFS_ERR_NOT_FOUND;
}

static int empty_directory(struct ext2_transaction *tx, struct ext2_instance *fs,
			   ext2_inode_t *inode, uint32_t self, uint32_t parent)
{
	uint32_t logical, block, position, record, names, number;
	uint32_t size = fs->fs.block_size, dots = 0;
	uint8_t *data = (void *)kmalloc(size);
	int error = 0;

	if (!data)
		return VFS_ERR_NO_SPACE;
	if (!inode->size || inode->size % size)
		error = VFS_ERR_IO;
	for (logical = 0; !error && logical < inode->size / size; logical++) {
		error = ext2_map_write(tx, inode, logical, 0, &block);
		if (!error && !block)
			error = VFS_ERR_IO;
		if (!error)
			error = ext2_tx_read(tx, block, data);
		for (position = 0; !error && position < size; position += record) {
			record = 0;
			if (!valid_entry(fs, data + position, size - position)) {
				error = VFS_ERR_IO;
				break;
			}
			record = get16(data + position + 4);
			number = get32(data + position);
			names = entry_name(fs, data + position);
			if (!number)
				continue;
			if (names == 1 && data[position + 8] == '.' && number == self)
				dots |= 1;
			else if (names == 2 && data[position + 8] == '.' &&
				 data[position + 9] == '.' && number == parent)
				dots |= 2;
			else
				error = VFS_ERR_NOT_EMPTY;
		}
	}
	kfree(data);
	return error ? error : (dots == 3 ? 0 : VFS_ERR_IO);
}

int ext2_create_node(vfs_inode_t *parent, const char *name,
		     vfs_inode_t **result, int directory)
{
	struct ext2_instance *fs = ext2_inode_instance(parent);
	struct ext2_transaction *tx;
	ext2_inode_t disk_parent = {0}, child = {0};
	ext2_dir_entry_t existing;
	uint32_t number = 0, block;
	uint8_t *data;
	int error;

	*result = 0;
	if (fs->vfs.readonly || fs->failed)
		return VFS_ERR_READ_ONLY;
	if (!name_length(name) || parent->type != VFS_INODE_DIRECTORY)
		return VFS_ERR_INVALID;
	error = ext2_scan_directory(fs, parent->number, name, &existing, 1);
	if (error != 0)
		return error > 0 ? VFS_ERR_EXISTS : VFS_ERR_IO;
	tx = ext2_tx_begin(fs);
	if (!tx)
		return VFS_ERR_NO_SPACE;
	error = ext2_tx_inode(tx, parent->number, &disk_parent, 0);
	if (!error && (disk_parent.flags || disk_parent.file_acl || disk_parent.faddr))
		error = VFS_ERR_UNSUPPORTED;
	if (!error)
		error = ext2_alloc_number(tx, 1, &number, directory);
	child.mode = directory ? EXT2_S_IFDIR | 0755 : EXT2_S_IFREG | 0644;
	child.uid = parent->uid;
	child.gid = parent->gid;
	child.osd2[4] = parent->uid >> 16;
	child.osd2[5] = parent->uid >> 24;
	child.osd2[6] = parent->gid >> 16;
	child.osd2[7] = parent->gid >> 24;
	child.links_count = directory ? 2 : 1;
	child.atime = child.mtime = child.ctime = ext2_now();
	disk_parent.mtime = disk_parent.ctime = child.ctime;
	if (!error && directory) {
		if (disk_parent.links_count == 0xffffU)
			error = VFS_ERR_NO_SPACE;
		else
			error = ext2_map_write(tx, &child, 0, 1, &block);
		if (!error) {
			data = ext2_tx_block(tx, block);
			if (!data)
				error = VFS_ERR_NO_SPACE;
			else {
				set_entry(fs, data, number, ".", 1, 12, 1);
				set_entry(fs, data + 12, parent->number, "..", 2,
					  fs->fs.block_size - 12, 1);
				child.size = fs->fs.block_size;
				disk_parent.links_count++;
			}
		}
	}
	if (!error)
		error = insert_entry(tx, fs, &disk_parent, name, number, directory);
	if (!error)
		error = ext2_tx_inode(tx, number, &child, 2);
	if (!error)
		error = ext2_tx_inode(tx, parent->number, &disk_parent, 1);
	if (error) {
		ext2_tx_abort(tx);
		return error;
	}
	error = ext2_tx_commit(tx);
	if (!error)
		error = ext2_refresh_inode(fs, parent->number);
	if (!error)
		error = ext2_get_inode(fs, number, result);
	return error;
}

int ext2_remove_node(vfs_inode_t *parent, const char *name, int directory)
{
	struct ext2_instance *fs = ext2_inode_instance(parent);
	struct ext2_transaction *tx;
	ext2_inode_t disk_parent, child;
	vfs_inode_t *inode;
	uint32_t number = 0;
	int error, orphan = 0;

	if (fs->vfs.readonly || fs->failed)
		return VFS_ERR_READ_ONLY;
	if (!name_length(name) || parent->type != VFS_INODE_DIRECTORY)
		return VFS_ERR_INVALID;
	tx = ext2_tx_begin(fs);
	if (!tx)
		return VFS_ERR_NO_SPACE;
	error = ext2_tx_inode(tx, parent->number, &disk_parent, 0);
	if (!error && (disk_parent.flags || disk_parent.file_acl || disk_parent.faddr))
		error = VFS_ERR_UNSUPPORTED;
	if (!error)
		error = find_entry(tx, fs, &disk_parent, name, &number);
	if (!error)
		error = ext2_get_inode(fs, number, &inode);
	if (!error && ((inode->type == VFS_INODE_DIRECTORY) != directory))
		error = VFS_ERR_ACCESS;
	if (!error)
		error = ext2_tx_inode(tx, number, &child, 0);
	if (!error && (child.flags || child.file_acl || child.faddr))
		error = VFS_ERR_UNSUPPORTED;
	if (!error && directory)
		error = empty_directory(tx, fs, &child, number, parent->number);
	if (!error && (!child.links_count ||
		       (directory && (child.links_count != 2 || disk_parent.links_count < 2))))
		error = VFS_ERR_IO;
	if (!error) {
		if (directory) {
			child.links_count = 0;
			disk_parent.links_count--;
		} else {
			child.links_count--;
		}
		child.ctime = disk_parent.mtime = disk_parent.ctime = ext2_now();
		if (!child.links_count) {
			child.dtime = child.ctime;
			if (inode->references)
				orphan = 1;
			else {
				error = ext2_drop_blocks(tx, &child);
				if (!error)
					error = ext2_free_number(tx, 1, number, directory);
			}
		}
	}
	if (!error)
		error = ext2_tx_inode(tx, number, &child, 1);
	if (!error)
		error = ext2_tx_inode(tx, parent->number, &disk_parent, 1);
	if (error) {
		ext2_tx_abort(tx);
		return error;
	}
	error = ext2_tx_commit(tx);
	if (!error) {
		fs->orphans += orphan;
		error = ext2_refresh_inode(fs, parent->number);
		if (!error)
			error = ext2_refresh_inode(fs, number);
	}
	return error;
}

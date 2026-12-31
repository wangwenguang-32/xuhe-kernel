#include "ext2_internal.h"
#include <block_device.h>
#include <heap.h>
#include <rtc.h>

#define TX_BLOCKS 256U

uint32_t ext2_now(void)
{
	static const uint16_t before_month[12] = {
		0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334
	};
	uint8_t second, minute, hour, day, month, year;
	uint32_t full_year, days, y;

	rtc_read_datetime(&second, &minute, &hour, &day, &month, &year);
	if (!month || month > 12 || !day || day > 31 || hour > 23 ||
	    minute > 59 || second > 59)
		return 1;
	full_year = 2000U + year;
	days = 0;
	for (y = 1970; y < full_year; y++)
		days += 365 + (!(y % 4) && (y % 100 || !(y % 400)));
	days += before_month[month - 1] + day - 1;
	if (month > 2 && !(full_year % 4) &&
	    (full_year % 100 || !(full_year % 400)))
		days++;
	return days * 86400U + hour * 3600U + minute * 60U + second;
}

struct tx_block {
	uint32_t number;
	uint8_t *data;
};

struct ext2_transaction {
	struct ext2_instance *fs;
	uint32_t count;
	int error;
	struct tx_block blocks[TX_BLOCKS];
};

static void copy(void *out, const void *in, uint32_t size)
{
	uint32_t i;

	for (i = 0; i < size; i++)
		((uint8_t *)out)[i] = ((const uint8_t *)in)[i];
}

struct ext2_transaction *ext2_tx_begin(struct ext2_instance *fs)
{
	struct ext2_transaction *tx;

	if (fs->vfs.readonly || fs->failed)
		return 0;
	tx = (void *)kzalloc(sizeof(*tx));
	if (tx)
		tx->fs = fs;
	return tx;
}

void ext2_tx_abort(struct ext2_transaction *tx)
{
	uint32_t i;

	if (!tx)
		return;
	for (i = 0; i < tx->count; i++)
		kfree(tx->blocks[i].data);
	kfree(tx);
}

uint8_t *ext2_tx_block(struct ext2_transaction *tx, uint32_t number)
{
	struct tx_block *entry;
	uint32_t i;

	if (tx->error)
		return 0;
	for (i = 0; i < tx->count; i++) {
		if (tx->blocks[i].number == number)
			return tx->blocks[i].data;
	}
	if (number >= tx->fs->super.blocks_count || tx->count == TX_BLOCKS) {
		tx->error = VFS_ERR_NO_SPACE;
		return 0;
	}
	entry = &tx->blocks[tx->count];
	entry->data = (void *)kmalloc(tx->fs->fs.block_size);
	if (!entry->data) {
		tx->error = VFS_ERR_NO_SPACE;
		return 0;
	}
	if (ext2_read_block(tx->fs, number, entry->data)) {
		kfree(entry->data);
		tx->error = VFS_ERR_IO;
		return 0;
	}
	entry->number = number;
	tx->count++;
	return entry->data;
}

int ext2_tx_read(struct ext2_transaction *tx, uint32_t number, void *buffer)
{
	uint32_t i;

	for (i = 0; i < tx->count; i++) {
		if (tx->blocks[i].number == number) {
			copy(buffer, tx->blocks[i].data, tx->fs->fs.block_size);
			return 0;
		}
	}
	return ext2_read_block(tx->fs, number, buffer) ? VFS_ERR_IO : 0;
}

static ext2_superblock_t *tx_super(struct ext2_transaction *tx)
{
	uint32_t size = tx->fs->fs.block_size;
	uint8_t *data = ext2_tx_block(tx, 1024 / size);

	return data ? (void *)(data + 1024 % size) : 0;
}

static ext2_group_desc_t *tx_group(struct ext2_transaction *tx, uint32_t group)
{
	uint32_t size = tx->fs->fs.block_size;
	uint32_t offset = group * sizeof(ext2_group_desc_t);
	uint8_t *data = ext2_tx_block(tx, tx->fs->super.first_data_block + 1 +
					 offset / size);

	return data ? (void *)(data + offset % size) : 0;
}

static int raw_write(struct ext2_instance *fs, uint32_t block, const void *data)
{
	uint32_t sectors = fs->fs.block_size >> 9;

	return blk_write_id(fs->vfs.device, (uint64_t)block * sectors, data, sectors);
}

int ext2_tx_commit(struct ext2_transaction *tx)
{
	struct ext2_instance *fs = tx->fs;
	ext2_superblock_t *super;
	uint8_t *marker;
	uint32_t i, size = fs->fs.block_size;
	int error = tx->error;

	if (error) {
		ext2_tx_abort(tx);
		return error;
	}
	/* Publish an unclean marker before any staged mutation is submitted. */
	marker = (void *)kmalloc(size);
	if (!marker) {
		ext2_tx_abort(tx);
		return VFS_ERR_NO_SPACE;
	}
	if (ext2_read_block(fs, 1024 / size, marker))
		error = VFS_ERR_IO;
	if (!error) {
		((ext2_superblock_t *)(marker + 1024 % size))->state &= ~1U;
		if (raw_write(fs, 1024 / size, marker) || blk_sync_id(fs->vfs.device))
			error = VFS_ERR_IO;
	}
	kfree(marker);
	super = tx_super(tx);
	if (!super)
		error = tx->error;
	else {
		super->state &= ~1U;
		super->wtime = ext2_now();
	}
	for (i = 0; !error && i < tx->count; i++) {
		if (raw_write(fs, tx->blocks[i].number, tx->blocks[i].data))
			error = VFS_ERR_IO;
	}
	if (!error && blk_sync_id(fs->vfs.device))
		error = VFS_ERR_IO;
	if (error) {
		/* The disk/cache may now contain a partial update. No further writes. */
		fs->failed = 1;
		fs->vfs.readonly = 1;
	} else {
		copy(&fs->super, super, sizeof(fs->super));
		for (i = 0; i < fs->fs.groups_count; i++) {
			uint32_t offset = i * sizeof(ext2_group_desc_t);
			uint32_t block = fs->super.first_data_block + 1 + offset / size;
			uint32_t j;

			for (j = 0; j < tx->count; j++) {
				if (tx->blocks[j].number == block)
					copy(&fs->fs.group_descs[i],
					     tx->blocks[j].data + offset % size,
					     sizeof(ext2_group_desc_t));
			}
		}
	}
	ext2_tx_abort(tx);
	return error;
}

int ext2_tx_inode(struct ext2_transaction *tx, uint32_t number,
		  ext2_inode_t *inode, int write)
{
	struct ext2_instance *fs = tx->fs;
	uint32_t group, offset, block;
	uint8_t *data;

	if (!number || number > fs->super.inodes_count)
		return VFS_ERR_INVALID;
	group = (number - 1) / fs->fs.inodes_per_group;
	offset = (number - 1) % fs->fs.inodes_per_group * fs->fs.inode_size;
	block = fs->fs.group_descs[group].inode_table + offset / fs->fs.block_size;
	data = ext2_tx_block(tx, block);
	if (!data)
		return tx->error;
	data += offset % fs->fs.block_size;
	if (write) {
		if (write == 2) {
			for (uint32_t i = 0; i < fs->fs.inode_size; i++)
				data[i] = 0;
		}
		copy(data, inode, sizeof(*inode));
	}
	else
		copy(inode, data, sizeof(*inode));
	return 0;
}

/* Metadata blocks, backups and reserved GDT blocks must never be allocated. */
int ext2_group_has_super(struct ext2_instance *fs, uint32_t group)
{
	uint32_t factors[3] = {3, 5, 7}, i, value;

	if (!(fs->super.feature_ro_compat & 1) || group <= 1)
		return 1;
	for (i = 0; i < 3; i++) {
		value = group;
		while (value && value % factors[i] == 0)
			value /= factors[i];
		if (value == 1)
			return 1;
	}
	return 0;
}

static int reserved_block(struct ext2_instance *fs, uint32_t number)
{
	uint32_t group = (number - fs->super.first_data_block) /
			 fs->fs.blocks_per_group;
	ext2_group_desc_t *gd = &fs->fs.group_descs[group];
	uint32_t start = fs->super.first_data_block + group * fs->fs.blocks_per_group;
	/* Mount validation bounds the product to at most 128 MiB. */
	uint32_t tables = (fs->fs.inodes_per_group * fs->fs.inode_size +
			   fs->fs.block_size - 1) / fs->fs.block_size;
	uint32_t gdt = (fs->fs.groups_count * sizeof(*gd) + fs->fs.block_size - 1) /
		       fs->fs.block_size;
	uint32_t reserved = (fs->super.feature_compat & 0x10) ?
		(fs->super.reserved[2] | (fs->super.reserved[3] << 8)) : 0;

	return number == gd->block_bitmap || number == gd->inode_bitmap ||
	       (number >= gd->inode_table && number - gd->inode_table < tables) ||
	       (ext2_group_has_super(fs, group) && number - start < 1 + gdt + reserved);
}

int ext2_alloc_number(struct ext2_transaction *tx, int inode,
		      uint32_t *number, int directory)
{
	struct ext2_instance *fs = tx->fs;
	ext2_superblock_t *sb = tx_super(tx);
	uint32_t group, bit, count, base, limit;

	if (!sb)
		return tx->error;
	for (group = 0; group < fs->fs.groups_count; group++) {
		ext2_group_desc_t *gd = tx_group(tx, group);
		uint8_t *map;

		if (!gd)
			return tx->error;
		if (!(inode ? gd->free_inodes_count : gd->free_blocks_count))
			continue;
		count = inode ? fs->fs.inodes_per_group : fs->fs.blocks_per_group;
		base = group * count + (inode ? 1 : sb->first_data_block);
		limit = inode ? sb->inodes_count + 1 : sb->blocks_count;
		if (base >= limit)
			continue;
		if (count > limit - base)
			count = limit - base;
		map = ext2_tx_block(tx, inode ? gd->inode_bitmap : gd->block_bitmap);
		if (!map)
			return tx->error;
		for (bit = 0; bit < count; bit++) {
			if (inode && base + bit < (sb->revision_level ? sb->first_ino : 11))
				continue;
			if (!inode && reserved_block(fs, base + bit))
				continue;
			if (map[bit >> 3] & (1U << (bit & 7)))
				continue;
			map[bit >> 3] |= 1U << (bit & 7);
			if (inode) {
				if (!sb->free_inodes_count)
					return VFS_ERR_IO;
				gd->free_inodes_count--;
				sb->free_inodes_count--;
				if (directory)
					gd->used_dirs_count++;
			} else {
				if (!sb->free_blocks_count)
					return VFS_ERR_IO;
				gd->free_blocks_count--;
				sb->free_blocks_count--;
			}
			*number = base + bit;
			return 0;
		}
	}
	return VFS_ERR_NO_SPACE;
}

int ext2_free_number(struct ext2_transaction *tx, int inode,
		     uint32_t number, int directory)
{
	struct ext2_instance *fs = tx->fs;
	ext2_superblock_t *sb = tx_super(tx);
	ext2_group_desc_t *gd;
	uint32_t index, count, group, bit;
	uint8_t *map;

	if (!sb)
		return tx->error;
	if ((inode && (number < (sb->revision_level ? sb->first_ino : 11) ||
		       number > sb->inodes_count)) ||
	    (!inode && (number < sb->first_data_block || number >= sb->blocks_count)))
		return VFS_ERR_INVALID;
	if (!inode && reserved_block(fs, number))
		return VFS_ERR_IO;
	index = number - (inode ? 1 : sb->first_data_block);
	count = inode ? fs->fs.inodes_per_group : fs->fs.blocks_per_group;
	group = index / count;
	bit = index % count;
	gd = tx_group(tx, group);
	if (!gd)
		return tx->error;
	map = ext2_tx_block(tx, inode ? gd->inode_bitmap : gd->block_bitmap);
	if (!map)
		return tx->error;
	if (!(map[bit >> 3] & (1U << (bit & 7))))
		return VFS_ERR_IO;
	map[bit >> 3] &= ~(1U << (bit & 7));
	if (inode) {
		gd->free_inodes_count++;
		sb->free_inodes_count++;
		if (directory) {
			if (!gd->used_dirs_count)
				return VFS_ERR_IO;
			gd->used_dirs_count--;
		}
	} else {
		gd->free_blocks_count++;
		sb->free_blocks_count++;
	}
	return 0;
}

static int allocate_block(struct ext2_transaction *tx, ext2_inode_t *inode,
			  uint32_t *number)
{
	uint8_t *data;
	uint32_t i;
	int error = ext2_alloc_number(tx, 0, number, 0);

	if (error)
		return error;
	data = ext2_tx_block(tx, *number);
	if (!data)
		return tx->error;
	for (i = 0; i < tx->fs->fs.block_size; i++)
		data[i] = 0;
	inode->blocks += tx->fs->fs.block_size >> 9;
	return 0;
}

int ext2_map_write(struct ext2_transaction *tx, ext2_inode_t *inode,
		   uint32_t logical, int create, uint32_t *physical)
{
	uint32_t fanout = tx->fs->fs.block_size / 4;
	uint32_t level, span = fanout, *slot, *table;
	int error;

	if (logical < 12) {
		slot = &inode->block[logical];
		level = 0;
	} else {
		logical -= 12;
		for (level = 1; level <= 3; level++) {
			if (logical < span)
				break;
			logical -= span;
			if (level < 3)
				span *= fanout;
		}
		if (level > 3)
			return VFS_ERR_NO_SPACE;
		slot = &inode->block[11 + level];
	}
	for (;;) {
		if (!*slot && create) {
			error = allocate_block(tx, inode, slot);
			if (error)
				return error;
		}
		if (!*slot || !level)
			break;
		if (*slot < tx->fs->super.first_data_block ||
		    *slot >= tx->fs->super.blocks_count || reserved_block(tx->fs, *slot))
			return VFS_ERR_IO;
		table = (void *)ext2_tx_block(tx, *slot);
		if (!table)
			return tx->error;
		span /= fanout;
		slot = &table[logical / span];
		logical %= span;
		level--;
	}
	if (*slot && (*slot >= tx->fs->super.blocks_count ||
		      *slot < tx->fs->super.first_data_block ||
		      reserved_block(tx->fs, *slot)))
		return VFS_ERR_IO;
	*physical = *slot;
	return 0;
}

static int free_tree(struct ext2_transaction *tx, uint32_t block, uint32_t depth,
		     uint32_t *released)
{
	uint32_t *table, i;
	int error = 0;

	if (!block)
		return 0;
	if (block < tx->fs->super.first_data_block ||
	    block >= tx->fs->super.blocks_count || reserved_block(tx->fs, block))
		return VFS_ERR_IO;
	if (depth) {
		table = (void *)kmalloc(tx->fs->fs.block_size);
		if (!table)
			return VFS_ERR_NO_SPACE;
		error = ext2_tx_read(tx, block, table);
		for (i = 0; !error && i < tx->fs->fs.block_size / 4; i++)
			error = free_tree(tx, table[i], depth - 1, released);
		kfree(table);
	}
	if (!error)
		error = ext2_free_number(tx, 0, block, 0);
	if (!error)
		(*released)++;
	return error;
}

int ext2_drop_blocks(struct ext2_transaction *tx, ext2_inode_t *inode)
{
	uint32_t i, released = 0;
	int error;

	if (inode->file_acl || inode->flags || inode->faddr)
		return VFS_ERR_UNSUPPORTED;
	for (i = 0; i < 15; i++) {
		error = free_tree(tx, inode->block[i], i < 12 ? 0 : i - 11, &released);
		if (error)
			return error;
		inode->block[i] = 0;
	}
	inode->blocks = 0;
	inode->size = 0;
	return 0;
}

int ext2_sync_instance(vfs_superblock_t *super)
{
	struct ext2_instance *fs = super->private_data;
	uint8_t *data;
	uint32_t size = fs->fs.block_size;
	int error = 0;

	if (fs->failed)
		return VFS_ERR_IO;
	if (blk_sync_id(fs->vfs.device))
		return VFS_ERR_IO;
	if (fs->vfs.readonly || fs->orphans)
		return 0;
	data = (void *)kmalloc(size);
	if (!data)
		return VFS_ERR_NO_SPACE;
	if (ext2_read_block(fs, 1024 / size, data))
		error = VFS_ERR_IO;
	else {
		((ext2_superblock_t *)(data + 1024 % size))->state |= 1U;
		if (raw_write(fs, 1024 / size, data) || blk_sync_id(fs->vfs.device))
			error = VFS_ERR_IO;
	}
	kfree(data);
	if (!error)
		fs->super.state |= 1U;
	else {
		fs->failed = 1;
		fs->vfs.readonly = 1;
	}
	return error;
}


int ext2_write_contents(vfs_inode_t *inode, uint64_t offset,
			const void *buffer, uint32_t size)
{
	struct ext2_instance *fs = ext2_inode_instance(inode);
	uint32_t copied = 0, block_size = fs->fs.block_size;
	int error = 0;

	if (fs->vfs.readonly || fs->failed)
		return VFS_ERR_READ_ONLY;
	if ((!buffer && size) || offset > 0x7fffffffU || size > 0x7fffffffU - offset)
		return VFS_ERR_INVALID;
	/* One data block per transaction permits bounded memory and partial writes. */
	while (copied < size) {
		struct ext2_transaction *tx = ext2_tx_begin(fs);
		ext2_inode_t disk;
		/* The range check above guarantees offset fits in 31 bits. */
		uint32_t block, within = (uint32_t)offset % block_size;
		uint32_t take = block_size - within, i;
		uint8_t *data;

		if (!tx) {
			error = VFS_ERR_NO_SPACE;
			break;
		}
		if (take > size - copied)
			take = size - copied;
		error = ext2_tx_inode(tx, inode->number, &disk, 0);
		if (!error && (disk.flags || disk.file_acl || disk.faddr))
			error = VFS_ERR_UNSUPPORTED;
		/* Clear the old EOF tail before exposing a gap in an existing block. */
		if (!error && offset > disk.size && disk.size % block_size) {
			error = ext2_map_write(tx, &disk, disk.size / block_size, 0, &block);
			if (!error && block) {
				data = ext2_tx_block(tx, block);
				if (!data)
					error = VFS_ERR_NO_SPACE;
				else {
					for (i = disk.size % block_size; i < block_size; i++)
						data[i] = 0;
				}
			}
		}
		if (!error)
			error = ext2_map_write(tx, &disk, (uint32_t)offset / block_size, 1, &block);
		if (!error) {
			data = ext2_tx_block(tx, block);
			if (!data)
				error = VFS_ERR_NO_SPACE;
			else {
				copy(data + within, (const uint8_t *)buffer + copied, take);
				if (offset + take > disk.size)
					disk.size = offset + take;
				disk.mtime = disk.ctime = ext2_now();
				error = ext2_tx_inode(tx, inode->number, &disk, 1);
			}
		}
		if (error)
			ext2_tx_abort(tx);
		else
			error = ext2_tx_commit(tx);
		if (error)
			break;
		error = ext2_refresh_inode(fs, inode->number);
		if (error)
			break;
		copied += take;
		offset += take;
	}
	return copied ? (int)copied : error;
}

static int prune_tree(struct ext2_transaction *tx, uint32_t *slot,
		      uint32_t depth, uint32_t base, uint32_t span,
		      uint32_t keep, uint32_t *released)
{
	uint32_t *table, fanout = tx->fs->fs.block_size / 4, i;
	int error;

	if (!*slot)
		return 0;
	if (*slot < tx->fs->super.first_data_block ||
	    *slot >= tx->fs->super.blocks_count || reserved_block(tx->fs, *slot))
		return VFS_ERR_IO;
	if (base >= keep) {
		error = free_tree(tx, *slot, depth, released);
		if (!error)
			*slot = 0;
		return error;
	}
	if (!depth || keep - base >= span)
		return 0;
	table = (void *)ext2_tx_block(tx, *slot);
	if (!table)
		return VFS_ERR_NO_SPACE;
	span /= fanout;
	for (i = 0; i < fanout; i++) {
		error = prune_tree(tx, &table[i], depth - 1, base + i * span,
				   span, keep, released);
		if (error)
			return error;
	}
	for (i = 0; i < fanout; i++) {
		if (table[i])
			return 0;
	}
	error = ext2_free_number(tx, 0, *slot, 0);
	if (!error) {
		(*released)++;
		*slot = 0;
	}
	return error;
}

int ext2_resize_inode(vfs_inode_t *inode, uint64_t size)
{
	struct ext2_instance *fs = ext2_inode_instance(inode);
	struct ext2_transaction *tx;
	ext2_inode_t disk = {0};
	uint32_t block_size = fs->fs.block_size, fanout = block_size / 4;
	uint32_t keep, i, released = 0, base = 12, span = fanout, block;
	uint32_t tail;
	uint8_t *data;
	int error;

	if (fs->vfs.readonly || fs->failed)
		return VFS_ERR_READ_ONLY;
	if (inode->type != VFS_INODE_REGULAR || size > 0x7fffffffU)
		return VFS_ERR_INVALID;
	tx = ext2_tx_begin(fs);
	if (!tx)
		return VFS_ERR_NO_SPACE;
	error = ext2_tx_inode(tx, inode->number, &disk, 0);
	if (!error && (disk.flags || disk.file_acl || disk.faddr))
		error = VFS_ERR_UNSUPPORTED;
	/* size <= INT32_MAX, so even rounding up cannot overflow uint32_t. */
	keep = ((uint32_t)size + block_size - 1) / block_size;
	if (!error && size < disk.size) {
		for (i = 0; !error && i < 12; i++)
			error = prune_tree(tx, &disk.block[i], 0, i, 1, keep, &released);
		for (i = 12; !error && i < 15; i++) {
			error = prune_tree(tx, &disk.block[i], i - 11, base, span,
					   keep, &released);
			base += span;
			if (i < 14)
				span *= fanout;
		}
	}
	/* Clear the new EOF tail on shrink, or the old EOF tail on growth. */
	tail = size < disk.size ? (uint32_t)size : disk.size;
	if (!error && tail % block_size) {
		error = ext2_map_write(tx, &disk, tail / block_size, 0, &block);
		if (!error && block) {
			data = ext2_tx_block(tx, block);
			if (!data)
				error = VFS_ERR_NO_SPACE;
			else {
				for (i = tail % block_size; i < block_size; i++)
					data[i] = 0;
			}
		}
	}
	if (!error && disk.blocks < released * (block_size >> 9))
		error = VFS_ERR_IO;
	if (!error) {
		disk.blocks -= released * (block_size >> 9);
		disk.size = size;
		disk.mtime = disk.ctime = ext2_now();
		error = ext2_tx_inode(tx, inode->number, &disk, 1);
	}
	if (error) {
		ext2_tx_abort(tx);
		return error;
	}
	error = ext2_tx_commit(tx);
	return error ? error : ext2_refresh_inode(fs, inode->number);
}

int ext2_truncate_inode(vfs_inode_t *inode)
{
	return ext2_resize_inode(inode, 0);
}

int ext2_reap_inode(struct ext2_instance *fs, uint32_t number)
{
	struct ext2_transaction *tx;
	ext2_inode_t disk;
	int error;

	if (fs->vfs.readonly || fs->failed)
		return VFS_ERR_READ_ONLY;
	tx = ext2_tx_begin(fs);
	if (!tx)
		return VFS_ERR_NO_SPACE;
	error = ext2_tx_inode(tx, number, &disk, 0);
	if (!error && disk.links_count)
		error = VFS_ERR_BUSY;
	if (!error)
		error = ext2_drop_blocks(tx, &disk);
	if (!error)
		disk.dtime = ext2_now();
	if (!error)
		error = ext2_free_number(tx, 1, number,
					 (disk.mode & EXT2_TYPE_MASK) == EXT2_S_IFDIR);
	if (!error)
		error = ext2_tx_inode(tx, number, &disk, 1);
	if (error) {
		ext2_tx_abort(tx);
		return error;
	}
	return ext2_tx_commit(tx);
}

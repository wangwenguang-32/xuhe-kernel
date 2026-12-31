#ifndef XUHE_EXT2_INTERNAL_H
#define XUHE_EXT2_INTERNAL_H

#include <ext2.h>
#include <vfs.h>

#define EXT2_TYPE_MASK 0xf000U

struct ext2_inode_info;
struct ext2_instance {
	struct ext2_inode_info *inodes;
	vfs_superblock_t vfs;
	uint32_t failed;
	uint32_t orphans;
	ext2_fs_t fs;
	ext2_superblock_t super;
};

/* Private interfaces shared by the Ext2 implementation files. */
int ext2_read_block(struct ext2_instance *fs, uint32_t number, void *buffer);
int ext2_read_disk_inode(struct ext2_instance *fs, uint32_t number,
			 ext2_inode_t *inode);
int ext2_read_contents(struct ext2_instance *fs, uint64_t file_size,
		       const uint32_t *blocks, uint64_t offset,
		       void *buffer, uint32_t size);
int ext2_read_inode_contents(vfs_inode_t *inode, uint64_t offset,
			     void *buffer, uint32_t size);
int ext2_scan_directory(struct ext2_instance *fs, uint32_t number,
			const char *name, ext2_dir_entry_t *entries,
			uint32_t capacity);
int ext2_get_inode(struct ext2_instance *fs, uint32_t number,
		   vfs_inode_t **result);
void ext2_release_inodes(struct ext2_instance *fs);
uint32_t ext2_now(void);
int ext2_group_has_super(struct ext2_instance *fs, uint32_t group);
struct ext2_transaction;
struct ext2_transaction *ext2_tx_begin(struct ext2_instance *fs);
void ext2_tx_abort(struct ext2_transaction *tx);
int ext2_tx_commit(struct ext2_transaction *tx);
uint8_t *ext2_tx_block(struct ext2_transaction *tx, uint32_t block);
int ext2_tx_read(struct ext2_transaction *tx, uint32_t block, void *buffer);
int ext2_tx_inode(struct ext2_transaction *tx, uint32_t number,
		  ext2_inode_t *inode, int write);
int ext2_alloc_number(struct ext2_transaction *tx, int inode,
		      uint32_t *number, int directory);
int ext2_free_number(struct ext2_transaction *tx, int inode,
		     uint32_t number, int directory);
int ext2_map_write(struct ext2_transaction *tx, ext2_inode_t *inode,
		   uint32_t logical, int create, uint32_t *physical);
int ext2_drop_blocks(struct ext2_transaction *tx, ext2_inode_t *inode);
int ext2_write_contents(vfs_inode_t *inode, uint64_t offset,
			const void *buffer, uint32_t size);
int ext2_resize_inode(vfs_inode_t *inode, uint64_t size);
int ext2_truncate_inode(vfs_inode_t *inode);
int ext2_reap_inode(struct ext2_instance *fs, uint32_t number);
int ext2_create_node(vfs_inode_t *parent, const char *name,
		     vfs_inode_t **result, int directory);
int ext2_remove_node(vfs_inode_t *parent, const char *name, int directory);
struct ext2_instance *ext2_inode_instance(vfs_inode_t *inode);
int ext2_refresh_inode(struct ext2_instance *fs, uint32_t number);
int ext2_sync_instance(vfs_superblock_t *super);
struct ext2_instance *ext2_find_instance(device_id_t device);
extern const struct vfs_super_operations ext2_super_operations;
extern const struct vfs_file_operations ext2_file_operations;

#endif

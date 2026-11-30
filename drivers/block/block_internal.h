#ifndef MYOS_BLOCK_INTERNAL_H
#define MYOS_BLOCK_INTERNAL_H
#include <block_device.h>
int blk_cache_init(void);
blk_cache_node_t *blk_cache_hash_find(block_device_t *device, uint64_t lba);
blk_cache_node_t *blk_cache_find(block_device_t *device, uint64_t lba);
blk_cache_node_t *blk_cache_get_free(void);
blk_cache_node_t *blk_cache_insert(blk_cache_node_t *node,
				   block_device_t *device, uint64_t lba);
int blk_writeback_sector(block_device_t *device, uint64_t lba,
			 const uint8_t *data);
int blk_cache_writeback(void);
int blk_cache_writeback_device(block_device_t *device);
#endif

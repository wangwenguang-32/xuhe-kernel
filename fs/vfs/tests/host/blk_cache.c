/* Registry and DevFS metadata tests must never reach the disk cache. */
#include <stdlib.h>
#include "block_internal.h"

int blk_cache_forget_device(block_device_t *disk)
{
	(void)disk;
	return 0;
}

int blk_cache_init(void)
{
	return 0;
}

blk_cache_node_t *blk_cache_find(block_device_t *device, uint64_t lba)
{
	(void)device;
	(void)lba;
	abort();
}

blk_cache_node_t *blk_cache_get_free(void)
{
	abort();
}

blk_cache_node_t *blk_cache_insert(blk_cache_node_t *node,
				   block_device_t *device, uint64_t lba)
{
	(void)node;
	(void)device;
	(void)lba;
	abort();
}

void blk_cache_put(blk_cache_node_t *node)
{
	(void)node;
	abort();
}

int blk_cache_writeback(void)
{
	abort();
}

int blk_cache_writeback_device(block_device_t *device)
{
	(void)device;
	abort();
}

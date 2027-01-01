#ifndef XUHE_BLOCK_INTERNAL_H
#define XUHE_BLOCK_INTERNAL_H
#include <block_device.h>

struct device_number_plan;

int blk_device_registered(const block_device_t *dev);
uint32_t blk_device_region_available(const struct device_driver *driver);

/* Disable local interrupts for _locked calls and across prepare/commit. */
int blk_device_registered_locked(const block_device_t *dev);
int blk_registry_prepare_locked(const struct device_driver *driver,
				struct device_number_plan *plan);
void blk_registry_commit_locked(block_device_t *dev, const char *name,
				const struct device_number_plan *plan);
void blk_registry_remove_locked(block_device_t *dev);
int blk_has_partitions_locked(const block_device_t *disk);

/* blk_io.c */
int blk_zero_device(block_device_t *device, uint64_t lba, uint32_t count);
blk_cache_node_t *blk_cache_get_device(block_device_t *device, uint64_t lba);
int blk_writeback_sector(block_device_t *disk, uint64_t lba,
			 const uint8_t *data);

/* blk_cache.c uses whole disks and absolute LBAs only. */
int blk_cache_init(void);
int blk_cache_forget_device(block_device_t *disk);
blk_cache_node_t *blk_cache_find(block_device_t *device, uint64_t lba);
blk_cache_node_t *blk_cache_get_free(void);
blk_cache_node_t *blk_cache_insert(blk_cache_node_t *node,
				   block_device_t *device, uint64_t lba);
int blk_cache_writeback(void);
int blk_cache_writeback_device(block_device_t *device);
#endif

#include <common.h>
#include "block_internal.h"

/* Check the original device's bounds before translating to a whole-disk LBA.
 * Registration guarantees that the partition fits entirely on its parent. */
static block_device_t *resolve_range(block_device_t *device, uint64_t *lba,
				     uint32_t count)
{
	if (!blk_device_registered(device) || !count ||
	    count > UINT32_MAX / BLK_SECTOR_SIZE || *lba >= device->sectors ||
	    count > device->sectors - *lba)
		return 0;
	if (device->parent) {
		*lba += device->start_lba;
		return device->parent;
	}
	return device;
}

enum sector_access {
	READ_SECTOR,
	REPLACE_SECTOR,
};

/* A full-sector overwrite never needs to read the old disk contents. */
static blk_cache_node_t *acquire_sector(block_device_t *disk, uint64_t lba,
					enum sector_access access)
{
	blk_cache_node_t *node = blk_cache_find(disk, lba);

	if (!node) {
		node = blk_cache_get_free();
		if (!node)
			return 0;
		if (access == READ_SECTOR &&
		    disk->operations->read(disk, lba, 1, node->data))
			return 0;
		blk_cache_insert(node, disk, lba);
	}
	if (node->ref_count == UINT32_MAX)
		return 0;
	node->ref_count++;
	return node;
}

blk_cache_node_t *blk_cache_get_device(block_device_t *device, uint64_t lba)
{
	block_device_t *disk = resolve_range(device, &lba, 1);

	return disk ? acquire_sector(disk, lba, READ_SECTOR) : 0;
}

int blk_read_device(block_device_t *device, uint64_t lba, void *buffer,
		    uint32_t count)
{
	block_device_t *disk = resolve_range(device, &lba, count);
	uint8_t *dst = buffer;

	if (!disk || !dst)
		return -1;
	for (uint32_t i = 0; i < count; i++) {
		blk_cache_node_t *node =
			acquire_sector(disk, lba + i, READ_SECTOR);

		if (!node)
			return -1;
		memcpy(dst + i * BLK_SECTOR_SIZE, node->data, BLK_SECTOR_SIZE);
		blk_cache_put(node);
	}
	return 0;
}

/* Only the explicit zeroing path passes a null source. */
static int store_sectors(block_device_t *device, uint64_t lba,
			 const uint8_t *src, uint32_t count)
{
	block_device_t *disk = resolve_range(device, &lba, count);

	if (!disk)
		return -1;
	for (uint32_t i = 0; i < count; i++) {
		blk_cache_node_t *node =
			acquire_sector(disk, lba + i, REPLACE_SECTOR);

		if (!node)
			return -1;
		if (src)
			memcpy(node->data, src + i * BLK_SECTOR_SIZE,
			       BLK_SECTOR_SIZE);
		else
			memzero(node->data, BLK_SECTOR_SIZE);
		node->dirty = 1;
		blk_cache_put(node);
	}
	return 0;
}

int blk_write_device(block_device_t *device, uint64_t lba, const void *buffer,
		     uint32_t count)
{
	if (!buffer)
		return -1;
	return store_sectors(device, lba, buffer, count);
}

int blk_zero_device(block_device_t *device, uint64_t lba, uint32_t count)
{
	return store_sectors(device, lba, 0, count);
}

/* Cache eviction writes directly to the backend to avoid re-entering the cache. */
int blk_writeback_sector(block_device_t *disk, uint64_t lba,
			 const uint8_t *data)
{
	if (!data || !blk_device_registered(disk) || disk->parent ||
	    lba >= disk->sectors)
		return -1;
	return disk->operations->write(disk, lba, 1, data);
}

static int flush_disk(block_device_t *disk)
{
	return disk->operations->flush ? disk->operations->flush(disk) : 0;
}

int blk_sync_device(block_device_t *device)
{
	block_device_t *disk;

	if (!blk_device_registered(device))
		return -1;
	disk = device->parent ? device->parent : device;
	if (blk_cache_writeback_device(disk))
		return -1;
	return flush_disk(disk);
}

int blk_sync(void)
{
	uint32_t count = blk_device_count();

	if (blk_cache_writeback())
		return -1;
	for (uint32_t i = 0; i < count; i++) {
		block_device_t *disk = blk_device_get(i);

		if (disk && !disk->parent && flush_disk(disk))
			return -1;
	}
	return 0;
}

int blk_read_id(device_id_t id, uint64_t lba, void *buffer, uint32_t count)
{
	return blk_read_device(blk_device_lookup(id), lba, buffer, count);
}

int blk_write_id(device_id_t id, uint64_t lba, const void *buffer,
		 uint32_t count)
{
	return blk_write_device(blk_device_lookup(id), lba, buffer, count);
}

int blk_sync_id(device_id_t id)
{
	return blk_sync_device(blk_device_lookup(id));
}

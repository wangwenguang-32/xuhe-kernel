/* Legacy single-disk entry points always select the first registered disk. */
#include "block_internal.h"

static block_device_t *default_disk(void)
{
	return blk_device_get(0);
}

int blk_read(uint32_t lba, uint8_t *buffer, uint32_t count)
{
	return blk_read_device(default_disk(), lba, buffer, count);
}

int blk_write(uint32_t lba, const uint8_t *buffer, uint32_t count)
{
	return blk_write_device(default_disk(), lba, buffer, count);
}

int blk_zero_sectors(uint32_t lba, uint32_t count)
{
	return blk_zero_device(default_disk(), lba, count);
}

blk_cache_node_t *blk_cache_get(uint32_t lba)
{
	return blk_cache_get_device(default_disk(), lba);
}

blk_info_t *blk_get_info(void)
{
	static blk_info_t info;
	block_device_t *disk = default_disk();
	uint64_t sectors = disk ? disk->sectors : 0;

	info.present = disk != 0;
	info.sectors = sectors > UINT32_MAX ? UINT32_MAX : (uint32_t)sectors;
	return &info;
}

int blk_is_ready(void)
{
	return blk_is_initialized();
}

uint8_t blk_get_mode(void)
{
	return 0;
}

const char *blk_get_mode_name(void)
{
	block_device_t *disk = default_disk();

	return disk ? disk->name : "none";
}

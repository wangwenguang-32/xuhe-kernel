#include <device.h>
#include <block_device.h>
#include <common.h>
#include "examples.h"

#define RAM_SECTORS 16U

/* 块层已检查范围并换算为整盘 LBA。此处只处理内存盘中的字节。 */
static int ram_read(block_device_t *disk, uint64_t lba, uint32_t count,
		    void *buffer)
{
	const uint8_t *data = disk->private_data;

	memcpy(buffer, data + lba * BLK_SECTOR_SIZE, count * BLK_SECTOR_SIZE);
	return 0;
}

static int ram_write(block_device_t *disk, uint64_t lba, uint32_t count,
		     const void *buffer)
{
	uint8_t *data = disk->private_data;

	memcpy(data + lba * BLK_SECTOR_SIZE, buffer, count * BLK_SECTOR_SIZE);
	return 0;
}

static const struct device_driver ram_driver = {
	.name = "ramdisk",
	.description = "Memory-backed disks",
};

static const block_operations_t ram_ops = {
	.read = ram_read,
	.write = ram_write,
};

static uint8_t storage[RAM_SECTORS * BLK_SECTOR_SIZE];
static struct device ram0_owner = {.name = "ram0", .driver = &ram_driver};
static block_device_t ram0 = {
	.owner = &ram0_owner,
	.private_data = storage,
	.sectors = RAM_SECTORS,
	.sector_size = BLK_SECTOR_SIZE,
	.operations = &ram_ops,
};

int ramdisk_register_driver(void)
{
	int error;

	if (driver_registered(&ram_driver))
		return 0;
	if (!blk_device_region_reserve(&ram_driver, 0, 0, 2))
		return DEVICE_ERR_NO_SPACE;

	error = driver_register(&ram_driver);
	if (error)
		blk_device_region_release(&ram_driver);
	return error;
}

int ramdisk_register(void)
{
	return blk_publish(&ram0);
}

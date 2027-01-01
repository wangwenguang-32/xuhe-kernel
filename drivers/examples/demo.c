/* 宿主机集成测试。两个驱动共用内核的设备注册表、块缓存、DevFS 和 VFS。 */
#include <device.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vfs.h>
#include "examples.h"

static void check(int ok, const char *expression, int line)
{
	if (!ok) {
		fprintf(stderr, "demo.c:%d  %s\n", line, expression);
		exit(1);
	}
}

#define CHECK(expr) check(!!(expr), #expr, __LINE__)

/* 演示分区层的职责。真实磁盘的范围由 partition_scan_mbr() 读出。 */
static void register_partition(void)
{
	static struct device part_owner = {.name = "ram0p1"};
	static block_device_t part = {
		.owner = &part_owner,
		.start_lba = 4,
		.sectors = 8,
		.sector_size = BLK_SECTOR_SIZE,
	};
	block_device_t *disk = blk_device_find("ram0");

	CHECK(disk);
	part.parent = disk;
	part.operations = disk->operations;
	CHECK(blk_publish(&part) == 0);
	CHECK(part.owner->driver == disk->owner->driver);
}

static void show_devices(void)
{
	for (uint32_t i = 0; i < char_device_count(); i++) {
		char_device_t *ch = char_device_get(i);

		printf("/dev/%-8s  char  %u:%u  %s\n", ch->name,
		       device_id_major(ch->device_id),
		       device_id_minor(ch->device_id), ch->owner->driver->name);
	}
	for (uint32_t i = 0; i < blk_device_count(); i++) {
		block_device_t *disk = blk_device_get(i);

		printf("/dev/%-8s  block %u:%u  %s\n", disk->name,
		       device_id_major(disk->device_id),
		       device_id_minor(disk->device_id),
		       disk->owner->driver->name);
	}
}

static void check_bytes(void)
{
	vfs_file_t *file;
	vfs_stat_t info;
	uint8_t data[2] = {0, 0xff};
	char_device_t *other = char_device_find("byte1");

	CHECK(other);
	CHECK(vfs_open("/dev/byte0", VFS_READ | VFS_WRITE, &file) == 0);
	CHECK(vfs_fstat(file, &info) == 0);
	CHECK(info.rdev != other->device_id);
	CHECK(file->inode->char_device->owner->driver == other->owner->driver);
	CHECK(device_id_major(info.rdev) == device_id_major(other->device_id));
	CHECK(vfs_write(file, "AB", 2) == 1);
	CHECK(vfs_write(file, NULL, 0) == 0);
	CHECK(vfs_read(file, data, sizeof(data)) == 1);
	CHECK(data[0] == 'A' && data[1] == 0xff);

	/* 同一个驱动的另一个实例有独立的值。 */
	CHECK(char_read_device(other, data, 1) == 1 && data[0] == 0);
	CHECK(char_write_id(other->device_id, "Z", 1) == 1);
	CHECK(char_read_id(info.rdev, data, 1) == 1 && data[0] == 'A');
	CHECK(vfs_close(file) == 0);
	puts("byte0 and byte1: shared driver, independent state, short I/O OK");
}

static void check_disk(void)
{
	uint8_t data[BLK_SECTOR_SIZE], copy[BLK_SECTOR_SIZE];
	uint8_t value;
	block_device_t *disk = blk_device_find("ram0");
	vfs_file_t *file, *stream;
	device_id_t id;

	CHECK(disk);
	memset(data, 0x5a, sizeof(data));
	CHECK(vfs_open("/dev/ram0p1", VFS_READ | VFS_WRITE, &file) == 0);
	CHECK(vfs_open("/dev/byte1", VFS_READ | VFS_WRITE, &stream) == 0);
	id = file->inode->i_rdev;
	CHECK(id == stream->inode->i_rdev && file->inode != stream->inode);
	CHECK(id == device_id_make(1, 1));
	CHECK(vfs_write(stream, "B", 1) == 1);
	CHECK(vfs_seek(file, 2 * BLK_SECTOR_SIZE) == 0);
	CHECK(vfs_write(file, data, 1) == VFS_ERR_INVALID);
	CHECK(vfs_write(file, data, sizeof(data)) == BLK_SECTOR_SIZE);
	CHECK(char_read_id(id, &value, 1) == 1 && value == 'B');
	CHECK(blk_read_id(id, 2, copy, 1) == 0);
	CHECK(memcmp(data, copy, sizeof(data)) == 0);
	CHECK(blk_read_id(disk->device_id, 6, copy, 1) == 0);
	CHECK(memcmp(data, copy, sizeof(data)) == 0);

	/* 清缓存后从后端重读，避免只验证到同一个缓存节点。 */
	CHECK(vfs_sync() == 0);
	CHECK(blk_cache_clear() == 0);
	CHECK(char_write_id(id, "C", 1) == 1);
	CHECK(vfs_read(stream, &value, 1) == 1 && value == 'C');
	CHECK(vfs_close(stream) == 0);
	memset(copy, 0, sizeof(copy));
	CHECK(vfs_seek(file, 2 * BLK_SECTOR_SIZE) == 0);
	CHECK(vfs_read(file, copy, sizeof(copy)) == BLK_SECTOR_SIZE);
	CHECK(memcmp(data, copy, sizeof(data)) == 0);
	CHECK(vfs_close(file) == 0);
	puts("byte1 and ram0p1 share 1:1 with independent reads and writes");
	puts("ram0p1: relative LBA 2 -> disk LBA 6, writeback and reread OK");
}

int main(void)
{
	CHECK(!char_registry_init() && !blk_registry_init());
	CHECK(byte_register_driver() == 0);
	CHECK(ramdisk_register_driver() == 0);
	CHECK(driver_count() == 2 && !device_count());
	CHECK(byte_register_devices() == 0);
	CHECK(ramdisk_register() == 0);
	register_partition();
	CHECK(vfs_mount("/", &ramfs_superblock) == 0);
	CHECK(vfs_init() == 0);
	show_devices();
	check_bytes();
	check_disk();
	return 0;
}

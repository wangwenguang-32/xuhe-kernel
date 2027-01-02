#include <device.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <block_device.h>

#define HIGH_LBA (1ULL << 32)

int host_pages_in_use(void);

struct medium {
	uint8_t data[9][BLK_SECTOR_SIZE];
	uint32_t reads, writes, flushes;
	int fail_write;
};

/* Each disk models its first eight sectors and one sparse high sector. */
static uint8_t *sector(block_device_t *disk, uint64_t lba, uint32_t count)
{
	struct medium *medium = disk->private_data;

	assert(!disk->parent && count == 1);
	assert(lba < 8 || lba == HIGH_LBA);
	return medium->data[lba == HIGH_LBA ? 8 : lba];
}

static int read_sector(block_device_t *disk, uint64_t lba, uint32_t count,
		       void *buffer)
{
	struct medium *medium = disk->private_data;

	medium->reads++;
	memcpy(buffer, sector(disk, lba, count), BLK_SECTOR_SIZE);
	return 0;
}

static int write_sector(block_device_t *disk, uint64_t lba, uint32_t count,
			const void *buffer)
{
	struct medium *medium = disk->private_data;

	if (medium->fail_write)
		return -1;
	medium->writes++;
	memcpy(sector(disk, lba, count), buffer, BLK_SECTOR_SIZE);
	return 0;
}

static int flush(block_device_t *disk)
{
	struct medium *medium = disk->private_data;

	assert(!disk->parent);
	medium->flushes++;
	return 0;
}

static const struct device_driver driver = {
	.name = "ramdisk",
};
static const block_operations_t operations = {read_sector, write_sector, flush};
static struct medium a, b;
static struct device first_owner = {.name = "a", .driver = &driver};
static block_device_t first = {
	.owner = &first_owner,
	.private_data = &a,
	.sectors = HIGH_LBA + 1,
	.sector_size = BLK_SECTOR_SIZE,
	.operations = &operations,
};
static struct device second_owner = {.name = "b", .driver = &driver};
static block_device_t second = {
	.owner = &second_owner,
	.private_data = &b,
	.sectors = 8,
	.sector_size = BLK_SECTOR_SIZE,
	.operations = &operations,
};
static struct device part_owner = {.name = "a1"};
static block_device_t part = {
	.owner = &part_owner,
	.parent = &first,
	.start_lba = 3,
	.sectors = 3,
	.sector_size = BLK_SECTOR_SIZE,
	.operations = &operations,
};

static void check_io(void)
{
	uint8_t data[2 * BLK_SECTOR_SIZE];
	uint8_t readback[sizeof(data)];
	block_device_t copy = first;

	assert(blk_read_device(&copy, 0, data, 1) < 0);
	assert(blk_read_id(DEVICE_ID_INVALID, 0, data, 1) < 0);
	assert(blk_read_device(&part, 2, data, 2) < 0);
	assert(blk_write_device(&part, UINT64_MAX, data, 1) < 0);
	assert(blk_write_device(&part, 0, NULL, 1) < 0);
	assert(blk_read_device(&first, 0, data, UINT32_MAX) < 0);
	assert(blk_read_device(&part, 0, data, 0) < 0);
	assert(!a.reads && !a.writes);

	memset(data, 0x5a, sizeof(data));
	data[BLK_SECTOR_SIZE] = 0xa5;
	assert(blk_write_id(part.device_id, 1, data, 2) == 0);
	assert(blk_read_device(&first, 4, readback, 2) == 0);
	assert(!memcmp(readback, data, sizeof(data)));
	assert(!a.reads && !a.writes);
	assert(blk_write_device(&second, 4, data, 1) == 0);
	a.fail_write = 1;
	assert(blk_sync_device(&part) < 0 && !a.flushes);
	a.fail_write = 0;
	assert(blk_sync_id(part.device_id) == 0);
	assert(a.writes == 2 && a.flushes == 1 && !b.writes && !b.flushes);
	assert(!memcmp(a.data[4], data, BLK_SECTOR_SIZE));
	assert(!memcmp(a.data[5], data + BLK_SECTOR_SIZE, BLK_SECTOR_SIZE));
	assert(blk_sync() == 0);
	assert(b.writes == 1 && b.flushes == 1 && a.flushes == 2);
	assert(blk_cache_clear() == 0);
	assert(blk_read_id(part.device_id, 1, readback, 2) == 0);
	assert(a.reads == 2 && !memcmp(readback, data, sizeof(data)));

	a.data[8][0] = 0x7e;
	assert(blk_read_device(&first, HIGH_LBA, readback, 1) == 0);
	assert(readback[0] == 0x7e);
	assert(blk_read_device(&first, HIGH_LBA + 1, readback, 1) < 0);
}

static void check_default_disk(void)
{
	uint8_t data[BLK_SECTOR_SIZE];
	blk_cache_node_t *node;

	assert(blk_is_ready() && blk_get_info()->present);
	assert(blk_get_info()->sectors == UINT32_MAX);
	assert(!strcmp(blk_get_mode_name(), "a"));
	memset(data, 0xf0, sizeof(data));
	assert(blk_write(0, data, 1) == 0);
	node = blk_cache_get(0);
	assert(node && node->device == &first && node->ref_count == 1);
	assert(!memcmp(data, node->data, sizeof(data)));
	assert(blk_cache_clear() < 0);
	blk_cache_put(node);
	assert(blk_zero_sectors(0, 2) == 0);
	assert(blk_read(0, data, 1) == 0);
	for (uint32_t i = 0; i < sizeof(data); i++)
		assert(!data[i]);
	assert(blk_cache_clear() == 0);
}

static void check_detach(void)
{
	device_id_t disk_id = first.device_id;
	device_id_t part_id = part.device_id;
	uint8_t data[BLK_SECTOR_SIZE];
	blk_cache_node_t *node;
	uint32_t reads;

	assert(blk_unregister(&first) == DEVICE_ERR_BUSY);
	assert(!blk_unregister(&part) && !blk_device_lookup(part_id));
	assert(blk_read_device(&part, 0, data, 1) < 0);
	assert(!blk_read_device(&second, 0, data, 1));
	reads = b.reads;
	node = blk_cache_get(0);
	assert(node && blk_unregister(&first) == DEVICE_ERR_BUSY);
	blk_cache_put(node);

	memset(data, 0x73, sizeof(data));
	assert(!blk_write_device(&first, 0, data, 1));
	assert(blk_unregister(&first) == DEVICE_ERR_BUSY);
	assert(blk_device_lookup(disk_id) == &first);
	assert(!blk_sync_device(&first) && a.data[0][0] == 0x73);
	assert(!blk_unregister(&first) && !blk_device_lookup(disk_id));
	assert(!blk_read_device(&second, 0, data, 1) && b.reads == reads);
	assert(blk_device_get(0) == &second);

	/* A reused object and ID must not retain the previous disk's cache. */
	a.data[0][0] = 0x47;
	assert(!blk_register(&first) && first.device_id == disk_id);
	assert(!blk_read_id(disk_id, 0, data, 1) && data[0] == 0x47);
	assert(!blk_register(&part) && part.device_id == part_id);
	puts("Detach: children, dirty and borrowed sectors, selective cache invalidation passed");
}

int main(void)
{
	assert(!blk_registry_init());
	assert(!blk_is_ready() && !blk_get_info()->present);
	assert(!blk_cache_get(0) && blk_sync() < 0);
	/* A rejected disk must not allocate the global cache. */
	assert(blk_publish(&first) < 0);
	assert(!host_pages_in_use() && !first.device_id && !device_count());
	assert(!driver_register(&driver));
	assert(blk_publish(&first) < 0 && !host_pages_in_use());
	assert(blk_device_region_reserve(&driver, 0, 0, 3));
	assert(blk_publish(&first) == 0 && blk_publish(&part) == 0);
	assert(host_pages_in_use());
	second_owner.dev_class = &block_class;
	assert(device_register(&second_owner) == 0);
	assert(!blk_device_find("b") && blk_register(&second) == 0);
	check_io();
	check_default_disk();
	check_detach();
	puts("Block I/O: ranges, partitions, shared cache, writeback retry, sync and legacy API passed");
	return 0;
}

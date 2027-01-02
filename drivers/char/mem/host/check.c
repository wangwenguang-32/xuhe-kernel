/* Run each case in a process with an empty VFS and device registry. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vfs.h>
#include <memdev.h>
#include "../../../core/tests/collect.h"

block_device_t *blk_device_find(const char *name)
{
	(void)name;
	return NULL;
}

block_device_t *blk_device_get(uint32_t index)
{
	(void)index;
	return NULL;
}

block_device_t *blk_device_lookup(device_id_t id)
{
	(void)id;
	return NULL;
}

int blk_device_get_ref(block_device_t *dev)
{
	(void)dev;
	abort();
}

void blk_device_put_ref(block_device_t *dev)
{
	(void)dev;
	abort();
}

int blk_read_device(block_device_t *dev, uint64_t lba, void *buf, uint32_t n)
{
	(void)dev;
	(void)lba;
	(void)buf;
	(void)n;
	abort();
}

int blk_write_device(block_device_t *dev, uint64_t lba, const void *buf,
		     uint32_t n)
{
	(void)dev;
	(void)lba;
	(void)buf;
	(void)n;
	abort();
}

static uint32_t disks;
static int sync_result, sync_calls;

uint32_t blk_device_count(void)
{
	return disks;
}

int blk_sync(void)
{
	sync_calls++;
	return sync_result;
}

static void check(int actual, int expected, const char *expression, int line)
{
	if (actual == expected)
		return;
	fprintf(stderr, "check.c:%d  %s  expected %d, got %d\n", line,
		expression, expected, actual);
	exit(1);
}

#define EXPECT(expr, value) check((expr), (value), #expr, __LINE__)

static vfs_file_t *open_device(const char *path)
{
	vfs_file_t *file = NULL;

	EXPECT(vfs_open(path, VFS_READ | VFS_WRITE, &file), 0);
	EXPECT(file && file->inode && file->inode->char_device, 1);
	EXPECT(file->inode->type, VFS_INODE_CHARACTER);
	return file;
}

static void check_wiring(void)
{
	EXPECT(memdev_register(), 0);
	EXPECT(char_device_count(), 3);
	vfs_file_t *a = open_device("/dev/null");
	vfs_file_t *b = open_device("/dev/null");
	vfs_file_t *z = open_device("/dev/zero");
	vfs_file_t *f = open_device("/dev/full");

	EXPECT(a != b && a->inode == b->inode, 1);
	EXPECT(a->inode->references, 2);
	EXPECT(a->inode->char_device == char_device_find("null"), 1);
	EXPECT(z->inode->char_device == char_device_find("zero"), 1);
	EXPECT(f->inode->char_device == char_device_find("full"), 1);
	struct device *mem = device_find("null");
	EXPECT(mem && mem->dev_class == &char_class, 1);
	EXPECT(driver_find("mem") == mem->driver, 1);
	EXPECT(mem->driver->description &&
	       !strcmp(mem->driver->description, "Memory pseudo devices"), 1);
	struct device_snapshot seen = {0}, bound = {0};

	EXPECT(device_count_by_driver(mem->driver), 3);
	EXPECT(device_for_each(&seen, collect_device), 0);
	EXPECT(driver_for_each_device(mem->driver, &bound, collect_device), 0);
	EXPECT(seen.count, 3);
	EXPECT(bound.count, 3);
	for (uint32_t i = 0; i < 3; i++) {
		struct device *dev = seen.items[i];
		char_device_t *character = char_device_get(i);

		EXPECT(dev && dev->driver == mem->driver, 1);
		EXPECT(bound.items[i] == dev, 1);
		EXPECT(character && character->owner == dev, 1);
		EXPECT(device_id_major(character->device_id), 1);
		EXPECT(device_id_minor(character->device_id), i);
		EXPECT(char_device_lookup(character->device_id) == character, 1);
	}
	EXPECT(vfs_seek(a, 0), VFS_ERR_UNSUPPORTED);
	EXPECT(vfs_read(z, NULL, 0), 0);
	EXPECT(vfs_write(f, NULL, 0), 0);
	EXPECT(vfs_close(b), 0);
	EXPECT(a->inode->references, 1);
	EXPECT(vfs_close(a), 0);
	EXPECT(vfs_close(z), 0);
	EXPECT(vfs_close(f), 0);
}

/* Read or write an interior slice. Both sides must remain untouched. */
static void check_transfer(int step, const char *path, uint32_t count)
{
	vfs_file_t *file = open_device(path);
	uint8_t bytes[517];
	uint8_t *buffer = bytes + 2;

	for (uint32_t i = 0; i < sizeof(bytes); i++)
		bytes[i] = 0xa5;

	switch (step) {
	case 1:
		EXPECT(vfs_read(file, buffer, count), 0);
		break;
	case 2:
		EXPECT(vfs_write(file, buffer, count), (int)count);
		break;
	case 3: {
		char_device_t *dev = file->inode->char_device;

		/* VFS short-circuits zero-length reads before the callback. */
		EXPECT(dev->operations->read(dev, NULL, 0), 0);
		EXPECT(dev->operations->read(dev, NULL, count),
		       CHAR_ERR_INVALID);
		EXPECT(vfs_read(file, buffer, count), (int)count);
		break;
	}
	case 4: {
		char_device_t *dev = file->inode->char_device;

		EXPECT(dev->operations->write(dev, NULL, 0), 0);
		EXPECT(char_write_device(dev, buffer, count), CHAR_ERR_NO_SPACE);
		EXPECT(char_write_id(dev->device_id, buffer, count),
		       CHAR_ERR_NO_SPACE);
		EXPECT(char_write(dev->device_id, buffer, count),
		       CHAR_ERR_NO_SPACE);
		EXPECT(vfs_write(file, buffer, count), VFS_ERR_NO_SPACE);
		break;
	}
	}

	for (uint32_t i = 0; i < sizeof(bytes); i++) {
		int inside = i >= 2 && i < count + 2;
		int expected = step == 3 && inside ? 0 : 0xa5;

		if (bytes[i] != expected) {
			fprintf(stderr, "%s count=%u buffer[%d] ", path, count,
				(int)i - 2);
			EXPECT(bytes[i], expected);
		}
	}
	EXPECT(file->position == 0, 1);
	EXPECT(vfs_close(file), 0);
}

static void check_sync(void)
{
	EXPECT(vfs_sync(), 0);
	EXPECT(sync_calls, 0);
	disks = 1;
	EXPECT(vfs_sync(), 0);
	EXPECT(sync_calls, 1);
	sync_result = -1;
	EXPECT(vfs_sync(), VFS_ERR_IO);
	EXPECT(sync_calls, 2);
}

int main(int argc, char **argv)
{
	const uint32_t counts[] = {1, 7, 513};
	int step = argc == 2 ? atoi(argv[1]) : -1;

	EXPECT(char_registry_init(), 0);
	EXPECT(memdev_register(), CHAR_ERR_INVALID);
	EXPECT(driver_count(), 0);
	EXPECT(memdev_register_driver(), 0);
	EXPECT(memdev_register_driver(), 0);
	EXPECT(driver_count(), 1);
	EXPECT(device_count(), 0);
	EXPECT(char_device_count(), 0);
	EXPECT(memdev_register(), 0);
	EXPECT(vfs_mount("/dev", &devfs_superblock), 0);
	if (step == 0)
		check_wiring();
	else if (step == 5)
		check_sync();
	else if (step >= 1 && step <= 4) {
		for (uint32_t i = 0; i < sizeof(counts) / sizeof(counts[0]);
		     i++) {
			if (step <= 2)
				check_transfer(step, "/dev/null", counts[i]);
			if (step == 2 || step == 3)
				check_transfer(step, "/dev/zero", counts[i]);
			if (step >= 3)
				check_transfer(step, "/dev/full", counts[i]);
		}
	} else {
		return 2;
	}
	return 0;
}

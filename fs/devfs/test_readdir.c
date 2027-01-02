/* Drive the mounted DevFS through VFS handles. No disk I/O is allowed. */
#include "../../drivers/core/tests/collect.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <memdev.h>
#include <usb_bus.h>
#include <vfs.h>

static int unexpected_read(block_device_t *dev, uint64_t lba, uint32_t n,
			   void *buf)
{
	(void)dev;
	(void)lba;
	(void)buf;
	(void)n;
	abort();
}

static int unexpected_write(block_device_t *dev, uint64_t lba, uint32_t n,
			    const void *buf)
{
	(void)dev;
	(void)lba;
	(void)buf;
	(void)n;
	abort();
}

static const block_operations_t disk_ops = {
	.read = unexpected_read,
	.write = unexpected_write,
};

static const struct device_driver disk_driver = {
	.name = "test-disk",
};

static struct device disk_owner = {.name = "sda", .driver = &disk_driver};
static block_device_t disk = {
	.owner = &disk_owner,
	.sectors = 32,
	.sector_size = BLK_SECTOR_SIZE,
	.operations = &disk_ops,
};
static struct device partition_owner = {.name = "sda1"};
static block_device_t partition = {
	.owner = &partition_owner,
	.sectors = 8,
	.sector_size = BLK_SECTOR_SIZE,
	.operations = &disk_ops,
	.parent = &disk,
	.start_lba = 1,
};

static void check(int ok, const char *expression, int line)
{
	if (!ok) {
		fprintf(stderr, "test_readdir.c:%d  %s\n", line, expression);
		exit(1);
	}
}

#define CHECK(expr) check((expr), #expr, __LINE__)

static vfs_file_t *open_dir(void)
{
	vfs_file_t *file;

	CHECK(vfs_open("/dev/", VFS_READ, &file) == 0);
	CHECK(file->inode == devfs_superblock.root);
	return file;
}

static void expect_entry(vfs_file_t *dir, const char *name)
{
	char path[VFS_PATH_MAX];
	vfs_dirent_t entry;
	vfs_stat_t info;
	uint64_t before = dir->position;
	int length;
	int result = vfs_readdir(dir, &entry);

	if (result != 1) {
		fprintf(stderr,
			"position=%llu expected %s, vfs_readdir returned %d\n",
			(unsigned long long)before, name, result);
		exit(1);
	}
	CHECK(dir->position == before + 1);
	CHECK(strcmp(entry.name, name) == 0);
	length = snprintf(path, sizeof(path), "/dev/%s", name);
	CHECK(length > 0 && (size_t)length < sizeof(path));
	CHECK(vfs_stat(path, &info) == 0);
	CHECK(entry.type == info.type && entry.number == info.number);
	CHECK(info.mode == 0600 && info.links == 1);
	CHECK(info.device == DEVICE_ID_INVALID);
	CHECK(info.rdev != DEVICE_ID_INVALID);
	if (info.type == VFS_INODE_BLOCK) {
		block_device_t *device = blk_device_find(name);

		CHECK(device && info.rdev == device->device_id);
		CHECK(info.size == device->sectors * BLK_SECTOR_SIZE);
	} else {
		char_device_t *device = char_device_find(name);

		CHECK(info.type == VFS_INODE_CHARACTER && info.size == 0);
		CHECK(device && info.rdev == device->device_id);
	}
}

static void expect_walk(vfs_file_t *dir)
{
	vfs_dirent_t entry;

	if (char_device_count()) {
		expect_entry(dir, "null");
		expect_entry(dir, "zero");
		expect_entry(dir, "full");
	}
	if (blk_device_count()) {
		expect_entry(dir, "sda");
		expect_entry(dir, "sda1");
	}
	CHECK(vfs_readdir(dir, &entry) == 0);
	CHECK(vfs_readdir(dir, &entry) == 0);
	CHECK(dir->position == char_device_count() + blk_device_count());
}

static void check_walk(void)
{
	vfs_file_t *dir = open_dir();
	vfs_dirent_t entry;

	expect_walk(dir);
	CHECK(vfs_seek(dir, 1) == VFS_ERR_INVALID);
	CHECK(vfs_seek(dir, BLK_SECTOR_SIZE) == VFS_ERR_INVALID);
	CHECK(dir->position == char_device_count() + blk_device_count());
	CHECK(vfs_seek(dir, 0) == 0);
	CHECK(dir->position == 0);
	expect_walk(dir);
	dir->position = 1ULL << 32;
	CHECK(vfs_readdir(dir, &entry) == 0);
	CHECK(dir->position == 1ULL << 32);
	dir->position = UINT64_MAX;
	CHECK(vfs_readdir(dir, &entry) == 0);
	CHECK(dir->position == UINT64_MAX);
	CHECK(vfs_close(dir) == 0);
}

static void check_handles(void)
{
	vfs_file_t *a = open_dir(), *b = open_dir(), *other;
	vfs_dirent_t entry;
	vfs_stat_t info;

	CHECK(vfs_open("/dev", VFS_WRITE, &other) == VFS_ERR_ACCESS);
	CHECK(vfs_open("/dev", VFS_READ | VFS_CREATE, &other) ==
	      VFS_ERR_ACCESS);
	CHECK(vfs_open("/dev/null", VFS_READ, &other) == 0);
	CHECK(vfs_fstat(other, &info) == 0);
	CHECK(info.type == VFS_INODE_CHARACTER);
	CHECK(info.rdev == char_device_find("null")->device_id);
	CHECK(vfs_readdir(other, &entry) == VFS_ERR_NOT_DIRECTORY);
	CHECK(vfs_seek(other, 0) == VFS_ERR_UNSUPPORTED);
	CHECK(vfs_seek(other, BLK_SECTOR_SIZE) == VFS_ERR_UNSUPPORTED);
	CHECK(other->position == 0);
	CHECK(vfs_close(other) == 0);
	CHECK(vfs_readdir(NULL, &entry) == VFS_ERR_INVALID);
	CHECK(vfs_readdir(a, NULL) == VFS_ERR_INVALID);
	CHECK(a->position == 0);
	expect_entry(a, "null");
	expect_entry(b, "null");
	CHECK(vfs_fstat(a, &info) == 0);
	CHECK(info.type == VFS_INODE_DIRECTORY && info.mode == 0755);
	CHECK(info.rdev == DEVICE_ID_INVALID);
	CHECK(a->position == 1 && b->position == 1);

	/* Retry the same slot after an invalid destination. */
	CHECK(vfs_readdir(a, NULL) == VFS_ERR_INVALID);
	CHECK(a->position == 1);
	CHECK(vfs_file_get(a) == 0);
	expect_entry(a, "zero");
	CHECK(vfs_close(a) == 0);
	expect_entry(a, "full");
	CHECK(vfs_seek(a, 0) == 0);
	CHECK(a->position == 0);
	CHECK(b->position == 1);
	expect_entry(a, "null");
	expect_entry(b, "zero");
	CHECK(vfs_close(a) == 0);
	CHECK(vfs_close(b) == 0);
	CHECK(devfs_superblock.root->references == 0);
}

static void check_mount(void)
{
	file_system_type_t *type;
	vfs_superblock_t *sb = NULL;

	CHECK(vfs_mount("/", &ramfs_superblock) == 0);
	/* The occupied root forces rollback after registering the instance. */
	CHECK(devfs_mount("/") == VFS_ERR_INVALID);
	CHECK(!get_fs_type("devfs") && !devfs_superblock.fs_type);
	CHECK(list_empty_careful(&devfs_superblock.fs_instance));
	CHECK(vfs_init() == 0);
	CHECK(vfs_init() == 0);
	type = get_fs_type("devfs");
	CHECK(type && type == devfs_superblock.fs_type);
	CHECK(type->get_sb(device_id_make(1, 1), 0, &sb) == VFS_ERR_INVALID);
	CHECK(type->get_sb(DEVICE_ID_INVALID, 1, &sb) == VFS_ERR_INVALID);
	CHECK(type->get_sb(DEVICE_ID_INVALID, 0, NULL) == VFS_ERR_INVALID);
	CHECK(type->get_sb(DEVICE_ID_INVALID, 0, &sb) == 0);
	CHECK(sb == &devfs_superblock);
	CHECK(find_super(type, DEVICE_ID_INVALID) == sb);
	CHECK(unregister_super(sb) == VFS_ERR_BUSY);
	CHECK(unregister_filesystem(type) == VFS_ERR_BUSY);
}

static void register_disks(void)
{
	device_id_t id;

	CHECK(blk_publish(&partition) < 0);
	CHECK(!partition.device_id && !partition.owner->driver &&
	      !blk_device_count());
	CHECK(blk_publish(&disk) == 0);
	id = disk.device_id;
	CHECK(blk_publish(&disk) == 0 && disk.device_id == id);
	CHECK(blk_publish(&partition) == 0);
	CHECK(blk_device_count() == 2);
	CHECK(partition.owner->driver == disk.owner->driver);
	CHECK(device_id_major(id) == device_id_major(partition.device_id));
	CHECK(device_id_minor(id) == 0);
	CHECK(device_id_minor(partition.device_id) == 1);
}

static void check_device_ids(int disks_first)
{
	static struct device extra_owner, second_owner;
	static char_device_t extra = {.owner = &extra_owner};
	static block_device_t second_disk;
	char_device_t *first = char_device_find("null");
	vfs_file_t *file;
	vfs_stat_t info;

	CHECK(first && first->device_id);
	struct device_snapshot seen = {0};
	CHECK(!device_for_each(&seen, collect_device));
	CHECK(seen.items[0] == (disks_first ? disk.owner : first->owner));
	CHECK(first->device_id == device_id_make(1, 0));
	CHECK(disk.device_id == first->device_id);
	CHECK(partition.device_id == char_device_find("zero")->device_id);
	CHECK(memdev_register() == 0 && char_device_count() == 3);
	CHECK(device_count() == 5);
	CHECK(blk_device_get(0) == &disk && !blk_device_get(2));
	CHECK(char_device_get(0) == first && !char_device_get(3));

	/* Conflicts fail before publication, even across device kinds. */
	extra.owner->driver = first->owner->driver;
	extra.owner->name = disk.owner->name;
	extra.operations = first->operations;
	CHECK(char_publish(&extra) == CHAR_ERR_EXISTS);
	CHECK(!extra.device_id && !char_device_find("sda"));
	extra.owner->name = "null2";
	/* mem owns exactly three minors. Retry with a driver that has space. */
	CHECK(char_publish(&extra) == CHAR_ERR_NO_SPACE);
	CHECK(!extra.device_id && !device_find("null2"));
	extra.owner->driver = &disk_driver;
	CHECK(char_publish(&extra) == 0);
	CHECK(extra.device_id == device_id_make(2, 0));
	second_disk = disk;
	second_disk.name = NULL;
	second_disk.owner = &second_owner;
	second_owner.driver = disk.owner->driver;
	second_disk.owner->name = "sdb";
	CHECK(blk_publish(&second_disk) < 0);
	second_disk.device_id = DEVICE_ID_INVALID;
	second_disk.owner->name = "zero";
	CHECK(blk_publish(&second_disk) < 0);
	CHECK(!second_disk.device_id && !blk_device_find("zero"));
	CHECK(vfs_stat("/dev/zero", &info) == 0);
	CHECK(info.type == VFS_INODE_CHARACTER);
	second_disk.owner->name = "sdb";
	/* Clearing the ID alone still leaves links copied from a live interface. */
	CHECK(blk_publish(&second_disk) < 0);
	second_disk.node = (struct list_head){0};
	second_disk.region_node = (struct list_head){0};
	CHECK(blk_publish(&second_disk) == 0);
	CHECK(device_id_major(second_disk.device_id) ==
	      device_id_major(disk.device_id));
	CHECK(device_id_minor(second_disk.device_id) == 2);

	seen.count = 0;
	CHECK(!device_for_each(&seen, collect_device));
	CHECK(device_count() == 7 && seen.count == 7);
	for (uint32_t i = 0; i < seen.count; i++) {
		struct device *dev = seen.items[i];

		CHECK(device_find(dev->name) == dev);
		if (dev->dev_class == &char_class) {
			char_device_t *ch = char_device_find(dev->name);

			CHECK(ch && char_device_lookup(ch->device_id) == ch);
			CHECK(!blk_device_find(dev->name));
		} else {
			block_device_t *blk = blk_device_find(dev->name);

			CHECK(blk && blk_device_lookup(blk->device_id) == blk);
			CHECK(!char_device_find(dev->name));
		}
	}
	CHECK(vfs_open("/dev/sda1", VFS_READ, &file) == 0);
	CHECK(file->inode->block_device == &partition);
	CHECK(vfs_fstat(file, &info) == 0);
	CHECK(info.rdev == partition.device_id &&
	      info.device == DEVICE_ID_INVALID);
	CHECK(vfs_close(file) == 0);
}

/* Hold both inodes live even though their rdev values are identical. */
static void check_same_number(void)
{
	vfs_file_t *zero, *part;
	vfs_stat_t ch, blk;
	uint8_t value = 42;

	CHECK(!vfs_open("/dev/zero", VFS_READ, &zero));
	CHECK(!vfs_open("/dev/sda1", VFS_READ, &part));
	CHECK(zero->inode != part->inode);
	CHECK(!vfs_fstat(zero, &ch) && !vfs_fstat(part, &blk));
	CHECK(ch.rdev == device_id_make(1, 1) && ch.rdev == blk.rdev);
	CHECK(ch.type == VFS_INODE_CHARACTER && blk.type == VFS_INODE_BLOCK);
	CHECK(ch.number != blk.number);
	CHECK(zero->inode->char_device == char_device_find("zero"));
	CHECK(part->inode->block_device == &partition);
	CHECK(vfs_read(zero, &value, 1) == 1 && value == 0);
	CHECK(vfs_read(part, &value, 1) == VFS_ERR_INVALID);
	CHECK(!vfs_close(part) && !vfs_close(zero));
}

static int probe_usb(struct usb_device *device)
{
	CHECK(device->dev.state == DEVICE_PROBING);
	return 0;
}

static void check_hidden_hardware(void)
{
	static struct usb_device device = {
		.dev = {.name = "usb1-1"},
		.vendor_id = 1,
		.product_id = 2,
	};
	static const struct usb_driver driver = {
		.driver = {.name = "usb-test", .bus = &usb_bus_type},
		.vendor_id = 1,
		.product_id = 2,
		.probe = probe_usb,
	};
	vfs_stat_t info;
	vfs_dirent_t entry;
	vfs_file_t *dir;
	uint32_t visible = char_device_count() + blk_device_count();

	CHECK(!usb_bus_init());
	CHECK(!usb_register_device(&device));
	CHECK(device_find("usb1-1") == &device.dev && !device.dev.driver);
	CHECK(vfs_stat("/dev/usb1-1", &info) == VFS_ERR_NOT_FOUND);
	CHECK(!usb_register_driver(&driver) &&
	      device.dev.driver == &driver.driver);
	CHECK(vfs_stat("/dev/usb1-1", &info) == VFS_ERR_NOT_FOUND);
	CHECK(device_count() == visible + 1);
	dir = open_dir();
	for (uint32_t i = 0; i < visible; i++) {
		CHECK(vfs_readdir(dir, &entry) == 1);
		CHECK(strcmp(entry.name, "usb1-1"));
	}
	CHECK(!vfs_readdir(dir, &entry) && dir->position == visible);
	CHECK(!vfs_close(dir));
}

/* The owner has no /dev entry. Both front ends are found by their own names. */
static void check_shared_owner(void)
{
	static const struct device_class cls = {.name = "storage"};
	static struct device owner = {.name = "controller",
				      .driver = &disk_driver};
	static char_device_t ctl = {.owner = &owner, .name = "control"};
	static char_device_t log = {.owner = &owner, .name = "log"};
	static block_device_t data = {
		.owner = &owner,
		.name = "data",
		.operations = &disk_ops,
		.sectors = 8,
		.sector_size = BLK_SECTOR_SIZE,
	};
	vfs_file_t *file, *dir;
	vfs_dirent_t entry;
	vfs_stat_t info;
	static block_device_t replacement = {
		.owner = &owner, .name = "other-data", .operations = &disk_ops,
		.sectors = 24, .sector_size = BLK_SECTOR_SIZE,
	};
	device_id_t old_id;
	uint32_t before = device_count();
	uint32_t chars = char_device_count();
	uint8_t value = 42;

	owner.dev_class = &cls;
	CHECK(!device_register(&owner));
	ctl.operations = char_device_find("zero")->operations;
	log.operations = char_device_find("null")->operations;
	CHECK(!char_register(&ctl) && !blk_register(&data) &&
	      !char_register(&log));
	CHECK(device_count() == before + 1 && owner.dev_class == &cls);
	CHECK(vfs_stat("/dev/controller", &info) == VFS_ERR_NOT_FOUND);
	CHECK(!device_find("control") && !device_find("data"));
	dir = open_dir();
	for (uint32_t i = 0; i < chars; i++)
		CHECK(vfs_readdir(dir, &entry) == 1);
	expect_entry(dir, "control");
	expect_entry(dir, "log");
	for (uint32_t i = 1; i < blk_device_count(); i++)
		CHECK(vfs_readdir(dir, &entry) == 1);
	expect_entry(dir, "data");
	CHECK(!vfs_readdir(dir, &entry) && !vfs_close(dir));
	CHECK(!vfs_open("/dev/control", VFS_READ, &file));
	CHECK(file->inode->char_device == &ctl);
	CHECK(!vfs_file_get(file));
	CHECK(char_unregister(&ctl) == CHAR_ERR_BUSY);
	CHECK(!vfs_close(file) && char_unregister(&ctl) == CHAR_ERR_BUSY);
	CHECK(vfs_read(file, &value, 1) == 1 && !value);
	CHECK(!vfs_close(file));
	old_id = ctl.device_id;
	CHECK(!char_unregister(&ctl) && !char_device_lookup(old_id));
	CHECK(vfs_stat("/dev/control", &info) == VFS_ERR_NOT_FOUND);
	CHECK(!char_register(&ctl) && ctl.device_id == old_id);
	CHECK(!vfs_open("/dev/log", VFS_READ, &file));
	CHECK(file->inode->char_device == &log && !vfs_read(file, &value, 1));
	CHECK(!vfs_close(file));
	CHECK(!vfs_open("/dev/data", VFS_READ, &file));
	CHECK(file->inode->block_device == &data && data.ref_count == 1);
	CHECK(blk_unregister(&data) == DEVICE_ERR_BUSY);
	CHECK(!vfs_close(file) && !data.ref_count);
	old_id = data.device_id;
	CHECK(!blk_unregister(&data) && !blk_device_lookup(old_id));
	CHECK(!blk_register(&replacement) && replacement.device_id == old_id);
	CHECK(vfs_stat("/dev/data", &info) == VFS_ERR_NOT_FOUND);
	CHECK(!vfs_stat("/dev/other-data", &info));
	CHECK(info.size == 24 * BLK_SECTOR_SIZE && info.rdev == old_id);
	CHECK(!vfs_open("/dev/other-data", VFS_READ, &file));
	CHECK(file->inode->block_device == &replacement && !vfs_close(file));
	CHECK(device_registered(&owner) && device_count() == before + 1);
	puts("DevFS: last-close protection and ID reuse with updated inode metadata passed");
	puts("DevFS: two character nodes and a block node share one owner");
}

int main(int argc, char **argv)
{
	int disks_first = argc == 2 && strcmp(argv[1], "--disks-first") == 0;
	int chars_first = argc == 2 && strcmp(argv[1], "--chars-first") == 0;

	CHECK(!char_registry_init() && !blk_registry_init());
	CHECK(!driver_register(&disk_driver));
	CHECK(blk_device_region_reserve(&disk_driver, 0, 0, 4));
	CHECK(!memdev_register_driver());
	CHECK(char_device_region_reserve(&disk_driver, 0, 0, 3));
	CHECK(!device_count() && !char_device_count() && !blk_device_count());
	check_mount();
	check_walk();
	if (disks_first) {
		register_disks();
		check_walk();
	}
	CHECK(memdev_register() == 0);
	check_walk();
	if (chars_first) {
		register_disks();
		check_walk();
	}
	check_handles();
	if (blk_device_count()) {
		check_device_ids(disks_first);
		check_same_number();
		printf("DevFS: equal character and block IDs, %s first, partition and retry OK\n",
		       disks_first ? "disks" : "characters");
	} else {
		puts("DevFS: directory rewind, character devices, access and cursors OK");
	}
	check_hidden_hardware();
	puts("DevFS: bound and unbound bus devices stay hidden");
	check_shared_owner();
	return 0;
}

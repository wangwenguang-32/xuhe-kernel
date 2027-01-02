#include <device.h>
#include "collect.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <char_device.h>
#include <block_device.h>
#include <partition.h>
#include <mbr.h>
#include <platform.h>
#include <usb_bus.h>

static int32_t read_byte(char_device_t *ch, void *buf, uint32_t size)
{
	assert(size == 1);
	*(uint8_t *)buf = *(uint8_t *)ch->private_data;
	return 1;
}

static int32_t write_byte(char_device_t *ch, const void *buf, uint32_t size)
{
	assert(size > 0);
	*(uint8_t *)ch->private_data = *(const uint8_t *)buf;
	return 1;
}

static int disk_read(block_device_t *disk, uint64_t lba, uint32_t count,
		     void *buf)
{
	(void)disk;
	(void)lba;
	(void)count;
	(void)buf;
	abort();
}

static int disk_write(block_device_t *disk, uint64_t lba, uint32_t count,
		      const void *buf)
{
	(void)disk;
	(void)lba;
	(void)count;
	(void)buf;
	abort();
}

struct driver_snapshot {
	const struct device_driver *items[MAX_DEVICE_DRIVERS + MAX_BUS_DRIVERS];
	uint32_t count;
};

static int collect_driver(const struct device_driver *drv, void *data)
{
	struct driver_snapshot *snapshot = data;

	assert(snapshot->count < MAX_DEVICE_DRIVERS + MAX_BUS_DRIVERS);
	snapshot->items[snapshot->count++] = drv;
	return 0;
}

static struct device_snapshot bound_to(const struct device_driver *drv)
{
	struct device_snapshot seen = {0};

	assert(!driver_for_each_device(drv, &seen, collect_device));
	assert(seen.count == device_count_by_driver(drv));
	return seen;
}

static struct device_snapshot children_of(const struct device *parent)
{
	struct device_snapshot seen = {0};

	assert(!device_for_each_child(parent, &seen, collect_device));
	return seen;
}

static const char_operations_t char_ops = {.read = read_byte};
static const block_operations_t disk_ops = {.read = disk_read,
					    .write = disk_write};
static const struct device_driver stream = {
	.name = "stream",
};
static const struct device_driver storage = {
	.name = "disk",
};

/* Publication must never insert a missing driver, even via typed helpers. */
static void check_explicit_registration(void)
{
	static struct device owner = {.name = "port", .driver = &stream};
	static char_device_t port = {.owner = &owner, .operations = &char_ops};
	static struct device disk_owner = {.name = "disk0", .driver = &storage};
	static block_device_t disk = {
		.owner = &disk_owner, .sectors = 32, .sector_size = BLK_SECTOR_SIZE,
		.operations = &disk_ops,
	};

	owner.dev_class = &char_class;
	assert(device_register(&owner) == DEVICE_ERR_INVALID);
	assert(char_publish(&port) == CHAR_ERR_INVALID);
	assert(blk_publish(&disk) < 0);
	assert(!driver_count() && !device_count());
	assert(!device_class_find("char") && !device_class_find("block"));
	assert(!char_device_count() && !blk_device_count());
	assert(!port.device_id && !disk.device_id);
	assert(owner.state == DEVICE_NEW && disk_owner.state == DEVICE_NEW);
	assert(!owner.driver_node.next && !disk_owner.driver_node.next);

	assert(!driver_registered(NULL) && !driver_registered(&stream));
	assert(!driver_register(&stream) && !driver_register(&storage));
	assert(driver_registered(&stream) && driver_registered(&storage));
	assert(driver_count() == 2 && !device_count());
	/* A registered driver still needs its own region in each namespace. */
	assert(char_publish(&port) == CHAR_ERR_INVALID);
	assert(blk_publish(&disk) < 0);
	assert(!device_count() && !port.device_id && !disk.device_id);
	assert(char_device_region_reserve(&stream, 0, 0, 1));
	assert(blk_device_region_reserve(&storage, 0, 0, 1));
	assert(!char_publish(&port) && !blk_publish(&disk));
	assert(port.device_id == device_id_make(1, 0));
	assert(disk.device_id == device_id_make(1, 0));
	assert(bound_to(&stream).items[0] == &owner);
	assert(bound_to(&storage).items[0] == &disk_owner);
	assert(driver_count() == 2 && device_count() == 2);
	puts("Publication: missing drivers rejected without side effects, retry passed");
}

static void check_drivers(void)
{
	static const struct device_driver other = {
		.name = "other",
	};
	static const struct device_driver unnamed = {
		.name = "",
	};
	static const char_operations_t other_ops = {.read = read_byte};
	static uint8_t data[] = {7, 42};
	static struct device a_owner = {.name = "a", .driver = &stream};
	static char_device_t a = {
		.owner = &a_owner,
		.private_data = &data[0],
		.operations = &char_ops,
	};
	static struct device b_owner, c_owner;
	static char_device_t b = {.owner = &b_owner};
	static char_device_t c = {.owner = &c_owner};
	uint8_t out;

	struct device_snapshot seen = {0};
	struct driver_snapshot registered = {0};

	assert(!device_for_each(&seen, collect_device) && !seen.count);
	assert(!driver_for_each(&registered, collect_driver) && !registered.count);
	assert(device_for_each(NULL, NULL) == DEVICE_ERR_INVALID);
	assert(driver_for_each(NULL, NULL) == DEVICE_ERR_INVALID);
	assert(!device_count());
	assert(!device_find(NULL) && !char_device_lookup(0) &&
	       !blk_device_lookup(0));
	assert(!driver_count());
	assert(!driver_find(NULL) && !driver_find(""));
	assert(!driver_find("missing"));
	assert(!device_count_by_driver(NULL));
	assert(driver_for_each_device(NULL, &seen, collect_device) == DEVICE_ERR_INVALID);
	assert(!device_class_find(NULL) && !device_count_by_class(NULL));
	assert(class_for_each_device(NULL, &seen, collect_device) == DEVICE_ERR_INVALID);
	assert(driver_register(NULL) == DEVICE_ERR_INVALID);
	assert(driver_register(&unnamed) == DEVICE_ERR_INVALID);
	assert(!char_device_find(NULL) && !blk_device_find(NULL));
	b.operations = &char_ops;
	b.owner->name = "b";
	assert(char_publish(&b) == CHAR_ERR_INVALID);
	assert(!driver_register(&stream));
	assert(char_device_region_reserve(&stream, 0, 0, 2));
	b.owner->bus = &usb_bus_type;
	b.owner->driver = &stream;
	assert(char_publish(&b) == CHAR_ERR_INVALID);
	b.owner->bus = NULL;
	b.owner->driver = &unnamed;
	assert(char_publish(&b) == CHAR_ERR_INVALID);
	b.owner->driver = &stream;
	b.owner->name = "a/b";
	assert(char_publish(&b) == CHAR_ERR_INVALID);
	assert(!b.device_id && !device_count() && driver_count() == 1);

	assert(char_publish(&a) == 0 && char_publish(&a) == 0);
	assert(a.device_id == device_id_make(1, 0));
	b.owner->name = "a";
	assert(char_publish(&b) == CHAR_ERR_EXISTS);
	b.owner->name = "b";
	b.device_id = a.device_id;
	assert(char_publish(&b) == CHAR_ERR_INVALID);
	assert(!driver_find("other") && driver_count() == 1);
	assert(!b.owner->driver_node.next && !b.owner->driver_node.prev);
	b.device_id = 0;
	assert(!driver_register(&other));
	assert(char_device_region_reserve(&other, 0, 0, 1));
	b.owner->driver = &other;
	assert(char_publish(&b) == 0);
	/* Same operations, different drivers. */
	assert(b.device_id == device_id_make(2, 0));
	/* Same driver, different operations. */
	c.owner->name = "c";
	c.owner->driver = &stream;
	c.private_data = &data[1];
	c.operations = &other_ops;
	assert(char_publish(&c) == 0);
	assert(c.device_id == device_id_make(1, 1));
	assert(char_read(a.device_id, &out, 1) == 1 && out == 7);
	assert(char_read(c.device_id, &out, 1) == 1 && out == 42);
	assert(char_device_lookup(c.device_id) == &c);
	assert(char_device_find("c") == &c && device_find("c") == c.owner);
	assert(!blk_device_find("c"));
	assert(!device_for_each(&seen, collect_device));
	assert(device_count() == 3 && seen.count == 3);
	assert(seen.items[0] == a.owner && seen.items[1] == b.owner &&
	       seen.items[2] == c.owner);
	/* Global order is a, b, c. Only a and c belong to stream. */
	assert(driver_count() == 2 && driver_find("stream") == &stream);
	assert(!driver_for_each(&registered, collect_driver));
	assert(registered.count == 2 && registered.items[0] == &stream &&
	       registered.items[1] == &other);
	assert(a.owner->dev_class == &char_class);
	seen.count = 0;
	assert(!class_for_each_device(&char_class, &seen, collect_device));
	assert(seen.count == 3 && seen.items[1] == b.owner);
	assert(char_publish(&a) == 0 && driver_register(&stream) == 0);
	assert(device_count_by_driver(&stream) == 2);
	assert(bound_to(&stream).items[0] == a.owner);
	assert(bound_to(&stream).items[1] == c.owner);
	assert(bound_to(&stream).count == 2);
	assert(a.owner->driver_node.next == &c.owner->driver_node);
	assert(c.owner->driver_node.prev == &a.owner->driver_node);
	assert(device_count_by_driver(&other) == 1);
	assert(bound_to(&other).items[0] == b.owner);
	puts("Drivers: identity, validation, private data and ID reuse passed");
}

static void check_driver_registry(void)
{
	static struct device_driver reserved[MAX_DEVICE_DRIVERS];
	static const struct device_driver invalid = {.name = NULL};
	static const struct device_driver overflow = {
		.name = "overflow",
	};
	static const struct device_driver same_name = {
		.name = "stream",
	};
	static struct device first_owner = {.name = "first",
					    .driver = &same_name};
	static char_device_t first = {
		.owner = &first_owner,
		.operations = &char_ops,
	};
	static struct device second_owner = {.name = "second",
					     .driver = &stream};
	static char_device_t second = {
		.owner = &second_owner,
		.operations = &char_ops,
	};
	static struct device extra_owner = {.name = "extra",
					    .driver = &overflow};
	static char_device_t extra = {
		.owner = &extra_owner,
		.operations = &char_ops,
	};

	assert(driver_register(&invalid) == DEVICE_ERR_INVALID);
	assert(driver_register(&stream) == 0 && driver_register(&stream) == 0);
	assert(driver_count() == 1 && !device_count());
	assert(!char_device_count() && !blk_device_count());
	assert(!device_count_by_driver(&stream));
	assert(!bound_to(&stream).count);
	assert(!char_device_lookup(device_id_make(1, 0)));
	assert(driver_for_each_device(&same_name, NULL, collect_device) == DEVICE_ERR_INVALID);

	/* A registered descriptor with an identical name is not interchangeable. */
	assert(char_device_region_reserve(&same_name, 0, 0, 1));
	assert(char_device_region_reserve(&stream, 0, 0, 2));
	assert(!driver_registered(&same_name));
	assert(char_publish(&first) == CHAR_ERR_INVALID);
	assert(!first.device_id && first_owner.state == DEVICE_NEW);
	assert(!first_owner.dev_class);
	assert(!device_count() && driver_count() == 1);
	assert(!driver_register(&same_name));

	/* Major numbers follow reservation order, independently of driver order. */
	assert(char_publish(&first) == 0 && char_publish(&second) == 0);
	assert(driver_count() == 2 && driver_find("stream") == &stream);
	struct driver_snapshot registered = {0};
	assert(!driver_for_each(&registered, collect_driver));
	assert(registered.count == 2 && registered.items[1] == &same_name);
	assert(first.device_id == device_id_make(1, 0));
	assert(second.device_id == device_id_make(2, 0));
	assert(bound_to(&stream).items[0] == second.owner);
	assert(bound_to(&same_name).items[0] == first.owner);
	assert(char_device_lookup(device_id_make(1, 0)) == &first);
	assert(char_device_lookup(device_id_make(2, 0)) == &second);
	assert(!char_device_lookup(device_id_make(2, 1)));
	assert(!char_device_lookup(device_id_make(3, 0)));
	assert(!char_device_lookup(UINT32_MAX));

	/* A full driver table can still accept instances of known drivers. */
	for (uint32_t i = driver_count(); i < MAX_DEVICE_DRIVERS; i++) {
		reserved[i].name = "reserved";
		assert(driver_register(&reserved[i]) == 0);
	}
	assert(driver_register(&overflow) == DEVICE_ERR_NO_SPACE);
	assert(char_publish(&extra) == CHAR_ERR_INVALID);
	assert(!extra.device_id && !extra.owner->driver_node.next);
	assert(device_count() == 2 && !driver_find("overflow"));
	extra.owner->driver = &stream;
	assert(char_publish(&extra) == 0);
	assert(extra.device_id == device_id_make(2, 1));
	assert(bound_to(&stream).items[1] == extra.owner);
	puts("Driver registry: descriptor identity, empty lists and capacity passed");
}

/* Region membership and registration order are independent. */
static void check_regions(void)
{
	static const struct device_driver third = {.name = "third"};
	static struct device a = {.name = "a", .driver = &stream};
	static struct device b = {.name = "b", .driver = &storage};
	static struct device failed = {.name = "a", .driver = &stream};
	static char_device_t a0 = {.owner = &a, .operations = &char_ops};
	static char_device_t b0 = {.owner = &b, .operations = &char_ops};
	static char_device_t a1 = {
		.owner = &a, .name = "a1", .operations = &char_ops,
	};
	static char_device_t a2 = {
		.owner = &a, .name = "a2", .operations = &char_ops,
	};
	static char_device_t extra = {
		.owner = &failed, .name = "extra", .operations = &char_ops,
	};
	device_id_t base = device_id_make(7, 65533);
	char_device_t copy;

	assert(!char_device_region_reserve(&stream, 0, 0, MAX_CHAR_DEVICES + 1));
	assert(!char_device_region_reserve(NULL, 1, 0, 1));
	assert(!char_device_region_reserve(&stream, 65536, 0, 1));
	assert(!char_device_region_reserve(&stream, 1, 65536, 1));
	assert(!char_device_region_reserve(&stream, 1, 0, 0));
	assert(!char_device_region_reserve(&stream, 1, 65535, 2));
	assert(!char_device_region_reserve(&stream, 1, 1, UINT32_MAX));
	assert(char_device_region_reserve(&stream, 7, 65533, 3) == base);
	assert(!char_device_region_reserve(&stream, 7, 65533, 3));
	assert(!char_device_region_reserve(&stream, 8, 0, 1));
	assert(!char_device_region_reserve(&storage, 7, 0, 1));
	assert(blk_device_region_reserve(&stream, 7, 65533, 3) == base);
	assert(!char_device_lookup(base) && !blk_device_lookup(base));
	assert(!device_count() && !driver_count() && !char_device_count());

	assert(!driver_register(&stream));
	assert(!driver_register(&storage));
	assert(!char_publish(&a0) && a0.device_id == base);
	assert(char_device_region_release(&stream) == CHAR_ERR_BUSY);
	assert(!blk_device_region_release(&stream));
	assert(char_device_region_reserve(&storage, 0, 0, 1));
	assert(!char_publish(&b0) && b0.device_id == device_id_make(1, 0));
	/* A core name collision fails after preparing the candidate ID. */
	assert(char_publish(&extra) == CHAR_ERR_EXISTS);
	assert(!extra.device_id && !extra.region_node.next && !extra.node.next);
	assert(!char_register(&a1) && a1.device_id == base + 1);
	assert(!char_register(&a2) && a2.device_id == base + 2);
	assert(a0.node.next == &b0.node && b0.node.next == &a1.node);
	assert(a0.region_node.next == &a1.region_node);
	assert(a1.region_node.next == &a2.region_node);
	assert(char_device_get(1) == &b0 && char_device_get(2) == &a1);
	assert(char_device_lookup(base + 1) == &a1);
	assert(!char_device_lookup(device_id_make(7, 0)));
	failed.name = "new-owner";
	assert(char_publish(&extra) == CHAR_ERR_NO_SPACE);
	assert(!device_find("new-owner") && !char_device_find("extra"));
	assert(!char_register(&a0) && char_device_count() == 4);

	copy = a1;
	assert(char_unregister(&copy) == CHAR_ERR_NO_DEVICE);
	assert(char_device_get_ref(NULL) == CHAR_ERR_INVALID);
	assert(char_device_get_ref(&copy) == CHAR_ERR_NO_DEVICE);
	assert(!copy.ref_count);
	a1.ref_count = UINT32_MAX;
	assert(char_device_get_ref(&a1) == CHAR_ERR_OVERFLOW);
	assert(a1.ref_count == UINT32_MAX);
	a1.ref_count = 0;
	assert(!char_device_get_ref(&a1));
	assert(!char_device_get_ref(&a1));
	assert(a1.ref_count == 2);
	char_device_put_ref(&a1);
	assert(char_unregister(&a1) == CHAR_ERR_BUSY);
	char_device_put_ref(&a1);
	/* An extra put must not wrap a zero count. */
	char_device_put_ref(&a1);
	assert(!a1.ref_count);
	assert(!char_unregister(&a1));
	assert(char_device_get_ref(&a1) == CHAR_ERR_NO_DEVICE);
	assert(!char_device_lookup(base + 1) && !char_device_find("a1"));
	assert(!a1.device_id && !a1.node.prev && !a1.region_node.next);
	assert(char_unregister(&a1) == CHAR_ERR_NO_DEVICE);
	assert(!char_publish(&extra) && extra.device_id == base + 1);
	assert(char_device_lookup(base + 1) == &extra && char_device_get(3) == &extra);
	assert(char_device_lookup(base + 2) == &a2);
	assert(!char_unregister(&extra) && !char_unregister(&a0));
	assert(!char_unregister(&a2) && !char_device_lookup(base));
	assert(device_registered(&a) && device_registered(&failed));
	assert(!char_device_region_reserve(&third, 7, 0, 1));
	assert(!char_register(&a1) && a1.device_id == base);
	assert(!char_unregister(&a1) && !char_device_region_release(&stream));
	assert(char_device_region_release(&stream) < 0);
	assert(char_device_region_reserve(&third, 7, 0, 1) == device_id_make(7, 0));
	assert(char_device_region_reserve(&stream, 0, 3, 8) == device_id_make(2, 3));
	assert(!char_unregister(&b0));
	assert(!char_device_region_reserve(&storage, 0, 0, 1));
	assert(!char_device_region_release(&storage));
	assert(!char_device_count() && !char_device_lookup(device_id_make(1, 0)));
	assert(char_device_region_reserve(&storage, 0, 0, 1) == device_id_make(1, 0));
	puts("Regions: driver grouping, independent reservations, rollback and reuse passed");
}

static void check_region_capacity(void)
{
	static struct device owner = {.name = "uart", .driver = &stream};
	static char_device_t ports[MAX_CHAR_DEVICES];
	static char names[MAX_CHAR_DEVICES][16];
	static struct device_driver drivers[MAX_CHAR_DEVICES];
	device_id_t base = device_id_make(DEVICE_NUMBER_MAX,
					  DEVICE_NUMBER_MAX + 1 - MAX_CHAR_DEVICES);

	for (uint32_t i = 0; i < MAX_CHAR_DEVICES; i++) {
		snprintf(names[i], sizeof(names[i]), "port%u", i);
		drivers[i].name = names[i];
		assert(char_device_region_reserve(&drivers[i], 0, 0, 1) ==
		       device_id_make(i + 1, 0));
	}
	/* Regions come from Slab, independently of the per-region bitmap. */
	assert(!char_device_count());
	assert(char_device_region_reserve(&stream, 0, 0, 1) ==
	       device_id_make(MAX_CHAR_DEVICES + 1, 0));
	assert(!char_device_region_release(&stream));
	for (uint32_t i = 0; i < MAX_CHAR_DEVICES; i++)
		assert(!char_device_region_release(&drivers[i]));

	assert(char_device_region_reserve(&stream, DEVICE_NUMBER_MAX,
				   device_id_minor(base), MAX_CHAR_DEVICES) == base);
	assert(!driver_register(&stream));
	owner.dev_class = &char_class;
	assert(!device_register(&owner));
	for (uint32_t i = 0; i < MAX_CHAR_DEVICES; i++) {
		ports[i].owner = &owner;
		ports[i].name = names[i];
		ports[i].operations = &char_ops;
		assert(!char_register(&ports[i]) && ports[i].device_id == base + i);
	}
	assert(char_device_lookup(UINT32_MAX) == &ports[MAX_CHAR_DEVICES - 1]);
	assert(!char_unregister(&ports[MAX_CHAR_DEVICES - 1]));
	assert(!char_unregister(&ports[0]));
	assert(!char_register(&ports[MAX_CHAR_DEVICES - 1]));
	assert(ports[MAX_CHAR_DEVICES - 1].device_id == base);
	assert(!char_register(&ports[0]) && ports[0].device_id == UINT32_MAX);
	assert(char_device_lookup(UINT32_MAX) == &ports[0]);
	puts("Region capacity: empty reservations, full bitmap and 16-bit boundaries passed");
}

static void check_character_io(void)
{
	static const char_operations_t write_ops = {.write = write_byte};
	static uint8_t byte;
	static struct device reader_owner = {.name = "in", .driver = &stream};
	static char_device_t reader = {
		.owner = &reader_owner,
		.private_data = &byte,
		.operations = &char_ops,
	};
	static struct device writer_owner = {.name = "out", .driver = &stream};
	static char_device_t writer = {
		.owner = &writer_owner,
		.private_data = &byte,
		.operations = &write_ops,
	};
	char_device_t copy;
	device_id_t in, out;
	uint8_t value;

	assert(char_read_device(NULL, &value, 1) == CHAR_ERR_NO_DEVICE);
	assert(char_read_device(&reader, &value, 1) == CHAR_ERR_NO_DEVICE);
	assert(char_write_id(DEVICE_ID_INVALID, NULL, 0) == CHAR_ERR_NO_DEVICE);
	assert(!driver_register(&stream));
	assert(char_device_region_reserve(&stream, 0, 0, 2));
	assert(char_publish(&reader) == 0 && char_publish(&writer) == 0);
	in = reader.device_id;
	out = writer.device_id;
	copy = reader;
	assert(char_read_device(&copy, &value, 1) == CHAR_ERR_NO_DEVICE);

	/* The writer accepts a single byte even when given a longer buffer. */
	assert(char_write_device(&writer, "ab", 2) == 1);
	assert(char_read_id(in, &value, 1) == 1 && value == 'a');
	assert(char_write_id(out, "cd", 2) == 1);
	assert(char_read_device(&reader, &value, 1) == 1 && value == 'c');
	assert(char_write(out, "ef", 2) == 1);
	assert(char_read(in, &value, 1) == 1 && value == 'e');

	assert(char_read_device(&reader, NULL, 0) == 0);
	assert(char_write_id(out, NULL, 0) == 0);
	assert(char_write_device(&reader, NULL, 0) == 0);
	assert(char_read_id(in, NULL, 1) == CHAR_ERR_INVALID);
	assert(char_write_device(&writer, "x", (uint32_t)INT32_MAX + 1) ==
	       CHAR_ERR_INVALID);
	assert(char_read_device(&writer, &value, 1) == CHAR_ERR_UNSUPPORTED);
	assert(char_write_id(in, "x", 1) == CHAR_ERR_UNSUPPORTED);
	assert(byte == 'e');
	puts("Character I/O: pointers, IDs, legacy calls, short writes and errors passed");
}

/* Two primary partitions. The second one collides with a character device. */
static int second_slot = 1;

int mbr_read(device_id_t id, part_t entries[MBR_PARTITION_COUNT])
{
	assert(blk_device_lookup(id) == blk_device_find("sda"));
	memset(entries, 0, MBR_PARTITION_COUNT * sizeof(*entries));
	entries[0] = (part_t){.type = 0x83, .start_lba = 1, .sector_count = 8};
	entries[second_slot] =
		(part_t){.type = 0x83, .start_lba = 9, .sector_count = 8};
	return 0;
}

static void check_partitions(void)
{
	static struct device conflict_owner = {.name = "sda2",
					       .driver = &stream};
	static char_device_t conflict = {
		.owner = &conflict_owner,
		.operations = &char_ops,
	};
	static struct device disk_owner = {.name = "sda", .driver = &storage};
	static block_device_t disk = {
		.owner = &disk_owner,
		.sectors = 32,
		.sector_size = BLK_SECTOR_SIZE,
		.operations = &disk_ops,
	};
	static const struct device_driver wrong = {
		.name = "other-disk",
	};
	struct device invalid_owner = {0};
	block_device_t invalid = disk;
	block_device_t *a, *b;

	assert(!driver_register(&stream));
	assert(!driver_register(&storage));
	assert(char_device_region_reserve(&stream, 0, 0, 1));
	assert(blk_device_region_reserve(&storage, 0, 0, 3));
	assert(char_publish(&conflict) == 0 && blk_publish(&disk) == 0);
	assert(disk.device_id == device_id_make(1, 0));
	assert(conflict.device_id == disk.device_id);
	assert(char_device_lookup(disk.device_id) == &conflict);
	assert(blk_device_lookup(conflict.device_id) == &disk);
	assert(char_write_id(disk.device_id, "x", 1) == CHAR_ERR_UNSUPPORTED);
	invalid.owner = &invalid_owner;
	invalid.owner->name = "sda2";
	invalid.owner->driver = NULL;
	invalid.parent = &disk;
	invalid.sectors = 8;
	assert(blk_publish(&invalid) < 0);
	assert(!invalid.owner->driver && !invalid.device_id &&
	       !invalid.owner->parent);
	invalid.owner->name = "sda1";
	invalid.owner->driver = &wrong;
	assert(blk_publish(&invalid) < 0);
	assert(!invalid.device_id && invalid.owner->driver == &wrong);
	assert(partition_scan_mbr(disk.device_id) < 0);
	assert(!device_find("sda1") && device_count() == 2);
	assert(device_find("sda2") == conflict.owner);
	second_slot = 2;
	assert(partition_scan_mbr(disk.device_id) == 2);
	a = blk_device_find("sda1");
	b = blk_device_find("sda3");
	assert(a && b && a->parent == &disk && b->parent == &disk);
	assert(a->owner->driver == &storage && b->owner->driver == &storage);
	assert(a->owner->parent == disk.owner &&
	       b->owner->parent == disk.owner);
	assert(children_of(disk.owner).items[0] == a->owner);
	assert(children_of(disk.owner).items[1] == b->owner);
	assert(children_of(disk.owner).count == 2);
	assert(a->device_id == device_id_make(1, 1));
	assert(b->device_id == device_id_make(1, 2) && b->start_lba == 9);
	assert(partition_scan_mbr(disk.device_id) < 0 && device_count() == 4);
	assert(driver_count() == 2 && !driver_find(wrong.name));
	assert(device_count_by_driver(&storage) == 3);
	assert(bound_to(&storage).items[0] == disk.owner);
	assert(bound_to(&storage).items[1] == a->owner);
	assert(bound_to(&storage).items[2] == b->owner);
	puts("Partitions: name conflict, retry, driver inheritance and offsets passed");
}

static void check_partition_capacity(void)
{
	static struct device disk_owner = {.name = "sda", .driver = &storage};
	static block_device_t disk = {
		.owner = &disk_owner,
		.sectors = 32,
		.sector_size = BLK_SECTOR_SIZE,
		.operations = &disk_ops,
	};
	static struct device plain[MAX_DEVICES];
	static struct device last = {.name = "last", .driver = &storage};
	static char_device_t control = {
		.owner = &disk_owner,
		.name = "control",
		.operations = &char_ops,
	};
	static char names[MAX_DEVICES][16];

	assert(!driver_register(&storage));
	assert(blk_device_region_reserve(&storage, 0, 0, 3));
	assert(char_device_region_reserve(&storage, 0, 0, 1));
	assert(!blk_publish(&disk));
	for (uint32_t i = 0; i < MAX_DEVICES - 2; i++) {
		snprintf(names[i], sizeof(names[i]), "plain%u", i);
		plain[i].name = names[i];
		plain[i].driver = &storage;
		plain[i].dev_class = &block_class;
		assert(!device_register(&plain[i]));
	}
	assert(device_class_slots_free() == 1 && blk_device_count() == 1);
	assert(partition_scan_mbr(disk.device_id) < 0);
	assert(device_class_slots_free() == 1 && blk_device_count() == 1);
	assert(!device_find("sda1") && !blk_device_find("sda1"));
	assert(children_of(&disk_owner).count == 0);
	last.dev_class = &block_class;
	assert(!device_register(&last));
	assert(!device_class_slots_free());
	assert(!char_register(&control) && char_device_count() == 1);
	assert(!device_class_slots_free() && device_count() == MAX_DEVICES);
	puts("Partitions: independent owner capacity checked before publication");
}

static void check_partition_region(void)
{
	static struct device owner = {.name = "sda", .driver = &storage};
	static block_device_t disk = {
		.owner = &owner, .sectors = 32, .sector_size = BLK_SECTOR_SIZE,
		.operations = &disk_ops,
	};
	static struct device part_owner = {.name = "sda1"};
	static block_device_t part = {
		.owner = &part_owner, .parent = &disk, .start_lba = 1,
		.sectors = 8, .sector_size = BLK_SECTOR_SIZE, .operations = &disk_ops,
	};
	block_device_t copy;
	device_id_t base = device_id_make(9, 65534);

	assert(blk_device_region_reserve(&storage, 9, 65534, 2) == base);
	assert(!driver_register(&storage));
	assert(!blk_publish(&disk) && disk.device_id == base);
	/* The table needs two minors. Only one remains in this region. */
	assert(partition_scan_mbr(base) < 0);
	assert(!device_find("sda1") && !blk_device_find("sda1"));
	assert(!disk.partitions_scanned && blk_device_count() == 1);
	assert(!blk_publish(&part) && part.device_id == base + 1);
	assert(blk_device_region_release(&storage) == DEVICE_ERR_BUSY);
	assert(blk_unregister(&disk) == DEVICE_ERR_BUSY);
	copy = part;
	assert(blk_device_get_ref(NULL) == BLK_ERR_INVALID);
	assert(blk_device_get_ref(&copy) == BLK_ERR_NO_DEVICE);
	assert(!copy.ref_count);
	part.ref_count = UINT32_MAX;
	assert(blk_device_get_ref(&part) == BLK_ERR_OVERFLOW);
	assert(part.ref_count == UINT32_MAX);
	part.ref_count = 0;
	assert(!blk_device_get_ref(&part));
	assert(!blk_device_get_ref(&part));
	assert(part.ref_count == 2);
	blk_device_put_ref(&part);
	assert(blk_unregister(&part) == DEVICE_ERR_BUSY);
	blk_device_put_ref(&part);
	/* An extra put must not wrap a zero count. */
	blk_device_put_ref(&part);
	assert(!part.ref_count);
	assert(!blk_unregister(&part) && !blk_device_lookup(base + 1));
	assert(blk_device_get_ref(&part) == BLK_ERR_NO_DEVICE);
	assert(!blk_unregister(&disk) && !blk_device_lookup(base));
	assert(!blk_device_count() && !blk_device_region_release(&storage));
	assert(blk_register(&disk) < 0 && !disk.device_id);
	assert(blk_device_region_reserve(&storage, 0, 0, 1));
	assert(!blk_register(&disk) && disk.device_id == device_id_make(1, 0));
	puts("Partition region: batch preflight, child protection and release passed");
}

static void check_capacity(void)
{
	static char_device_t chars[MAX_CHAR_DEVICES];
	static block_device_t disks[MAX_BLOCK_DEVICES];
	static struct device_driver drivers[MAX_DEVICES];
	static struct device owners[MAX_DEVICES];
	static char names[MAX_DEVICES][16];
	static struct device overflow_char_owner = {.name = "extra-char",
						    .driver = &drivers[0]};
	char_device_t overflow_char = {
		.owner = &overflow_char_owner,
		.operations = &char_ops,
	};
	static struct device overflow_disk_owner = {
		.name = "extra-disk", .driver = &drivers[MAX_CHAR_DEVICES],
	};
	block_device_t overflow_disk = {
		.owner = &overflow_disk_owner,
		.operations = &disk_ops,
		.sector_size = BLK_SECTOR_SIZE,
		.sectors = 1,
	};

	/* One region per driver, with independent char and block majors. */
	for (uint32_t i = 0; i < MAX_CHAR_DEVICES; i++) {
		snprintf(names[i], sizeof(names[i]), "ch%u", i);
		drivers[i].name = names[i];
		chars[i].owner = &owners[i];
		chars[i].owner->name = names[i];
		chars[i].owner->driver = &drivers[i];
		chars[i].operations = &char_ops;
		assert(!driver_register(&drivers[i]));
		assert(char_device_region_reserve(&drivers[i], 0, 0, 1));
		assert(char_publish(&chars[i]) == 0);
	}
	assert(char_publish(&overflow_char) == CHAR_ERR_NO_SPACE);
	assert(!overflow_char.device_id && !driver_find(stream.name));
	for (uint32_t i = 0; i < MAX_BLOCK_DEVICES; i++) {
		uint32_t j = MAX_CHAR_DEVICES + i;

		snprintf(names[j], sizeof(names[j]), "disk%u", i);
		drivers[j].name = names[j];
		disks[i] = overflow_disk;
		disks[i].owner = &owners[j];
		disks[i].owner->name = names[j];
		disks[i].owner->driver = &drivers[j];
		assert(!driver_register(&drivers[j]));
		assert(blk_device_region_reserve(&drivers[j], 0, 0, 1));
		assert(blk_publish(&disks[i]) == 0);
	}
	assert(blk_publish(&overflow_disk) < 0 && !overflow_disk.device_id);
	struct device_snapshot seen = {0};
	struct driver_snapshot registered = {0};
	assert(!device_for_each(&seen, collect_device));
	assert(!driver_for_each(&registered, collect_driver));
	assert(device_count() == MAX_DEVICES && seen.count == MAX_DEVICES);
	assert(registered.count == MAX_DEVICE_DRIVERS);
	assert(driver_count() == MAX_DEVICE_DRIVERS);
	assert(driver_register(&stream) == DEVICE_ERR_NO_SPACE);
	assert(driver_register(&drivers[0]) == 0);
	assert(char_device_count() == MAX_CHAR_DEVICES);
	assert(blk_device_count() == MAX_BLOCK_DEVICES);
	assert(char_publish(&chars[0]) == 0 && blk_publish(&disks[0]) == 0);
	for (uint32_t i = 0; i < MAX_DEVICES; i++) {
		assert(seen.items[i] == device_find(names[i]));
		assert(registered.items[i] == &drivers[i]);
		assert(bound_to(&drivers[i]).items[0] == seen.items[i]);
		if (i < MAX_CHAR_DEVICES) {
			assert(chars[i].device_id == device_id_make(i + 1, 0));
			assert(char_device_lookup(chars[i].device_id) ==
			       &chars[i]);
		} else {
			uint32_t j = i - MAX_CHAR_DEVICES;

			assert(disks[j].device_id == device_id_make(j + 1, 0));
			assert(blk_device_lookup(disks[j].device_id) ==
			       &disks[j]);
		}
	}
	puts("Capacity: independent limits and repeated registration at capacity passed");
}

/* One software driver provides both a control node and a data disk. */
static void check_namespaces(void)
{
	static const struct device_driver other = {.name = "other"};
	static const struct device_class duplicate = {.name = "char"};
	static uint8_t byte = 42;
	static struct device control_owner = {.name = "control",
					      .driver = &stream};
	static char_device_t control = {
		.owner = &control_owner,
		.private_data = &byte,
		.operations = &char_ops,
	};
	static struct device first_owner = {.name = "disk0", .driver = &other};
	static block_device_t first = {
		.owner = &first_owner,
		.sectors = 32,
		.sector_size = BLK_SECTOR_SIZE,
		.operations = &disk_ops,
	};
	static struct device second_owner = {.name = "control",
					     .driver = &stream};
	static block_device_t second = {
		.owner = &second_owner,
		.sectors = 32,
		.sector_size = BLK_SECTOR_SIZE,
		.operations = &disk_ops,
	};
	uint8_t data;

	assert(device_class_register(NULL) == DEVICE_ERR_INVALID);
	assert(!driver_register(&stream));
	assert(!driver_register(&other));
	assert(char_device_region_reserve(&stream, 0, 0, 1));
	assert(blk_device_region_reserve(&other, 0, 0, 1));
	assert(blk_device_region_reserve(&stream, 0, 0, 1));
	assert(char_publish(&control) == 0 && blk_publish(&first) == 0);
	assert(device_class_register(&char_class) == 0);
	assert(device_class_register(&duplicate) == DEVICE_ERR_EXISTS);
	assert(!device_count_by_class(&duplicate));
	assert(blk_publish(&second) < 0 && !second.device_id);
	assert(!second.owner->dev_class);
	assert(!blk_device_lookup(device_id_make(2, 0)));
	second.owner->name = "disk1";
	assert(blk_publish(&second) == 0);
	assert(control.device_id == first.device_id);
	assert(control.device_id == device_id_make(1, 0));
	assert(second.device_id == device_id_make(2, 0));
	assert(device_count_by_driver(&stream) == 2);
	assert(bound_to(&stream).items[0] == control.owner);
	assert(bound_to(&stream).items[1] == second.owner);
	assert(control.owner->dev_class == &char_class &&
	       second.owner->dev_class == &block_class);
	assert(char_device_lookup(first.device_id) == &control);
	assert(blk_device_lookup(control.device_id) == &first);
	assert(char_read_id(first.device_id, &data, 1) == 1 && data == byte);
	assert(!char_device_lookup(second.device_id));
	assert(!blk_device_lookup(UINT32_MAX));
	assert(!char_device_lookup(1) && !blk_device_lookup(1));
	puts("Independent namespaces: shared IDs, mixed driver and retry passed");
}

/* A driver can publish a model object without publishing any I/O. */
static void check_interfaces(void)
{
	static const struct device_class cls = {.name = "controller"};
	static struct device owner = {.name = "controller0",
				      .driver = &storage};
	static uint8_t bytes[] = {7, 23};
	static char_device_t control = {
		.owner = &owner,
		.name = "ctl0",
		.operations = &char_ops,
		.private_data = &bytes[0],
	};
	static char_device_t status = {
		.owner = &owner,
		.name = "status0",
		.operations = &char_ops,
		.private_data = &bytes[1],
	};
	static block_device_t data = {
		.owner = &owner,
		.name = "ctl0",
		.sector_size = BLK_SECTOR_SIZE,
		.sectors = 16,
		.operations = &disk_ops,
	};
	struct device copied_owner;
	char_device_t copy;
	uint8_t out;

	assert(char_register(&control) == CHAR_ERR_INVALID);
	assert(blk_register(&data) < 0 && !device_count());
	assert(!driver_register(&storage));
	assert(char_device_region_reserve(&storage, 0, 0, 2));
	assert(blk_device_region_reserve(&storage, 0, 0, 1));
	owner.dev_class = &cls;
	assert(!device_register(&owner) && device_registered(&owner));
	assert(!char_device_count() && !blk_device_count());
	assert(!char_device_find(owner.name) && !blk_device_find(owner.name));
	copied_owner = owner;
	assert(!device_registered(&copied_owner));
	control.owner = &copied_owner;
	assert(char_register(&control) == CHAR_ERR_INVALID);
	control.owner = &owner;
	assert(!char_register(&control));
	assert(blk_register(&data) < 0 && !data.device_id && !data.node.next);
	data.name = "data0";
	assert(!blk_register(&data) && !blk_register(&data));
	assert(!char_register(&status) && !char_register(&control));
	assert(control.device_id == data.device_id);
	assert(status.device_id == device_id_make(1, 1));
	assert(owner.dev_class == &cls && device_count_by_class(&cls) == 1);
	assert(device_count() == 1 && device_count_by_driver(&storage) == 1);
	assert(char_device_count() == 2 && blk_device_count() == 1);
	assert(char_device_get(0) == &control && char_device_get(1) == &status);
	assert(blk_device_get(0) == &data && !blk_device_get(1));
	assert(control.node.next == &status.node &&
	       status.node.prev == &control.node);
	assert(char_device_lookup(data.device_id) == &control);
	assert(blk_device_lookup(control.device_id) == &data);
	assert(char_read_id(control.device_id, &out, 1) == 1 && out == 7);
	assert(char_read_device(&status, &out, 1) == 1 && out == 23);
	copy = control;
	assert(char_register(&copy) == CHAR_ERR_INVALID);
	copy.device_id = 0;
	copy.name = "copy";
	assert(char_register(&copy) == CHAR_ERR_INVALID);
	assert(!char_device_find("copy") && !device_find("ctl0"));
	puts("Interfaces: one owner, distinct node names, linked registries and I/O passed");
}

static uint8_t byte = 23;
static struct device input_owner = {.name = "input0", .driver = &stream};
static char_device_t input = {
	.owner = &input_owner,
	.private_data = &byte,
	.operations = &char_ops,
};

static int input_probe(struct usb_device *device)
{
	assert(device->dev.state == DEVICE_PROBING);
	assert(!device->dev.driver && !device->dev.dev_class);
	assert(!input.owner->parent);
	input.owner->parent = &device->dev;
	return char_publish(&input);
}

static int platform_probes;
static int host_probe(struct platform_device *device)
{
	assert(device->dev.state == DEVICE_PROBING);
	platform_probes++;
	return 0;
}

static void check_buses(void)
{
	static const struct platform_driver host_driver = {
		.driver = {.name = "host", .bus = &platform_bus_type},
		.probe = host_probe,
	};
	static const struct usb_driver input_driver = {
		.driver = {.name = "input", .bus = &usb_bus_type},
		.vendor_id = 0x1234,
		.product_id = 0x5678,
		.probe = input_probe,
	};
	static struct platform_device host = {
		.dev = {.name = "host.0"},
		.compatible = "host",
	};
	static struct platform_device other = {
		.dev = {.name = "host.1"},
		.compatible = "input",
	};
	static struct usb_device usb = {
		.dev = {.name = "usb1-1", .parent = &host.dev},
		.vendor_id = 0x1234,
		.product_id = 0x5678,
	};
	static struct usb_device wrong = {
		.dev = {.name = "usb1-2", .parent = &host.dev},
		.vendor_id = 0x1234,
		.product_id = 0x5679,
	};
	static const struct bus_type unregistered = {.name = "missing"};
	static const struct device_driver invalid = {
		.name = "unknown-bus",
		.bus = &unregistered,
	};
	struct bus_type duplicate = platform_bus_type;
	uint8_t out;

	assert(bus_register(NULL) == DEVICE_ERR_INVALID);
	assert(device_register(NULL) == DEVICE_ERR_INVALID);
	assert(!bus_find("missing") && !device_class_find("missing"));
	/* Registration requires an existing bus and must leave the inputs reusable. */
	assert(platform_register_driver(&host_driver) == DEVICE_ERR_INVALID);
	assert(platform_register_device(&host) == DEVICE_ERR_INVALID);
	assert(usb_register_driver(&input_driver) == DEVICE_ERR_INVALID);
	assert(usb_register_device(&wrong) == DEVICE_ERR_INVALID);
	assert(!bus_find("platform") && !bus_find("usb"));
	assert(!host.dev.bus && !wrong.dev.bus);
	assert(!driver_count() && !device_count());

	assert(!platform_bus_init() && !platform_bus_init());
	assert(!usb_bus_init() && !usb_bus_init());
	assert(bus_find("platform") == &platform_bus_type);
	assert(bus_find("usb") == &usb_bus_type);
	assert(!platform_register_driver(&host_driver));
	assert(bus_register(&duplicate) == DEVICE_ERR_EXISTS);
	assert(driver_register(&invalid) == DEVICE_ERR_INVALID);
	assert(usb_register_device(&usb) == DEVICE_ERR_INVALID);
	struct device_snapshot seen = {0};
	assert(!device_count());
	assert(device_for_each_child(&host.dev, &seen, collect_device) == DEVICE_ERR_INVALID);
	assert(!platform_register_device(&host));
	assert(!platform_register_device(&host) && platform_probes == 1);
	assert(host.dev.driver == &host_driver.driver && !host.dev.dev_class);
	assert(!platform_register_device(&other));
	assert(!usb_register_device(&usb) && !usb_register_device(&wrong));
	assert(usb.dev.state == DEVICE_REGISTERED && !usb.dev.driver);
	assert(children_of(&host.dev).items[0] == &usb.dev);
	assert(children_of(&host.dev).items[1] == &wrong.dev);
	assert(!driver_register(&stream));
	assert(char_device_region_reserve(&stream, 0, 0, 1));
	assert(!usb_register_driver(&input_driver));
	assert(!usb_register_driver(&input_driver) &&
	       !usb_register_device(&usb));
	assert(usb.dev.state == DEVICE_ACTIVE &&
	       usb.dev.driver == &input_driver.driver);
	assert(!wrong.dev.driver && !other.dev.driver && !usb.dev.dev_class);
	assert(!device_count_by_class(NULL) && device_count() == 5);
	assert(device_count_by_driver(&input_driver.driver) == 1);
	assert(!usb.dev.dev_class && !char_device_find(usb.dev.name));
	assert(children_of(&usb.dev).items[0] == input.owner);
	assert(input.owner->dev_class == device_class_find("char"));
	assert(input.device_id == device_id_make(1, 0));
	assert(char_device_count() == 1 && !blk_device_count());
	assert(!char_device_find("usb1-1") && !blk_device_find("host.1"));
	assert(char_read_id(input.device_id, &out, 1) == 1 && out == byte);
	puts("Buses: driver-first, device-first, matching, hierarchy and typed I/O passed");
}

static int append_during_walk(struct device *dev, void *data)
{
	struct device_snapshot *seen = data;
	static struct device late = {.name = "late", .driver = &stream};

	if (!seen->count)
		assert(!device_register(&late));
	return collect_device(dev, seen);
}

static int stop_walk(struct device *dev, void *data)
{
	assert(!collect_device(dev, data));
	return -18;
}

static void check_walk(void)
{
	static const struct device_class cls = {.name = "controller"};
	static const struct device_class duplicate = {.name = "controller"};
	static struct platform_device first = {
		.dev = {.name = "first", .dev_class = &cls}, .compatible = "host",
	};
	static struct device second = {.name = "second", .driver = &stream};
	static struct device bad = {.name = "bad", .driver = &stream, .dev_class = &duplicate};
	static const struct platform_driver driver = {
		.driver = {.name = "host", .bus = &platform_bus_type},
		.probe = host_probe,
	};
	struct device_snapshot seen = {0};

	assert(!platform_bus_init() && !driver_register(&stream));
	assert(!platform_register_device(&first));
	assert(first.dev.state == DEVICE_REGISTERED && !first.dev.driver);
	assert(!device_register(&second) && !second.dev_class);
	assert(device_register(&bad) == DEVICE_ERR_EXISTS);
	assert(!bad.node.next && !bad.driver_node.next && bad.state == DEVICE_NEW);
	assert(!platform_register_driver(&driver) && platform_probes == 1);
	assert(first.dev.driver == &driver.driver && first.dev.dev_class == &cls);
	assert(!device_register(&first.dev) && device_count_by_class(&cls) == 1);
	assert(!class_for_each_device(&cls, &seen, collect_device));
	assert(seen.count == 1 && seen.items[0] == &first.dev);
	seen.count = 0;
	assert(!device_for_each(&seen, append_during_walk));
	assert(seen.count == 2 && device_count() == 3 && device_find("late"));
	assert(seen.items[0] == &first.dev && seen.items[1] == &second);
	seen.count = 0;
	assert(device_for_each(&seen, stop_walk) == -18 && seen.count == 1);
	puts("Walk: optional class, rollback, snapshot and early termination passed");
}

static int child_attempts;
static struct platform_device child = {
	.dev = {.name = "nested.child"}, .compatible = "nested",
};

static int nested_probe(struct platform_device *device)
{
	if (device == &child) {
		child_attempts++;
		return -19;
	}
	child.dev.parent = &device->dev;
	return platform_register_device(&child);
}

/* A failed child remains eligible for matching. The outer driver walk
 * must not retry it after the child's own registration probed it once. */
static void check_nested_probe(void)
{
	static struct platform_device parent = {
		.dev = {.name = "nested.parent"}, .compatible = "nested",
	};
	static const struct platform_driver driver = {
		.driver = {.name = "nested", .bus = &platform_bus_type},
		.probe = nested_probe,
	};

	assert(!platform_bus_init());
	assert(!platform_register_device(&parent));
	assert(!platform_register_driver(&driver));
	assert(parent.dev.state == DEVICE_ACTIVE && child_attempts == 1);
	assert(child.dev.state == DEVICE_REGISTERED && child.dev.probe_error == -19);
	assert(children_of(&parent.dev).items[0] == &child.dev);
	assert(device_count() == 2 && device_count_by_driver(&driver.driver) == 1);
	puts("Nested probe: child registered and attempted exactly once");
}

static void check_bus_capacity(void)
{
	static struct platform_device devices[MAX_BUS_DEVICES + 1];
	static struct platform_driver drivers[MAX_BUS_DRIVERS + 1];
	static char names[MAX_BUS_DEVICES + 1][16];

	assert(!platform_bus_init());
	for (uint32_t i = 0; i <= MAX_BUS_DEVICES; i++) {
		snprintf(names[i], sizeof(names[i]), "board%u", i);
		devices[i].dev.name = names[i];
		devices[i].compatible = "unused";
		assert(platform_register_device(&devices[i]) ==
		       (i < MAX_BUS_DEVICES ? 0 : DEVICE_ERR_NO_SPACE));
	}
	for (uint32_t i = 0; i <= MAX_BUS_DRIVERS; i++) {
		drivers[i].driver.name = names[i];
		drivers[i].driver.bus = &platform_bus_type;
		drivers[i].probe = host_probe;
		assert(platform_register_driver(&drivers[i]) ==
		       (i < MAX_BUS_DRIVERS ? 0 : DEVICE_ERR_NO_SPACE));
	}
	assert(!platform_register_device(&devices[0]));
	assert(!platform_register_driver(&drivers[0]));
	assert(!driver_register(&stream));
	assert(char_device_region_reserve(&stream, 0, 0, 1));
	assert(!char_publish(&input) &&
	       input.device_id == device_id_make(1, 0));
	assert(driver_count() == MAX_BUS_DRIVERS + 1);
	assert(device_count() == MAX_BUS_DEVICES + 1 && !platform_probes);
	puts("Bus capacity: full hardware tables leave numbered slots available");
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	assert(!char_device_region_reserve(&stream, 0, 0, 1));
	assert(!blk_device_region_reserve(&storage, 0, 0, 1));
	assert(!char_registry_init());
	assert(!blk_registry_init());
	if (!strcmp(argv[1], "walk"))
		check_walk();
	else if (!strcmp(argv[1], "nested"))
		check_nested_probe();
	else if (!strcmp(argv[1], "explicit"))
		check_explicit_registration();
	else if (!strcmp(argv[1], "drivers"))
		check_drivers();
	else if (!strcmp(argv[1], "registry"))
		check_driver_registry();
	else if (!strcmp(argv[1], "regions"))
		check_regions();
	else if (!strcmp(argv[1], "region_capacity"))
		check_region_capacity();
	else if (!strcmp(argv[1], "partition_region"))
		check_partition_region();
	else if (!strcmp(argv[1], "char_io"))
		check_character_io();
	else if (!strcmp(argv[1], "partitions"))
		check_partitions();
	else if (!strcmp(argv[1], "partition_capacity"))
		check_partition_capacity();
	else if (!strcmp(argv[1], "capacity"))
		check_capacity();
	else if (!strcmp(argv[1], "namespaces"))
		check_namespaces();
	else if (!strcmp(argv[1], "interfaces"))
		check_interfaces();
	else if (!strcmp(argv[1], "buses"))
		check_buses();
	else if (!strcmp(argv[1], "bus_capacity"))
		check_bus_capacity();
	else
		return 2;
	return 0;
}

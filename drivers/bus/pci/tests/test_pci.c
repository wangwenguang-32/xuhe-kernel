/* Real enumeration, binding and block registration with simulated config I/O. */
#include "../../../core/tests/collect.h"
#include <assert.h>
#include <pci.h>
#include <block_device.h>
#include <char_device.h>
#include <drivers.h>
#include <platform.h>
#include <usb_bus.h>
#include <keyboard.h>
#include <ahci.h>
#include <tty.h>

static const struct function {
	pci_address address;
	uint32_t identity;
	uint32_t revision_class;
	uint8_t header;
} hardware[] = {
	{{0, 2, 0},  0x100e8086, 0x02000001, 0},
	{{0, 31, 0}, 0x29188086, 0x06010001, 0x80},
	{{0, 31, 2}, 0x29228086, 0x01060102, 0},
	{{1, 5, 0},  0x12341234, 0x01060001, 0},
	{{1, 6, 0},  0x99991234, 0x01060101, 0},
};

static uint32_t config_reads;
static int booting, tty_ready, keyboard_probes;

static const struct function *find(pci_address *address)
{
	for (uint32_t i = 0; i < ARRAY_SIZE(hardware); i++) {
		const pci_address *a = &hardware[i].address;

		if (a->bus == address->bus && a->device == address->device &&
		    a->function == address->function)
			return &hardware[i];
	}
	return 0;
}

uint32_t pci_read32(pci_address *address, uint8_t offset)
{
	const struct function *func = find(address);

	if (booting && !config_reads)
		assert(char_device_find("tty0") && char_device_find("full"));
	config_reads++;
	assert(offset == 0 || offset == 8);
	if (!func)
		return 0xffffffffU;
	return offset ? func->revision_class : func->identity;
}

uint32_t pci_read8(pci_address *address, uint8_t offset)
{
	config_reads++;
	assert(offset == 0x0e && find(address));
	return find(address)->header;
}

static int read_disk(block_device_t *dev, uint64_t lba, uint32_t n, void *buf)
{
	(void)dev;
	(void)lba;
	(void)n;
	(void)buf;
	assert(0);
	return -1;
}

static int write_disk(block_device_t *dev, uint64_t lba, uint32_t n,
		      const void *buf)
{
	return read_disk(dev, lba, n, (void *)buf);
}

static const struct device_driver storage = {.name = "sata"};
static const block_operations_t ops = {.read = read_disk, .write = write_disk};
static struct device disk_owner = {.name = "sda", .driver = &storage};
static block_device_t disk = {
	.owner = &disk_owner,
	.sector_size = BLK_SECTOR_SIZE, .sectors = 32, .operations = &ops,
};
static struct device part_owner = {.name = "sda1"};
static block_device_t part = {
	.owner = &part_owner, .parent = &disk, .start_lba = 1,
	.sector_size = BLK_SECTOR_SIZE, .sectors = 8, .operations = &ops,
};
static int attempts, enumerated_first;

static int probe(struct pci_device *device)
{
	assert(device->dev.state == DEVICE_PROBING && !device->dev.driver);
	assert(device_find(device->dev.name) == &device->dev);
	if (!enumerated_first)
		assert(pci_get_device(pci_get_device_count() - 1) == device);
	if (++attempts == 1) {
		assert(device->address.bus == 0 && device->address.device == 31);
		assert(device->address.function == 2 && device->revision == 2);
		disk.owner->parent = &device->dev;
		return blk_publish(&disk);
	}
	assert(device->address.bus == 1 && device->address.device == 6);
	return -18;
}

static int fallback(struct pci_device *device)
{
	assert(device->vendor_id == 0x1234 && device->device_id == 0x9999);
	return 0;
}

static const struct pci_device_id ids[] = {
	{PCI_ANY_ID, PCI_ANY_ID, PCI_CLASS_AHCI, 0xffffff},
	{PCI_ANY_ID, PCI_ANY_ID, PCI_CLASS_AHCI, 0xffffff},
};
static const struct pci_driver controller = {
	.driver = {.name = "controller", .bus = &pci_bus_type},
	.ids = ids, .id_count = ARRAY_SIZE(ids), .probe = probe,
};
static const struct pci_device_id other_ids[] = {
	{0x8086, 0x9999, 0x010600, 0xffff00},
	{0x1234, 0x9999, 0x010600, 0xffff00},
};
static const struct pci_driver other = {
	.driver = {.name = "other", .bus = &pci_bus_type},
	.ids = other_ids, .id_count = ARRAY_SIZE(other_ids), .probe = fallback,
};

/* Exercise the real boot sequence without accessing the keyboard or disk. */
static int keyboard_probe(struct platform_device *device)
{
	assert(device->dev.state == DEVICE_PROBING);
	keyboard_probes++;
	return 0;
}

int keyboard_register_driver(void)
{
	static const struct platform_driver keyboard = {
		.driver = {.name = "i8042-keyboard", .bus = &platform_bus_type},
		.probe = keyboard_probe,
	};

	assert(bus_registered(&platform_bus_type));
	assert(bus_registered(&pci_bus_type) && bus_registered(&usb_bus_type));
	assert(!driver_find("controller") && !config_reads);
	return platform_register_driver(&keyboard);
}

int ahci_register_driver(void)
{
	assert(driver_find("i8042-keyboard") && !config_reads);
	assert(blk_device_region_reserve(&storage, 0, 0, 2));
	assert(!driver_register(&storage));
	return pci_register_driver(&controller);
}

void tty_init(void)
{
	assert(driver_find("controller") == &controller.driver && !config_reads);
	assert(driver_find("tty") && driver_find("mem"));
	assert(!device_count() && !char_device_count() && !blk_device_count());
	tty_ready = 1;
}

tty_t *tty_get(uint32_t index)
{
	static tty_t terminals[TTY_COUNT];

	return tty_ready && index < TTY_COUNT ? &terminals[index] : 0;
}

tty_t *tty_active(void)
{
	return tty_get(0);
}

int32_t tty_read(tty_t *tty, void *buffer, uint32_t count)
{
	(void)tty;
	(void)buffer;
	(void)count;
	assert(0);
	return -1;
}

int32_t tty_write(tty_t *tty, const void *buffer, uint32_t count)
{
	(void)tty;
	(void)buffer;
	(void)count;
	assert(0);
	return -1;
}

static void check_boot(void)
{
	booting = 1;
	assert(!drivers_init());
	assert(device_count_by_driver(driver_find("tty")) == TTY_COUNT + 1);
	assert(char_device_find("tty1")->device_id == device_id_make(1, 0));
	assert(char_device_find("tty0")->device_id == device_id_make(1, TTY_COUNT));
	assert(char_device_find("full")->device_id == device_id_make(2, 2));
	assert(disk.device_id == device_id_make(1, 0));
	assert(device_count_by_driver(driver_find("mem")) == 3);
	assert(device_count_by_driver(&storage) == 1);
	assert(attempts == 2 && pci_get_device_count() == ARRAY_SIZE(hardware));
	assert(!keyboard_probes && !device_find("i8042-keyboard.0"));
	assert(!platform_devices_init() && keyboard_probes == 1);
}

int main(int argc, char **argv)
{
	const struct pci_device *first, *second;
	uint32_t reads;

	if (argc == 2 && streq(argv[1], "--boot")) {
		check_boot();
		return 0;
	}
	if (argc == 2 && streq(argv[1], "--driver-full")) {
		/* Only the disk and TTY drivers fit. Stop before publishing a TTY. */
		static struct device_driver reserved[MAX_DEVICE_DRIVERS - 2];

		for (uint32_t i = 0; i < ARRAY_SIZE(reserved); i++) {
			reserved[i].name = "reserved";
			assert(!driver_register(&reserved[i]));
		}
		assert(drivers_init() == DEVICE_ERR_NO_SPACE);
		assert(driver_find("tty") && !driver_find("mem"));
		/* The failed mem driver must have released its tentative major. */
		assert(char_device_region_reserve(&reserved[0], 0, 0, 1) ==
		       device_id_make(2, 0));
		assert(!tty_ready && !config_reads && !device_count());
		return 0;
	}
	if (argc == 2 && streq(argv[1], "--bus-conflict")) {
		static struct bus_type conflict;

		conflict = pci_bus_type;
		assert(!bus_register(&conflict));
		assert(drivers_init() == DEVICE_ERR_EXISTS);
		assert(!driver_count() && !tty_ready && !config_reads);
		return 0;
	}

	assert(!blk_registry_init());
	/* An early call must not scan, register the bus or consume the one scan. */
	assert(pci_register_driver(&controller) == DEVICE_ERR_INVALID);
	assert(pci_scan_devices() == DEVICE_ERR_INVALID);
	assert(!bus_find("pci") && !driver_count() && !device_count());
	assert(!pci_bus_init() && !pci_bus_init());
	assert(bus_find("pci") == &pci_bus_type);
	assert(!config_reads && !pci_get_device_count());

	enumerated_first = argc == 2 && streq(argv[1], "--scan-first");
	if (enumerated_first) {
		assert(!pci_scan_devices() && !attempts && !driver_count());
		assert(pci_get_device_count() == ARRAY_SIZE(hardware));
		assert(pci_get_device(2)->dev.state == DEVICE_REGISTERED);
	}
	assert(pci_register_driver(0) == DEVICE_ERR_INVALID);
	/* Register child ownership before the controller can probe synchronously. */
	assert(blk_device_region_reserve(&storage, 0, 0, 2));
	assert(!driver_register(&storage));
	assert(!pci_register_driver(&controller));
	assert(!pci_register_driver(&controller));
	assert(driver_count() == 2);
	if (!enumerated_first)
		assert(!config_reads && !pci_get_device_count());
	assert(!pci_scan_devices() && pci_get_device_count() == ARRAY_SIZE(hardware));
	reads = config_reads;
	assert(reads && !pci_get_device(5) && !pci_scan_devices());
	assert(config_reads == reads && attempts == 2);
	first = pci_get_device(2);
	second = pci_get_device(4);
	assert(first->dev.driver == &controller.driver);
	assert(first->dev.state == DEVICE_ACTIVE && !first->dev.probe_error);
	assert(device_find("0000:00:1f.2") == &first->dev);
	assert(first->device_id == 0x2922 && !first->dev.dev_class);
	assert(!blk_device_find(first->dev.name));
	assert(!pci_get_device(3)->dev.driver && !pci_get_device(3)->dev.probe_error);
	assert(!second->dev.driver && second->dev.probe_error == -18);
	assert(second->dev.state == DEVICE_REGISTERED);
	assert(device_count_by_driver(&controller.driver) == 1);
	struct device_snapshot seen = {0};
	assert(!driver_for_each_device(&controller.driver, &seen, collect_device));
	assert(seen.count == 1 && seen.items[0] == &first->dev);
	seen.count = 0;
	assert(!device_for_each_child(&first->dev, &seen, collect_device));
	assert(seen.count == 1 && seen.items[0] == disk.owner);
	assert(!blk_publish(&part) && part.owner->parent == disk.owner);
	seen.count = 0;
	assert(!device_for_each_child(disk.owner, &seen, collect_device));
	assert(seen.count == 1 && seen.items[0] == part.owner);
	assert(disk.device_id == device_id_make(1, 0));
	assert(part.device_id == device_id_make(1, 1));
	assert(blk_device_lookup(part.device_id) == &part);
	assert(blk_device_count() == 2 && device_count() == 7);
	assert(!pci_register_driver(&controller) && attempts == 2);
	assert(!pci_register_driver(&other));
	assert(second->dev.driver == &other.driver && !second->dev.probe_error);
	assert(first->dev.driver == &controller.driver && attempts == 2);
	assert(!pci_get_device(3)->dev.driver && driver_count() == 3);
	return 0;
}

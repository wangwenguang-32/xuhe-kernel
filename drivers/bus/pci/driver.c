#include <pci.h>
#include <printf.h>

#define MAX_PCI_DEVICES 256U
#define MAX_PCI_DRIVERS 16U

static struct pci_device devices[MAX_PCI_DEVICES];
static const struct pci_driver *drivers[MAX_PCI_DRIVERS];
static uint32_t device_count, driver_count;
/* 0: not scanned, 1: scanning/failed, 2: complete. */
static uint32_t state;

static int matches(const struct pci_device *device,
		   const struct pci_device_id *id)
{
	uint32_t class = ((uint32_t)device->class_code << 16) |
			 ((uint32_t)device->subclass << 8) |
			 device->programming_interface;

	return (id->vendor_id == PCI_ANY_ID || id->vendor_id == device->vendor_id) &&
	       (id->device_id == PCI_ANY_ID || id->device_id == device->device_id) &&
	       !((class ^ id->class_code) & id->class_mask);
}

int pci_register_driver(const struct pci_driver *driver)
{
	uint32_t i;

	if (!driver || !driver->name || !*driver->name || !driver->probe ||
	    !driver->ids || !driver->id_count)
		return -1;
	for (i = 0; i < driver_count; i++) {
		if (drivers[i] == driver)
			return 0;
	}
	if (state || driver_count == MAX_PCI_DRIVERS)
		return -1;
	drivers[driver_count++] = driver;
	return 0;
}

static void bind_device(struct pci_device *device)
{
	uint32_t i, j;
	int error;

	for (i = 0; i < driver_count; i++) {
		const struct pci_driver *driver = drivers[i];

		for (j = 0; j < driver->id_count; j++) {
			if (!matches(device, &driver->ids[j]))
				continue;
			error = driver->probe(device);
			device->probe_error = error;
			if (!error) {
				device->driver = driver;
				return;
			}
			printf("[pci] %u:%u.%u driver %s probe failed: %d\n",
			       device->address.bus, device->address.device,
			       device->address.function, driver->name, error);
			/* Try the next driver, not duplicate IDs from this driver. */
			break;
		}
	}
}

static int discover_function(PCIAddress *address)
{
	struct pci_device *device;
	uint32_t identity = PCI_Read32(address, 0), class;

	if ((identity & 0xffffU) == 0xffffU)
		return 0;
	if (device_count == MAX_PCI_DEVICES)
		return -1;
	device = &devices[device_count++];
	device->address = *address;
	device->vendor_id = identity & 0xffffU;
	device->device_id = identity >> 16;
	class = PCI_Read32(address, 8);
	device->revision = class & 0xff;
	device->programming_interface = (class >> 8) & 0xff;
	device->subclass = (class >> 16) & 0xff;
	device->class_code = class >> 24;
	device->header_type = PCI_Read8(address, 0x0e);
	bind_device(device);
	if (device->class_code == 1) {
		printf("[pci] storage %u:%u.%u id=%x:%x class=%x:%x:%x driver=%s\n",
		       device->address.bus, device->address.device,
		       device->address.function, device->vendor_id,
		       device->device_id, device->class_code, device->subclass,
		       device->programming_interface,
		       device->driver ? device->driver->name : "unbound");
	}
	return 0;
}

int pci_init(void)
{
	uint32_t bus, slot, function, functions;
	PCIAddress address;

	if (state)
		return state == 2 ? 0 : -1;
	state = 1;
	for (bus = 0; bus < PCI_MAX_BUS; bus++) {
		for (slot = 0; slot < 32; slot++) {
			address.bus = bus;
			address.device = slot;
			address.function = 0;
			if ((PCI_Read32(&address, 0) & 0xffffU) == 0xffffU)
				continue;
			functions = PCI_Read8(&address, 0x0e) & 0x80 ? 8 : 1;
			for (function = 0; function < functions; function++) {
				address.function = function;
				if (discover_function(&address))
					return -1;
			}
		}
	}
	state = 2;
	printf("[pci] %u devices enumerated\n", device_count);
	return 0;
}

uint32_t pci_get_device_count(void)
{
	return device_count;
}

const struct pci_device *pci_get_device(uint32_t index)
{
	return index < device_count ? &devices[index] : 0;
}

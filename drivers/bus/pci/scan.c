#include <pci.h>
#include <printf.h>

#define MAX_PCI_DEVICES 256U

static struct pci_device devices[MAX_PCI_DEVICES];
static char names[MAX_PCI_DEVICES][sizeof("0000:00:00.0")];
static uint32_t pci_total;

/* Published functions are permanent. Never restart a partial scan. */
static enum { SCAN_PENDING, SCAN_STARTED, SCAN_COMPLETE } scan_state;

/* Segment zero is the only segment addressable by this config backend. */
static void format_address(char *name, const pci_address *addr)
{
	static const char hex[] = "0123456789abcdef";

	name[0] = name[1] = name[2] = name[3] = '0';
	name[4] = ':';
	name[5] = hex[addr->bus >> 4];
	name[6] = hex[addr->bus & 15];
	name[7] = ':';
	name[8] = hex[addr->device >> 4];
	name[9] = hex[addr->device & 15];
	name[10] = '.';
	name[11] = hex[addr->function];
	name[12] = 0;
}

static int discover_function(pci_address *address)
{
	struct pci_device *device;
	uint32_t identity = pci_read32(address, 0), class;

	if ((identity & 0xffffU) == 0xffffU)
		return 0;
	if (pci_total == MAX_PCI_DEVICES)
		return -1;
	device = &devices[pci_total];
	format_address(names[pci_total], address);
	device->dev.name = names[pci_total];
	device->dev.bus = &pci_bus_type;
	device->address = *address;
	device->vendor_id = identity & 0xffffU;
	device->device_id = identity >> 16;
	class = pci_read32(address, 8);
	device->revision = class & 0xff;
	device->programming_interface = (class >> 8) & 0xff;
	device->subclass = (class >> 16) & 0xff;
	device->class_code = class >> 24;
	device->header_type = pci_read8(address, 0x0e);
	/* Make this function visible through pci_get_device() during its probe. */
	pci_total++;
	if (bus_register_device(&device->dev)) {
		pci_total--;
		return -1;
	}
	if (device->class_code == 1) {
		printf("[pci] storage %u:%u.%u id=%x:%x class=%x:%x:%x driver=%s\n",
		       device->address.bus, device->address.device,
		       device->address.function, device->vendor_id,
		       device->device_id, device->class_code, device->subclass,
		       device->programming_interface,
		       device->dev.driver ? device->dev.driver->name : "unbound");
	}
	return 0;
}

int pci_scan_devices(void)
{
	uint32_t bus, slot, function, functions;
	pci_address address;

	if (!bus_registered(&pci_bus_type))
		return DEVICE_ERR_INVALID;
	if (scan_state != SCAN_PENDING)
		return scan_state == SCAN_COMPLETE ? 0 : -1;

	scan_state = SCAN_STARTED;
	for (bus = 0; bus < PCI_MAX_BUS; bus++) {
		for (slot = 0; slot < 32; slot++) {
			address.bus = bus;
			address.device = slot;
			address.function = 0;
			if ((pci_read32(&address, 0) & 0xffffU) == 0xffffU)
				continue;
			functions = pci_read8(&address, 0x0e) & 0x80 ? 8 : 1;
			for (function = 0; function < functions; function++) {
				address.function = function;
				if (discover_function(&address))
					return -1;
			}
		}
	}
	scan_state = SCAN_COMPLETE;
	printf("[pci] %u devices enumerated\n", pci_total);
	return 0;
}

uint32_t pci_get_device_count(void)
{
	return pci_total;
}

const struct pci_device *pci_get_device(uint32_t index)
{
	return index < pci_total ? &devices[index] : 0;
}

/* The legacy iterator reads raw BDFs without publishing devices. */
bool pci_scan_device(pci_scan_state *state)
{
	pci_address current;
	uint32_t identity;

	if (!state)
		return false;
	while (state->nextAddr.device < 32) {
		current = state->nextAddr;
		if (++state->nextAddr.function == 8) {
			state->nextAddr.function = 0;
			if (++state->nextAddr.device == 32 &&
			    (uint32_t)state->nextAddr.bus + 1 < PCI_MAX_BUS) {
				state->nextAddr.device = 0;
				state->nextAddr.bus++;
			}
		}
		identity = pci_read32(&current, 0);
		if ((identity & 0xffffU) == 0xffffU)
			continue;
		state->addr = current;
		state->vendorId = identity & 0xffffU;
		state->deviceId = identity >> 16;
		return true;
	}
	return false;
}

bool pci_find_device(uint16_t vendor, uint16_t device, pci_address *address)
{
	pci_scan_state state = {0};

	if (!address)
		return false;
	while (pci_scan_device(&state)) {
		if (state.vendorId == vendor && state.deviceId == device) {
			*address = state.addr;
			return true;
		}
	}
	return false;
}

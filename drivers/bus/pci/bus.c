#include <pci.h>
#include <container_of.h>
#include <printf.h>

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

static int pci_match(const struct device *dev, const struct device_driver *drv)
{
	const struct pci_device *device = container_of(dev, struct pci_device, dev);
	const struct pci_driver *driver = container_of(drv, struct pci_driver, driver);

	for (uint32_t i = 0; i < driver->id_count; i++)
		if (matches(device, &driver->ids[i]))
			return 1;
	return 0;
}

static int pci_probe(struct device *dev, const struct device_driver *drv)
{
	struct pci_device *device = container_of(dev, struct pci_device, dev);
	const struct pci_driver *driver = container_of(drv, struct pci_driver, driver);
	int error = driver->probe(device);

	if (error)
		printf("[pci] %s driver %s probe failed: %d\n",
		       dev->name, drv->name, error);
	return error;
}

const struct bus_type pci_bus_type = {
	.name = "pci",
	.match = pci_match,
	.probe = pci_probe,
};

int pci_bus_init(void)
{
	return bus_register(&pci_bus_type);
}

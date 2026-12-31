#include <pci.h>

int pci_register_driver(const struct pci_driver *driver)
{
	if (!driver || driver->driver.bus != &pci_bus_type ||
	    !driver->probe || !driver->ids || !driver->id_count)
		return DEVICE_ERR_INVALID;
	return driver_register(&driver->driver);
}

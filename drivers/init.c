#include <drivers.h>
#include <pci.h>
#include <ahci.h>

int drivers_init(void)
{
	int error = ahci_register_driver();

	if (error)
		return error;
	return pci_init();
}

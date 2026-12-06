#include <drivers.h>
#include <pci.h>
#include <ahci.h>
#include <tty.h>
#include <printf.h>

int drivers_init(void)
{
	int error;

	tty_init();
	error = tty_register_device();
	if (error) {
		printf("[drivers] TTY registration failed: %d\n", error);
		return error;
	}
	printf("[tty] tty1..tty6 ready; Alt+F1..F6 switches terminals.\n");
	error = ahci_register_driver();

	if (error)
		return error;
	return pci_init();
}

#include <drivers.h>
#include <char_device.h>
#include <block_device.h>
#include <pci.h>
#include <platform.h>
#include <usb_bus.h>
#include <keyboard.h>
#include <ahci.h>
#include <tty.h>
#include <memdev.h>
#include <printf.h>

static int device_registries_init(void)
{
	int error = char_registry_init();

	if (error)
		return error;
	return blk_registry_init();
}

static int buses_init(void)
{
	int error;

	error = platform_bus_init();
	if (error)
		return error;
	error = pci_bus_init();
	if (error)
		return error;
	return usb_bus_init();
}

static int builtin_drivers_init(void)
{
	int error;

	error = keyboard_register_driver();
	if (error)
		return error;
	error = ahci_register_driver();
	if (error)
		return error;
	error = tty_register_driver();
	if (error)
		return error;
	return memdev_register_driver();
}

static int character_devices_init(void)
{
	int error;

	tty_init();
	error = tty_register_device();
	if (error) {
		printf("[drivers] TTY registration failed: %d\n", error);
		return error;
	}
	printf("[tty] tty1..tty6 ready; Alt+F1..F6 switches terminals.\n");
	error = memdev_register();
	if (error) {
		printf("[drivers] null/zero/full registration failed: %d\n",
		       error);
		return error;
	}
	return 0;
}

int drivers_init(void)
{
	int error;

	error = device_registries_init();
	if (error)
		return error;
	error = buses_init();
	if (error)
		return error;
	error = builtin_drivers_init();
	if (error)
		return error;
	error = character_devices_init();
	if (error)
		return error;
	return pci_scan_devices();
}

/* Publishing this device can unmask IRQ1. Wait until the IOAPIC is ready. */
int platform_devices_init(void)
{
	static struct platform_device keyboard = {
		.dev = {.name = "i8042-keyboard.0"},
		.compatible = "i8042-keyboard",
	};
	int error = platform_register_device(&keyboard);

	if (error)
		return error;
	if (keyboard.dev.state != DEVICE_ACTIVE)
		return keyboard.dev.probe_error ? keyboard.dev.probe_error : -1;
	return 0;
}

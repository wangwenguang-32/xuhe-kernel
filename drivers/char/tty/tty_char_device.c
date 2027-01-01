#include <char_device.h>
#include <device.h>
#include <tty.h>
#include <irqflags.h>

/* A NULL private pointer denotes tty0, resolved once per read/write call. */
static tty_t *resolve_terminal(char_device_t *device)
{
	return device->private_data ? device->private_data : tty_active();
}

static int32_t terminal_read(char_device_t *device, void *buffer, uint32_t count)
{
	uint32_t flags = local_irq_save();
	tty_t *terminal = resolve_terminal(device);
	int32_t result = terminal ? tty_read(terminal, buffer, count) :
				   CHAR_ERR_NO_DEVICE;

	local_irq_restore(flags);
	return result;
}

static int32_t terminal_write(char_device_t *device, const void *buffer,
			      uint32_t count)
{
	uint32_t flags = local_irq_save();
	tty_t *terminal = resolve_terminal(device);
	int32_t result = terminal ? tty_write(terminal, buffer, count) :
				   CHAR_ERR_NO_DEVICE;

	local_irq_restore(flags);
	return result;
}

static const struct device_driver tty_driver = {
	.name = "tty",
	.description = "Virtual terminal driver",
};
static const char_operations_t operations = {
	.read = terminal_read,
	.write = terminal_write,
};
struct tty_device {
	struct device dev;
	char_device_t cdev;
	char name[5];
};

static struct tty_device devices[TTY_COUNT];
static struct tty_device active_device;

int tty_register_driver(void)
{
	int error;

	if (driver_registered(&tty_driver))
		return 0;
	if (!char_device_region_reserve(&tty_driver, 0, 0, TTY_COUNT + 1U))
		return DEVICE_ERR_NO_SPACE;

	error = driver_register(&tty_driver);
	if (error)
		char_device_region_release(&tty_driver);
	return error;
}

int tty_register_device(void)
{
	int error;

	if (!tty_get(0))
		return CHAR_ERR_NO_DEVICE;
	for (uint32_t i = 0; i < TTY_COUNT; i++) {
		struct tty_device *tty = &devices[i];

		tty->name[0] = 't';
		tty->name[1] = 't';
		tty->name[2] = 'y';
		tty->name[3] = '1' + i;
		tty->name[4] = 0;
		tty->dev.name = tty->name;
		tty->dev.driver = &tty_driver;
		tty->cdev.owner = &tty->dev;
		tty->cdev.operations = &operations;
		tty->cdev.private_data = tty_get(i);
		error = char_publish(&tty->cdev);
		if (error)
			return error;
	}
	active_device.dev.name = "tty0";
	active_device.dev.driver = &tty_driver;
	active_device.cdev.owner = &active_device.dev;
	active_device.cdev.operations = &operations;
	return char_publish(&active_device.cdev);
}

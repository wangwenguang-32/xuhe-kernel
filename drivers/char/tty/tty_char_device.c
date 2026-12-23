#include <char_device.h>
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

static const char_operations_t operations = {
	.read = terminal_read,
	.write = terminal_write,
};
static char_device_t devices[TTY_COUNT];
static char names[TTY_COUNT][5];
static char_device_t active_device;

int tty_register_device(void)
{
	uint32_t i;
	int error;

	if (!tty_get(0))
		return CHAR_ERR_NO_DEVICE;
	for (i = 0; i < TTY_COUNT; i++) {
		names[i][0] = 't';
		names[i][1] = 't';
		names[i][2] = 'y';
		names[i][3] = '1' + i;
		names[i][4] = 0;
		devices[i].name = names[i];
		devices[i].operations = &operations;
		devices[i].private_data = tty_get(i);
		error = char_register(&devices[i]);
		if (error)
			return error;
	}
	active_device.name = "tty0";
	active_device.operations = &operations;
	error = char_register(&active_device);
	return error;
}

#include <char_device.h>
#include <tty.h>
#include <mm_lock.h>

static int32_t terminal_read(char_device_t *device, void *buffer,
			     uint32_t count)
{
	tty_t *terminal = device->private_data;
	uint32_t flags = mm_irq_save(), copied = 0;
	int8_t c;
	int canonical = L_ICANON(terminal);
	if (EMPTY(&terminal->read) || (canonical && !terminal->read.data)) {
		mm_irq_restore(flags);
		return CHAR_ERR_AGAIN;
	}
	while (copied < count && !dequeue_head(&terminal->read, &c)) {
		((uint8_t *)buffer)[copied++] = (uint8_t)c;
		if (canonical && c == '\n')
			break;
	}
	mm_irq_restore(flags);
	return copied;
}
static int32_t terminal_write(char_device_t *device, const void *buffer,
			      uint32_t count)
{
	tty_t *terminal = device->private_data;
	uint32_t copied = 0;
	if (!terminal->operation.write)
		return CHAR_ERR_UNSUPPORTED;
	while (copied < count) {
		uint32_t flags = mm_irq_save();
		if (enqueue_tail(&terminal->write,
				 ((const int8_t *)buffer)[copied])) {
			terminal->operation.write(terminal);
			if (enqueue_tail(&terminal->write,
					 ((const int8_t *)buffer)[copied])) {
				mm_irq_restore(flags);
				return copied ? (int32_t)copied
					      : CHAR_ERR_AGAIN;
			}
		}
		copied++;
		terminal->operation.write(terminal);
		mm_irq_restore(flags);
	}
	return copied;
}
static const char_operations_t operations = {terminal_read, terminal_write};
static char_device_t terminal_device;
int tty_register_device(void)
{
	terminal_device.device_id = device_id_make(CHAR_MAJOR_TTY, 0);
	terminal_device.name = "tty0";
	terminal_device.operations = &operations;
	terminal_device.private_data = &tty;
	return char_register(&terminal_device);
}

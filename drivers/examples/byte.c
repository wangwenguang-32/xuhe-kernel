#include <char_device.h>
#include <device.h>
#include "examples.h"

/* 每个设备保存一个字节。第一次写入前读到 0。 */
struct byte_state {
	uint8_t value;
};

static int32_t byte_read(char_device_t *device, void *buffer, uint32_t count)
{
	const struct byte_state *state = device->private_data;
	uint8_t *dst = buffer;

	if (!count)
		return 0;
	dst[0] = state->value;
	return 1;
}

static int32_t byte_write(char_device_t *device, const void *buffer,
			  uint32_t count)
{
	struct byte_state *state = device->private_data;
	const uint8_t *src = buffer;

	if (!count)
		return 0;
	state->value = src[0];
	return 1;
}

static const struct device_driver byte_driver = {
	.name = "byte",
	.description = "Single-byte devices",
};

static const char_operations_t byte_ops = {
	.read = byte_read,
	.write = byte_write,
};

/* 两个实例共用驱动描述和操作表，各自持有独立状态。 */
static struct byte_device {
	struct device dev;
	char_device_t cdev;
	struct byte_state state;
} devices[] = {
	{.dev = {.name = "byte0", .driver = &byte_driver}},
	{.dev = {.name = "byte1", .driver = &byte_driver}},
};

int byte_register_driver(void)
{
	return driver_register(&byte_driver);
}

int byte_register_devices(void)
{
	for (uint32_t i = 0; i < sizeof(devices) / sizeof(devices[0]); i++) {
		struct byte_device *byte = &devices[i];
		int error;

		byte->cdev.owner = &byte->dev;
		byte->cdev.private_data = &byte->state;
		byte->cdev.operations = &byte_ops;
		error = char_publish(&byte->cdev);
		if (error)
			return error;
	}
	return 0;
}

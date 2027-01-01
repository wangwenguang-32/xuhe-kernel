#include <common.h>
#include <char_device.h>
#include <device.h>
#include <memdev.h>

/*
 * VFS 和字符设备入口都保证 count 不超过 INT32_MAX。
 * 驱动返回传输字节数或 CHAR_ERR_*，由 DevFS 转换错误码。
 */
static int32_t null_read(char_device_t *device, void *buffer, uint32_t count)
{
	(void)device;
	(void)buffer;
	(void)count;
	return 0;
}

static int32_t discard_write(char_device_t *device, const void *buffer,
			     uint32_t count)
{
	(void)device;
	(void)buffer;
	return (int32_t)count;
}

static int32_t zero_read(char_device_t *device, void *buffer, uint32_t count)
{
	uint8_t *data = buffer;

	(void)device;
	if (!count)
		return 0;
	if (!data)
		return CHAR_ERR_INVALID;

	for (uint32_t i = 0; i < count; i++)
		data[i] = 0;
	return (int32_t)count;
}

static int32_t full_write(char_device_t *device, const void *buffer,
			  uint32_t count)
{
	(void)device;
	(void)buffer;
	return count ? CHAR_ERR_NO_SPACE : 0;
}

static const char_operations_t null_ops = {
	.read = null_read,
	.write = discard_write,
};

static const char_operations_t zero_ops = {
	.read = zero_read,
	.write = discard_write,
};

static const char_operations_t full_ops = {
	.read = zero_read,
	.write = full_write,
};

static const struct device_driver mem_driver = {
	.name = "mem",
	.description = "Memory pseudo devices",
};

/* 三个设备共用一个主设备号，各自保留独立的读写操作。 */
static struct {
	struct device dev;
	char_device_t cdev;
} devices[] = {
	{.dev = {.name = "null", .driver = &mem_driver},
	 .cdev.operations = &null_ops},
	{.dev = {.name = "zero", .driver = &mem_driver},
	 .cdev.operations = &zero_ops},
	{.dev = {.name = "full", .driver = &mem_driver},
	 .cdev.operations = &full_ops},
};

int memdev_register_driver(void)
{
	int error;

	if (driver_registered(&mem_driver))
		return 0;
	if (!char_device_region_reserve(&mem_driver, 0, 0, ARRAY_SIZE(devices)))
		return DEVICE_ERR_NO_SPACE;

	error = driver_register(&mem_driver);
	if (error)
		char_device_region_release(&mem_driver);
	return error;
}

int memdev_register(void)
{
	for (uint32_t i = 0; i < ARRAY_SIZE(devices); i++) {
		int error;

		devices[i].cdev.owner = &devices[i].dev;
		error = char_publish(&devices[i].cdev);

		if (error)
			return error;
	}
	return 0;
}

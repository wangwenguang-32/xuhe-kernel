#include "char_internal.h"

static int check_io(char_device_t *device, const void *buffer, uint32_t count)
{
	if (!char_device_registered(device))
		return CHAR_ERR_NO_DEVICE;
	if (count && (!buffer || count > INT32_MAX))
		return CHAR_ERR_INVALID;
	return 0;
}

int32_t char_read_device(char_device_t *device, void *buffer, uint32_t count)
{
	int error = check_io(device, buffer, count);

	if (error || !count)
		return error;
	if (!device->operations->read)
		return CHAR_ERR_UNSUPPORTED;
	return device->operations->read(device, buffer, count);
}

int32_t char_write_device(char_device_t *device, const void *buffer,
			  uint32_t count)
{
	int error = check_io(device, buffer, count);

	if (error || !count)
		return error;
	if (!device->operations->write)
		return CHAR_ERR_UNSUPPORTED;
	return device->operations->write(device, buffer, count);
}

int32_t char_read_id(device_id_t id, void *buffer, uint32_t count)
{
	return char_read_device(char_device_lookup(id), buffer, count);
}

int32_t char_write_id(device_id_t id, const void *buffer, uint32_t count)
{
	return char_write_device(char_device_lookup(id), buffer, count);
}

int32_t char_read(device_id_t id, void *buffer, uint32_t count)
{
	return char_read_id(id, buffer, count);
}

int32_t char_write(device_id_t id, const void *buffer, uint32_t count)
{
	return char_write_id(id, buffer, count);
}

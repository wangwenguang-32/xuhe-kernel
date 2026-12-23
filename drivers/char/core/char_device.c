#include <char_device.h>
#include <irqflags.h>
#define MAX_CHAR_DEVICES 32U
static char_device_t *devices[MAX_CHAR_DEVICES];
static uint32_t count;

static int equal_names(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}
char_device_t *char_device_lookup(device_id_t id)
{
	uint32_t flags = local_irq_save();
	char_device_t *result = 0;
	for (uint32_t i = 0; i < count; i++)
		if (devices[i]->device_id == id) {
			result = devices[i];
			break;
		}
	local_irq_restore(flags);
	return result;
}
char_device_t *char_device_find(const char *name)
{
	uint32_t flags;
	char_device_t *result = 0;
	if (!name)
		return 0;
	flags = local_irq_save();
	for (uint32_t i = 0; i < count; i++)
		if (equal_names(devices[i]->name, name)) {
			result = devices[i];
			break;
		}
	local_irq_restore(flags);
	return result;
}
char_device_t *char_device_get(uint32_t index)
{
	uint32_t flags = local_irq_save();
	char_device_t *result = index < count ? devices[index] : 0;
	local_irq_restore(flags);
	return result;
}
uint32_t char_device_count(void)
{
	uint32_t flags = local_irq_save(), result = count;
	local_irq_restore(flags);
	return result;
}
/* An operations table identifies a driver family within this registry. */
static device_id_t allocate_device_id(const char_device_t *device)
{
	uint32_t major = 0, minor, i;

	for (i = 0; !major && i < count; i++)
		if (devices[i]->operations == device->operations)
			major = device_id_major(devices[i]->device_id);
	if (!major) {
		for (major = 1; major <= DEVICE_NUMBER_MAX; major++) {
			for (i = 0; i < count; i++)
				if (device_id_major(devices[i]->device_id) == major)
					break;
			if (i == count)
				break;
		}
	}
	if (major > DEVICE_NUMBER_MAX)
		return DEVICE_ID_INVALID;
	for (minor = 0; minor <= DEVICE_NUMBER_MAX; minor++) {
		device_id_t id = device_id_make(major, minor);

		for (i = 0; i < count; i++)
			if (devices[i]->device_id == id)
				break;
		if (i == count)
			return id;
	}
	return DEVICE_ID_INVALID;
}

int char_register(char_device_t *device)
{
	uint32_t flags;
	device_id_t id;
	if (!device || !device->name || !*device->name || !device->operations ||
	    (!device->operations->read && !device->operations->write))
		return CHAR_ERR_INVALID;
	flags = local_irq_save();
	for (uint32_t i = 0; i < count; i++) {
		if (devices[i] == device) {
			local_irq_restore(flags);
			return 0;
		}
		if (equal_names(devices[i]->name, device->name)) {
			local_irq_restore(flags);
			return CHAR_ERR_EXISTS;
		}
	}
	if (count == MAX_CHAR_DEVICES) {
		local_irq_restore(flags);
		return CHAR_ERR_NO_SPACE;
	}
	if (device->device_id != DEVICE_ID_INVALID) {
		local_irq_restore(flags);
		return CHAR_ERR_INVALID;
	}
	id = allocate_device_id(device);
	if (!id) {
		local_irq_restore(flags);
		return CHAR_ERR_NO_SPACE;
	}
	device->device_id = id;
	devices[count++] = device;
	local_irq_restore(flags);
	return 0;
}
int32_t char_read(device_id_t id, void *buffer, uint32_t size)
{
	char_device_t *device = char_device_lookup(id);
	if (!device)
		return CHAR_ERR_NO_DEVICE;
	if (!size)
		return 0;
	if (!buffer || size > 0x7fffffffU)
		return CHAR_ERR_INVALID;
	if (!device->operations->read)
		return CHAR_ERR_UNSUPPORTED;
	return device->operations->read(device, buffer, size);
}
int32_t char_write(device_id_t id, const void *buffer, uint32_t size)
{
	char_device_t *device = char_device_lookup(id);
	if (!device)
		return CHAR_ERR_NO_DEVICE;
	if (!size)
		return 0;
	if (!buffer || size > 0x7fffffffU)
		return CHAR_ERR_INVALID;
	if (!device->operations->write)
		return CHAR_ERR_UNSUPPORTED;
	return device->operations->write(device, buffer, size);
}

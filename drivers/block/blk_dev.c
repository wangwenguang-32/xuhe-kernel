#include <block_device.h>
#include <common.h>
#include <irqflags.h>
#include "block_internal.h"

#define MAX_BLOCK_DEVICES 16U
static block_device_t *devices[MAX_BLOCK_DEVICES];
static uint32_t device_count;
static int cache_ready;
static blk_info_t default_info;

static int names_equal(const char *left, const char *right)
{
	while (*left && *left == *right) {
		left++;
		right++;
	}
	return *left == *right;
}

block_device_t *blk_device_lookup(device_id_t id)
{
	if (!device_id_major(id))
		return 0;
	for (uint32_t i = 0; i < device_count; i++)
		if (devices[i]->device_id == id)
			return devices[i];
	return 0;
}

block_device_t *blk_device_find(const char *name)
{
	if (!name || !*name)
		return 0;
	for (uint32_t i = 0; i < device_count; i++)
		if (names_equal(devices[i]->name, name))
			return devices[i];
	return 0;
}

uint32_t blk_device_count(void)
{
	return device_count;
}

static int registered(block_device_t *device)
{
	for (uint32_t i = 0; i < device_count; i++)
		if (devices[i] == device)
			return 1;
	return 0;
}
void blk_init(void)
{
	if (!cache_ready && !blk_cache_init())
		cache_ready = 1;
}
/* An operations table identifies a driver family within this registry. */
static device_id_t allocate_device_id(const block_device_t *device)
{
	uint32_t major = 0, minor, i;

	if (device->parent)
		major = device_id_major(device->parent->device_id);
	for (i = 0; !major && i < device_count; i++)
		if (devices[i]->operations == device->operations)
			major = device_id_major(devices[i]->device_id);
	if (!major) {
		for (major = 1; major <= DEVICE_NUMBER_MAX; major++) {
			for (i = 0; i < device_count; i++)
				if (device_id_major(devices[i]->device_id) == major)
					break;
			if (i == device_count)
				break;
		}
	}
	if (major > DEVICE_NUMBER_MAX)
		return DEVICE_ID_INVALID;
	for (minor = 0; minor <= DEVICE_NUMBER_MAX; minor++) {
		device_id_t id = device_id_make(major, minor);

		for (i = 0; i < device_count; i++)
			if (devices[i]->device_id == id)
				break;
		if (i == device_count)
			return id;
	}
	return DEVICE_ID_INVALID;
}

int blk_register(block_device_t *device)
{
	uint32_t flags;
	device_id_t id;
	int result = -1;

	if (!device || !device->name || !*device->name || !device->sectors ||
	    device->sector_size != 512 || !device->operations ||
	    !device->operations->read || !device->operations->write)
		return -1;
	flags = local_irq_save();
	if (registered(device)) {
		result = 0;
		goto out;
	}
	if (device->device_id != DEVICE_ID_INVALID ||
	    blk_device_find(device->name) || device_count == MAX_BLOCK_DEVICES)
		goto out;
	if (device->parent &&
	    (!registered(device->parent) || device->parent->parent ||
	     device->sector_size != device->parent->sector_size ||
	     device->start_lba >= device->parent->sectors ||
	     device->sectors > device->parent->sectors - device->start_lba))
		goto out;
	blk_init();
	if (!cache_ready)
		goto out;
	id = allocate_device_id(device);
	if (!id)
		goto out;
	device->device_id = id;
	devices[device_count++] = device;
	result = 0;
out:
	local_irq_restore(flags);
	return result;
}
block_device_t *blk_device_get(uint32_t index)
{
	return index < device_count ? devices[index] : 0;
}
static int valid_range(block_device_t *device, uint64_t lba, uint32_t count)
{
	return registered(device) && count && count <= 0xffffffffU / 512 &&
	       lba < device->sectors && count <= device->sectors - lba;
}
static blk_cache_node_t *cache_get(block_device_t *device, uint64_t lba)
{
	if (device->parent) {
		lba += device->start_lba;
		device = device->parent;
	}
	blk_cache_node_t *node = blk_cache_find(device, lba);
	if (!node) {
		node = blk_cache_get_free();
		if (!node ||
		    device->operations->read(device, lba, 1, node->data))
			return 0;
		blk_cache_insert(node, device, lba);
	}
	node->ref_count++;
	return node;
}
blk_cache_node_t *blk_cache_get(uint32_t lba)
{
	block_device_t *device = blk_device_get(0);
	return valid_range(device, lba, 1) ? cache_get(device, lba) : 0;
}
int blk_writeback_sector(block_device_t *device, uint64_t lba,
			 const uint8_t *data)
{
	if (!data || !valid_range(device, lba, 1))
		return -1;
	return device->operations->write(device, lba, 1, data);
}
int blk_read_device(block_device_t *device, uint64_t lba, void *buffer,
		    uint32_t count)
{
	if (!buffer || !valid_range(device, lba, count))
		return -1;
	if (device->parent) {
		lba += device->start_lba;
		device = device->parent;
	}
	for (uint32_t i = 0; i < count; i++) {
		blk_cache_node_t *node = cache_get(device, lba + i);
		if (!node)
			return -1;
		memcpy((uint8_t *)buffer + i * 512, node->data, 512);
		blk_cache_put(node);
	}
	return 0;
}
int blk_write_device(block_device_t *device, uint64_t lba, const void *buffer,uint32_t count)
{
	if (!buffer || !valid_range(device, lba, count))
		return -1;
	if (device->parent) {
		lba += device->start_lba;
		device = device->parent;
	}
	for (uint32_t i = 0; i < count; i++) {
		blk_cache_node_t *node = blk_cache_find(device, lba + i);
		if (!node) {
			node = blk_cache_get_free();
			if (!node)
				return -1;
			blk_cache_insert(node, device, lba + i);
		}
		memcpy(node->data, (const uint8_t *)buffer + i * 512, 512);
		node->dirty = 1;
	}
	return 0;
}
/* Flush only the selected device; flush callback is optional. */
int blk_sync_device(block_device_t *device)
{
	if (!registered(device))
		return -1;
	if (device->parent)
		device = device->parent;
	if (blk_cache_writeback_device(device))
		return -1;
	return device->operations->flush ? device->operations->flush(device)
					 : 0;
}
int blk_sync(void)
{
	if (!cache_ready || blk_cache_writeback())
		return -1;
	for (uint32_t i = 0; i < device_count; i++)
		if (!devices[i]->parent && devices[i]->operations->flush &&
		    devices[i]->operations->flush(devices[i]))
			return -1;
	return 0;
}
int blk_read(uint32_t lba, uint8_t *buffer, uint32_t count)
{
	return blk_read_device(blk_device_get(0), lba, buffer, count);
}
int blk_write(uint32_t lba, const uint8_t *buffer, uint32_t count)
{
	return blk_write_device(blk_device_get(0), lba, buffer, count);
}
int blk_zero_sectors(uint32_t lba, uint32_t count)
{
	uint8_t zeros[512] = {0};
	block_device_t *device = blk_device_get(0);
	if (!valid_range(device, lba, count))
		return -1;
	for (uint32_t i = 0; i < count; i++)
		if (blk_write_device(device, (uint64_t)lba + i, zeros, 1))
			return -1;
	return 0;
}
blk_info_t *blk_get_info(void)
{
	block_device_t *device = blk_device_get(0);
	default_info.present = device != 0;
	default_info.sectors =
		device ? (device->sectors > 0xffffffffULL ? 0xffffffffU
							  : device->sectors)
		       : 0;
	return &default_info;
}
int blk_is_initialized(void)
{
	return cache_ready && device_count;
}
int blk_is_ready(void)
{
	return blk_is_initialized();
}
uint8_t blk_get_mode(void)
{
	return 0;
}
const char *blk_get_mode_name(void)
{
	return device_count ? devices[0]->name : "none";
}

int blk_read_id(device_id_t id, uint64_t lba, void *buffer, uint32_t count)
{
	return blk_read_device(blk_device_lookup(id), lba, buffer, count);
}
int blk_write_id(device_id_t id, uint64_t lba, const void *buffer,
		 uint32_t count)
{
	return blk_write_device(blk_device_lookup(id), lba, buffer, count);
}
int blk_sync_id(device_id_t id)
{
	return blk_sync_device(blk_device_lookup(id));
}

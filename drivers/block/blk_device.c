#include "block_internal.h"
#include "../device_number.h"
#include <device.h>
#include <irqflags.h>

const struct device_class block_class = {.name = "block"};
static int cache_ready;

void blk_init(void)
{
	if (!cache_ready && !blk_cache_init())
		cache_ready = 1;
}

int blk_is_initialized(void)
{
	return cache_ready && blk_device_count();
}

static int valid_partition(const block_device_t *part)
{
	block_device_t *disk = part->parent;

	return blk_device_registered(disk) && !disk->parent &&
	       part->sector_size == disk->sector_size &&
	       part->start_lba < disk->sectors &&
	       part->sectors <= disk->sectors - part->start_lba;
}

static int register_interface(block_device_t *dev, int publish_owner)
{
	struct device *owner;
	const struct device_driver *driver;
	const char *name;
	struct device_number_plan plan;
	uint32_t flags;
	int result = -1;

	if (!dev || !dev->owner || !dev->sectors ||
	    dev->sector_size != BLK_SECTOR_SIZE || !dev->operations ||
	    !dev->operations->read || !dev->operations->write)
		return -1;

	owner = dev->owner;
	name = dev->name ? dev->name : owner->name;
	flags = local_irq_save();
	if (dev->device_id) {
		if (blk_device_registered(dev))
			result = 0;
		goto out;
	}
	if (dev->node.next || dev->node.prev || dev->region_node.next ||
	    dev->region_node.prev || dev->users || device_node_check_name(name))
		goto out;
	if (publish_owner) {
		if (owner->state != DEVICE_NEW)
			goto out;
	} else if (!device_registered(owner) || owner->state != DEVICE_ACTIVE) {
		goto out;
	}

	driver = owner->driver;
	if (dev->parent) {
		if (!valid_partition(dev))
			goto out;
		if (driver && driver != dev->parent->owner->driver)
			goto out;
		driver = dev->parent->owner->driver;
		if (publish_owner && owner->parent &&
		    owner->parent != dev->parent->owner)
			goto out;
	}
	/* Reject an unknown driver before blk_init() allocates the cache. */
	if (!driver_registered(driver))
		goto out;
	if (blk_prepare_id_locked(driver, &plan))
		goto out;
	blk_init();
	if (!cache_ready)
		goto out;

	if (publish_owner) {
		const struct device_driver *original = owner->driver;
		struct device *old_parent = owner->parent;

		owner->driver = driver;
		if (dev->parent)
			owner->parent = dev->parent->owner;
		if (device_register(owner, &block_class)) {
			owner->driver = original;
			owner->parent = old_parent;
			goto out;
		}
	}
	blk_insert_locked(dev, name, &plan);
	result = 0;
out:
	local_irq_restore(flags);
	return result;
}

int blk_register(block_device_t *dev)
{
	return register_interface(dev, 0);
}

int blk_publish(block_device_t *dev)
{
	return register_interface(dev, 1);
}

#include "char_internal.h"
#include "../../device_number.h"
#include <common.h>
#include <device.h>
#include <irqflags.h>
#include <slab.h>
#include <list.h>

static struct device_number_space numbers =
	DEVICE_NUMBER_SPACE_INIT(numbers);
static char_device_t *last;

char_device_t *char_device_find(const char *name)
{
	struct list_head *pos;
	char_device_t *found = 0;
	uint32_t flags;

	if (!name)
		return 0;
	flags = local_irq_save();
	__list_for_each(pos, &numbers.interfaces) {
		char_device_t *dev = list_entry(pos, char_device_t, node);

		if (streq(dev->name, name)) {
			found = dev;
			break;
		}
	}
	local_irq_restore(flags);
	return found;
}

static char_device_t *lookup_locked(device_id_t id)
{
	struct device_region *region;
	struct list_head *node;

	if (!device_id_major(id))
		return 0;
	if (last && last->device_id == id)
		return last;
	region = device_region_lookup_locked(&numbers, device_id_major(id));
	if (!region)
		return 0;
	__list_for_each(node, &region->devices) {
		char_device_t *dev =
			list_entry(node, char_device_t, region_node);

		if (dev->device_id == id) {
			last = dev;
			return dev;
		}
	}
	return 0;
}

char_device_t *char_device_lookup(device_id_t id)
{
	uint32_t flags = local_irq_save();
	char_device_t *dev = lookup_locked(id);

	local_irq_restore(flags);
	return dev;
}

char_device_t *char_device_get(uint32_t index)
{
	struct list_head *node;
	char_device_t *dev = 0;
	uint32_t flags = local_irq_save();

	__list_for_each(node, &numbers.interfaces) {
		if (!index) {
			dev = list_entry(node, char_device_t, node);
			break;
		}
		index--;
	}
	local_irq_restore(flags);
	return dev;
}

uint32_t char_device_count(void)
{
	uint32_t flags = local_irq_save();
	uint32_t total = numbers.count;

	local_irq_restore(flags);
	return total;
}

int32_t char_device_registered(const char_device_t *dev)
{
	return dev && dev->device_id &&
	       char_device_lookup(dev->device_id) == dev;
}

int32_t char_prepare_id_locked(const struct device_driver *driver,
			   struct device_number_plan *plan)
{
	return device_number_prepare_locked(&numbers, driver, plan);
}

void char_insert_locked(char_device_t *dev, const char *name,
			const struct device_number_plan *plan)
{
	dev->name = name;
	dev->device_id = plan->id;
	device_number_commit_locked(&numbers, plan, &dev->node,
				    &dev->region_node);
}

device_id_t char_reserve_region(const struct device_driver *driver,
				uint32_t major, uint32_t first_minor,
				uint32_t count)
{
	return device_region_reserve(&numbers, driver, major, first_minor,
				     count);
}

int32_t char_release_region(const struct device_driver *driver)
{
	return device_region_release(&numbers, driver);
}

int32_t char_device_pin(char_device_t *dev)
{
	uint32_t flags = local_irq_save();
	int32_t error = -1;

	if (dev && lookup_locked(dev->device_id) == dev &&
	    dev->users != UINT32_MAX) {
		dev->users++;
		error = 0;
	}
	local_irq_restore(flags);
	return error;
}

void char_device_unpin(char_device_t *dev)
{
	uint32_t flags = local_irq_save();

	if (dev && dev->users)
		dev->users--;
	local_irq_restore(flags);
}

int32_t char_unregister(char_device_t *dev)
{
	uint32_t flags = local_irq_save();
	int32_t error = CHAR_ERR_NO_DEVICE;

	if (!dev || lookup_locked(dev->device_id) != dev)
		goto out;
	if (dev->users) {
		error = CHAR_ERR_BUSY;
		goto out;
	}
	last = 0;
	device_number_remove_locked(&numbers, dev->device_id, &dev->node,
				    &dev->region_node);
	dev->device_id = DEVICE_ID_INVALID;
	error = 0;
out:
	local_irq_restore(flags);
	return error;
}

int char_number_init(void)
{
	if (numbers.region_cache.object_size)
		return 0;
	return kmem_cache_init(&numbers.region_cache, "char_device_number",
			       sizeof(struct device_region), 8);
}

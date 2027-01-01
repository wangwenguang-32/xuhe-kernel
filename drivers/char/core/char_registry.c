#include "char_internal.h"
#include "../../device_number.h"
#include <common.h>
#include <device.h>
#include <irqflags.h>
#include <slab.h>
#include <list.h>

static struct device_number_space numbers = DEVICE_NUMBER_SPACE_INIT(numbers);
static char_device_t *last;

/* Initialization and number regions. */
int char_registry_init(void)
{
	if (numbers.region_cache.object_size)
		return 0;
	return kmem_cache_init(&numbers.region_cache, "char_device_number",
			       sizeof(struct device_region), 8);
}

device_id_t char_device_region_reserve(const struct device_driver *driver,
				       uint32_t major, uint32_t first_minor,
				       uint32_t count)
{
	return device_region_reserve(&numbers, driver, major, first_minor,
				     count);
}

int char_device_region_release(const struct device_driver *driver)
{
	return device_region_release(&numbers, driver);
}

/* Lookup and enumeration. */
static char_device_t *lookup_locked(device_id_t id)
{
	struct device_region *region;
	struct list_head *node;

	if (!device_id_major(id))
		return NULL;
	if (last && last->device_id == id)
		return last;
	region = device_region_lookup_locked(&numbers, device_id_major(id));
	if (!region)
		return NULL;
	__list_for_each(node, &region->devices) {
		char_device_t *dev =
			list_entry(node, char_device_t, region_node);

		if (dev->device_id == id) {
			last = dev;
			return dev;
		}
	}
	return NULL;
}

char_device_t *char_device_find(const char *name)
{
	struct list_head *pos;
	char_device_t *found = NULL;
	uint32_t flags;

	if (!name)
		return NULL;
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

char_device_t *char_device_lookup(device_id_t id)
{
	uint32_t flags = local_irq_save();
	char_device_t *dev = lookup_locked(id);

	local_irq_restore(flags);
	return dev;
}

int char_device_registered_locked(const char_device_t *dev)
{
	return dev && lookup_locked(dev->device_id) == dev;
}

int char_device_registered(const char_device_t *dev)
{
	uint32_t flags = local_irq_save();
	int registered = char_device_registered_locked(dev);

	local_irq_restore(flags);
	return registered;
}

char_device_t *char_device_get(uint32_t index)
{
	struct list_head *node;
	char_device_t *dev = NULL;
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

/* Registry updates. The caller keeps interrupts disabled. */
int char_registry_prepare_locked(const struct device_driver *driver,
				 struct device_number_plan *plan)
{
	return device_number_prepare_locked(&numbers, driver, plan);
}

void char_registry_commit_locked(char_device_t *dev, const char *name,
				 const struct device_number_plan *plan)
{
	dev->name = name;
	dev->device_id = plan->id;
	device_number_commit_locked(&numbers, plan, &dev->node,
				    &dev->region_node);
}

void char_registry_remove_locked(char_device_t *dev)
{
	if (last == dev)
		last = NULL;
	device_number_remove_locked(&numbers, dev->device_id, &dev->node,
				    &dev->region_node);
	dev->device_id = DEVICE_ID_INVALID;
}

/* References prevent detachment while the interface is in use. */
int char_device_get_ref(char_device_t *dev)
{
	uint32_t flags;
	int error = 0;

	if (!dev)
		return CHAR_ERR_INVALID;
	flags = local_irq_save();
	if (!char_device_registered_locked(dev))
		error = CHAR_ERR_NO_DEVICE;
	else if (dev->ref_count == UINT32_MAX)
		error = CHAR_ERR_OVERFLOW;
	else
		dev->ref_count++;
	local_irq_restore(flags);
	return error;
}

void char_device_put_ref(char_device_t *dev)
{
	uint32_t flags;

	if (!dev)
		return;
	flags = local_irq_save();
	if (dev->ref_count)
		dev->ref_count--;
	local_irq_restore(flags);
}

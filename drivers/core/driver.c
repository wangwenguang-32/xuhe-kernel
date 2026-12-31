#include "driver_internal.h"
#include "device_internal.h"
#include <common.h>
#include <irqflags.h>
#include <list.h>

static struct driver_entry entries[MAX_DEVICE_DRIVERS + MAX_BUS_DRIVERS];
static uint32_t driver_total, bus_driver_total;
static LIST_HEAD(driver_list);

/* All list traversal and mutation runs with local IRQs disabled. */
static struct driver_entry *
driver_lookup_locked(const struct device_driver *driver)
{
	struct list_head *pos;

	__list_for_each(pos, &driver_list) {
		struct driver_entry *entry =
			list_entry(pos, struct driver_entry, node);

		if (entry->driver == driver)
			return entry;
	}
	return 0;
}

static struct driver_entry *
add_entry_locked(const struct device_driver *driver)
{
	struct driver_entry *entry;

	if (driver->bus) {
		if (bus_driver_total == MAX_BUS_DRIVERS)
			return 0;
		bus_driver_total++;
	} else if (driver_total - bus_driver_total == MAX_DEVICE_DRIVERS) {
		return 0;
	}

	entry = &entries[driver_total++];
	entry->driver = driver;
	INIT_LIST_HEAD(&entry->devices);
	list_add_tail(&entry->node, &driver_list);
	return entry;
}

int driver_register(const struct device_driver *driver)
{
	uint32_t flags;
	struct driver_entry *entry;

	if (!driver || !driver->name || !*driver->name)
		return DEVICE_ERR_INVALID;
	if (driver->bus && !bus_registered(driver->bus))
		return DEVICE_ERR_INVALID;

	flags = local_irq_save();
	if (driver_lookup_locked(driver)) {
		local_irq_restore(flags);
		return 0;
	}
	entry = add_entry_locked(driver);
	local_irq_restore(flags);
	if (!entry)
		return DEVICE_ERR_NO_SPACE;
	if (driver->bus)
		bus_probe_driver(driver);
	return 0;
}

int driver_registered(const struct device_driver *driver)
{
	uint32_t flags;
	int registered;

	if (!driver)
		return 0;
	flags = local_irq_save();
	registered = driver_lookup_locked(driver) != 0;
	local_irq_restore(flags);
	return registered;
}

/* The descriptor has a permanent registry entry before binding. */
void driver_bind_locked(struct device *dev, const struct device_driver *driver)
{
	struct driver_entry *entry = driver_lookup_locked(driver);

	dev->driver = driver;
	list_add_tail(&dev->driver_node, &entry->devices);
	entry->device_count++;
}

const struct device_driver *driver_find(const char *name)
{
	const struct device_driver *driver = 0;
	struct list_head *node;
	uint32_t flags;

	if (!name || !*name)
		return 0;
	flags = local_irq_save();
	__list_for_each(node, &driver_list) {
		struct driver_entry *entry =
			list_entry(node, struct driver_entry, node);

		if (streq(entry->driver->name, name)) {
			driver = entry->driver;
			break;
		}
	}
	local_irq_restore(flags);
	return driver;
}

const struct device_driver *driver_get(uint32_t index)
{
	uint32_t flags = local_irq_save();
	const struct device_driver *driver =
		index < driver_total ? entries[index].driver : 0;

	local_irq_restore(flags);
	return driver;
}

uint32_t driver_count(void)
{
	uint32_t flags = local_irq_save();
	uint32_t count = driver_total;

	local_irq_restore(flags);
	return count;
}

/* Driver-local indices follow the order of the driver's device list. */
struct device *device_get_by_driver(const struct device_driver *driver,
				    uint32_t index)
{
	struct device *dev = 0;
	struct list_head *node;
	uint32_t flags = local_irq_save();
	const struct driver_entry *entry = driver_lookup_locked(driver);

	if (!entry || index >= entry->device_count)
		goto out;
	__list_for_each(node, &entry->devices) {
		if (!index) {
			dev = list_entry(node, struct device, driver_node);
			break;
		}
		index--;
	}
out:
	local_irq_restore(flags);
	return dev;
}

uint32_t device_count_by_driver(const struct device_driver *driver)
{
	uint32_t flags = local_irq_save();
	const struct driver_entry *entry = driver_lookup_locked(driver);
	uint32_t count = entry ? entry->device_count : 0;

	local_irq_restore(flags);
	return count;
}

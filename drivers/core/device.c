#include "device_internal.h"
#include "driver_internal.h"
#include <common.h>
#include <irqflags.h>
#include <list.h>

/* Permanent devices, serialized boot registration on one CPU. */
static struct device *devices[MAX_DEVICES + MAX_BUS_DEVICES]; //kernel static data
static uint32_t device_total;
static uint32_t hardware_total;

static int valid_device_name(const char *name)
{
	if (!name || !*name || streq(name, ".") || streq(name, ".."))
		return 0;
	for (; *name; name++)
		if (*name == '/')
			return 0;
	return 1;
}

static struct device *find_name_locked(const char *name)
{
	for (uint32_t i = 0; i < device_total; i++)
		if (streq(devices[i]->name, name))
			return devices[i];
	return 0;
}

static int published_locked(const struct device *dev)
{
	return dev->registry_index < device_total &&
	       devices[dev->registry_index] == dev;
}

static int publish(struct device *dev, const struct device_class *cls)
{
	struct device *existing;
	uint32_t flags;
	int error = 0;

	if (!valid_device_name(dev->name))
		return DEVICE_ERR_INVALID;
	flags = local_irq_save();
	existing = find_name_locked(dev->name);
	if (existing) {
		if (existing != dev)
			error = DEVICE_ERR_EXISTS;
		else if (dev->dev_class != cls)
			error = DEVICE_ERR_INVALID;
		goto out;
	}
	if (dev->state != DEVICE_NEW || dev->dev_class ||
	    (dev->bus && dev->driver) ||
	    (dev->parent && !published_locked(dev->parent))) {
		error = DEVICE_ERR_INVALID;
		goto out;
	}

	if (dev->bus) {
		if (hardware_total == MAX_BUS_DEVICES) {
			error = DEVICE_ERR_NO_SPACE;
			goto out;
		}
		hardware_total++;
		dev->state = DEVICE_REGISTERED;
	} else {
		if (device_total - hardware_total == MAX_DEVICES) {
			error = DEVICE_ERR_NO_SPACE;
			goto out;
		}
		/* The non-bus driver already has a permanent registry entry. */
		error = device_class_register(cls);
		if (error)
			goto out;
		driver_bind_locked(dev, dev->driver);
		class_attach_locked(dev, cls);
		dev->state = DEVICE_ACTIVE;
	}

	dev->probe_error = 0;
	INIT_LIST_HEAD(&dev->children);
	if (dev->parent)
		list_add_tail(&dev->sibling, &dev->parent->children);
	dev->registry_index = device_total;
	devices[device_total++] = dev;
	local_irq_restore(flags);

	/* A probe may immediately publish children under this device. */
	if (dev->bus)
		bus_probe_device(dev);
	return 0;
out:
	local_irq_restore(flags);
	return error;
}

int device_register(struct device *dev, const struct device_class *cls)
{
	if (!dev || dev->bus || !cls || !driver_registered(dev->driver) ||
	    dev->driver->bus)
		return DEVICE_ERR_INVALID;
	return publish(dev, cls);
}

int bus_register_device(struct device *dev)
{
	if (!dev || !bus_registered(dev->bus))
		return DEVICE_ERR_INVALID;
	return publish(dev, 0);
}

int device_registered(const struct device *dev)
{
	return dev && device_get(dev->registry_index) == dev;
}

uint32_t device_class_slots_free(void)
{
	uint32_t flags = local_irq_save();
	uint32_t slots = MAX_DEVICES - (device_total - hardware_total);

	local_irq_restore(flags);
	return slots;
}

struct device *device_find(const char *name)
{
	struct device *dev;
	uint32_t flags;

	if (!name)
		return 0;
	flags = local_irq_save();
	dev = find_name_locked(name);
	local_irq_restore(flags);
	return dev;
}

struct device *device_get(uint32_t index)
{
	uint32_t flags = local_irq_save();
	struct device *dev = index < device_total ? devices[index] : 0;

	local_irq_restore(flags);
	return dev;
}

uint32_t device_count(void)
{
	uint32_t flags = local_irq_save();
	uint32_t count = device_total;

	local_irq_restore(flags);
	return count;
}

struct device *device_get_child(const struct device *parent, uint32_t index)
{
	struct device *child = 0;
	struct list_head *node;
	uint32_t flags = local_irq_save();

	if (parent && published_locked(parent)) {
		__list_for_each(node, &parent->children) {
			if (!index) {
				child = list_entry(node, struct device, sibling);
				break;
			}
			index--;
		}
	}
	local_irq_restore(flags);
	return child;
}

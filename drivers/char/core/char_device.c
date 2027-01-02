#include "char_internal.h"
#include "../../device_number.h"
#include <device.h>
#include <irqflags.h>

const struct device_class char_class = {.name = "char"};

static int register_interface(char_device_t *dev, int publish_owner)
{
	struct device *owner;
	const char *name;
	struct device_number_plan plan;
	uint32_t flags;
	int error = DEVICE_ERR_INVALID;

	if (!dev || !dev->owner || !dev->operations ||
	    (!dev->operations->read && !dev->operations->write))
		return CHAR_ERR_INVALID;
	owner = dev->owner;
	name = dev->name ? dev->name : owner->name;
	flags = local_irq_save();
	if (dev->device_id) {
		if (char_device_registered_locked(dev))
			error = 0;
		goto out;
	}
	if (dev->node.next || dev->node.prev || dev->region_node.next ||
	    dev->region_node.prev || dev->ref_count || !owner->driver)
		goto out;
	if (publish_owner) {
		if (owner->state != DEVICE_NEW || owner->bus)
			goto out;
	} else if (!device_registered(owner) || owner->state != DEVICE_ACTIVE) {
		goto out;
	}
	error = device_node_check_name(name);
	if (error)
		goto out;
	error = char_registry_prepare_locked(owner->driver, &plan);
	if (error)
		goto out;

	if (publish_owner) {
		const struct device_class *original = owner->dev_class;

		if (!original)
			owner->dev_class = &char_class;
		error = device_register(owner);
		if (error) {
			owner->dev_class = original;
			goto out;
		}
	}
	char_registry_commit_locked(dev, name, &plan);
out:
	local_irq_restore(flags);
	switch (error) {
	case 0:
		return 0;
	case DEVICE_ERR_EXISTS:
		return CHAR_ERR_EXISTS;
	case DEVICE_ERR_NO_SPACE:
		return CHAR_ERR_NO_SPACE;
	default:
		return CHAR_ERR_INVALID;
	}
}

int char_register(char_device_t *dev)
{
	return register_interface(dev, 0);
}

int char_publish(char_device_t *dev)
{
	return register_interface(dev, 1);
}

int char_unregister(char_device_t *dev)
{
	uint32_t flags = local_irq_save();
	int error = 0;

	if (!char_device_registered_locked(dev))
		error = CHAR_ERR_NO_DEVICE;
	else if (dev->ref_count)
		error = CHAR_ERR_BUSY;
	else
		char_registry_remove_locked(dev);
	local_irq_restore(flags);
	return error;
}

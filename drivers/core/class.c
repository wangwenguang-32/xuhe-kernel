#include "device_internal.h"
#include <common.h>
#include <irqflags.h>
#include <list.h>

struct class_entry {
	const struct device_class *cls;
	struct list_head devices;
	uint32_t count;
};

static struct class_entry classes[MAX_DEVICE_CLASSES];
static uint32_t class_total;

static struct class_entry *find_locked(const char *name)
{
	for (uint32_t i = 0; i < class_total; i++)
		if (streq(classes[i].cls->name, name))
			return &classes[i];
	return 0;
}

static struct class_entry *entry_locked(const struct device_class *cls)
{
	for (uint32_t i = 0; i < class_total; i++)
		if (classes[i].cls == cls)
			return &classes[i];
	return 0;
}

int device_class_register(const struct device_class *cls)
{
	struct class_entry *entry;
	uint32_t flags;
	int error = 0;

	if (!cls || !cls->name || !*cls->name)
		return DEVICE_ERR_INVALID;
	flags = local_irq_save();
	entry = find_locked(cls->name);
	if (entry) {
		if (entry->cls != cls)
			error = DEVICE_ERR_EXISTS;
	} else if (class_total == MAX_DEVICE_CLASSES) {
		error = DEVICE_ERR_NO_SPACE;
	} else {
		entry = &classes[class_total++];
		entry->cls = cls;
		INIT_LIST_HEAD(&entry->devices);
	}
	local_irq_restore(flags);
	return error;
}

const struct device_class *device_class_find(const char *name)
{
	uint32_t flags = local_irq_save();
	struct class_entry *entry = name ? find_locked(name) : 0;

	local_irq_restore(flags);
	return entry ? entry->cls : 0;
}

/* The caller has already registered this permanent class. */
void class_attach_locked(struct device *dev, const struct device_class *cls)
{
	struct class_entry *entry = entry_locked(cls);

	dev->dev_class = cls;
	list_add_tail(&dev->class_node, &entry->devices);
	entry->count++;
}

struct device *device_get_by_class(const struct device_class *cls, uint32_t index)
{
	struct device *dev = 0;
	struct list_head *node;
	uint32_t flags = local_irq_save();
	struct class_entry *entry = entry_locked(cls);

	if (entry && index < entry->count) {
		__list_for_each(node, &entry->devices) {
			if (!index) {
				dev = list_entry(node, struct device, class_node);
				break;
			}
			index--;
		}
	}
	local_irq_restore(flags);
	return dev;
}

uint32_t device_count_by_class(const struct device_class *cls)
{
	uint32_t flags = local_irq_save();
	struct class_entry *entry = entry_locked(cls);
	uint32_t count = entry ? entry->count : 0;

	local_irq_restore(flags);
	return count;
}

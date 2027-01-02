#include "driver_internal.h"
#include "device_internal.h"
#include <common.h>
#include <irqflags.h>
#include <list.h>

/* 驱动描述保持只读，链表和计数保存在核心分配的 driver_entry 中。 */
static LIST_HEAD(driver_list);
static struct kmem_cache driver_cache;
static uint32_t driver_total, bus_driver_total;

/* 同名驱动可以共存，注册和绑定都以描述对象的地址为准。 */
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
	return NULL;
}

/* 驱动注册与绑定 */

static int add_entry_locked(const struct device_driver *driver)
{
	struct driver_entry *entry;

	if (driver->bus) {
		if (bus_driver_total >= MAX_BUS_DRIVERS)
			return DEVICE_ERR_NO_SPACE;
	} else if (driver_total - bus_driver_total >= MAX_DEVICE_DRIVERS) {
		return DEVICE_ERR_NO_SPACE;
	}

	entry = registry_alloc_locked(&driver_cache, "driver_entry",
				      sizeof(*entry));
	if (!entry)
		return DEVICE_ERR_NO_SPACE;
	entry->driver = driver;
	entry->device_count = 0;
	INIT_LIST_HEAD(&entry->devices);
	list_add_tail(&entry->node, &driver_list);
	driver_total++;
	if (driver->bus)
		bus_driver_total++;
	return 0;
}

int driver_register(const struct device_driver *driver)
{
	uint32_t flags;
	int error;

	if (!driver || !driver->name || !*driver->name)
		return DEVICE_ERR_INVALID;
	if (driver->bus && !bus_registered(driver->bus))
		return DEVICE_ERR_INVALID;

	flags = local_irq_save();
	if (driver_lookup_locked(driver)) {
		local_irq_restore(flags);
		return 0;
	}
	error = add_entry_locked(driver);
	local_irq_restore(flags);
	if (error)
		return error;
	/* 驱动后到时，补查已发布且等待匹配的总线设备。 */
	if (driver->bus)
		bus_probe_driver(driver);
	return 0;
}

/* 直接绑定或总线探测成功后调用，每个设备只加入一次驱动链表。 */
void driver_bind_locked(struct device *dev, const struct device_driver *driver)
{
	struct driver_entry *entry = driver_lookup_locked(driver);

	dev->driver = driver;
	list_add_tail(&dev->driver_node, &entry->devices);
	entry->device_count++;
}

/* 驱动查询与计数 */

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

/* 按名称查询返回最早注册的同名驱动。 */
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

uint32_t driver_count(void)
{
	uint32_t flags = local_irq_save();
	uint32_t count = driver_total;

	local_irq_restore(flags);
	return count;
}

uint32_t device_count_by_driver(const struct device_driver *driver)
{
	uint32_t flags = local_irq_save();
	const struct driver_entry *entry = driver_lookup_locked(driver);
	uint32_t count = entry ? entry->device_count : 0;

	local_irq_restore(flags);
	return count;
}

/* 驱动按注册顺序遍历，驱动下的设备按成功绑定的顺序遍历。 */
int driver_for_each(void *data,
		    int (*visit)(const struct device_driver *, void *))
{
	struct registry_walk walk;
	struct list_head *pos;
	uint32_t flags;

	if (!visit)
		return DEVICE_ERR_INVALID;
	flags = local_irq_save();
	walk = registry_walk_locked(&driver_list);
	local_irq_restore(flags);

	while ((pos = registry_next(&walk))) {
		struct driver_entry *entry =
			list_entry(pos, struct driver_entry, node);
		int error = visit(entry->driver, data);

		if (error)
			return error;
	}
	return 0;
}

int driver_for_each_device(const struct device_driver *driver, void *data,
			   int (*visit)(struct device *, void *))
{
	struct driver_entry *entry;
	struct registry_walk walk;
	struct list_head *pos;
	uint32_t flags;

	if (!driver || !visit)
		return DEVICE_ERR_INVALID;
	flags = local_irq_save();
	entry = driver_lookup_locked(driver);
	if (!entry) {
		local_irq_restore(flags);
		return DEVICE_ERR_INVALID;
	}
	walk = registry_walk_locked(&entry->devices);
	local_irq_restore(flags);

	while ((pos = registry_next(&walk))) {
		struct device *dev =
			list_entry(pos, struct device, driver_node);
		int error = visit(dev, data);

		if (error)
			return error;
	}
	return 0;
}

#include "device_internal.h"
#include "driver_internal.h"
#include <common.h>
#include <irqflags.h>
#include <list.h>

/* 总线注册表。多个设备和驱动可以共享同一个只读总线描述。 */
struct bus_entry {
	const struct bus_type *bus;
	struct list_head node;
};

static LIST_HEAD(bus_list);
static struct kmem_cache bus_cache;
static uint32_t bus_total;

static const struct bus_type *find_locked(const char *name)
{
	struct list_head *pos;

	__list_for_each(pos, &bus_list) {
		struct bus_entry *entry =
			list_entry(pos, struct bus_entry, node);

		if (streq(entry->bus->name, name))
			return entry->bus;
	}
	return NULL;
}

/* 总线注册与查询 */

int bus_register(const struct bus_type *bus)
{
	const struct bus_type *existing;
	struct bus_entry *entry;
	uint32_t flags;
	int error = 0;

	if (!bus || !bus->name || !*bus->name || !bus->match || !bus->probe)
		return DEVICE_ERR_INVALID;

	flags = local_irq_save();
	existing = find_locked(bus->name);
	if (existing) {
		error = existing == bus ? 0 : DEVICE_ERR_EXISTS;
		goto out;
	}
	if (bus_total >= MAX_BUSES) {
		error = DEVICE_ERR_NO_SPACE;
		goto out;
	}
	entry = registry_alloc_locked(&bus_cache, "bus_entry", sizeof(*entry));
	if (!entry) {
		error = DEVICE_ERR_NO_SPACE;
		goto out;
	}
	entry->bus = bus;
	list_add_tail(&entry->node, &bus_list);
	bus_total++;
out:
	local_irq_restore(flags);
	return error;
}

const struct bus_type *bus_find(const char *name)
{
	const struct bus_type *bus;
	uint32_t flags;

	if (!name)
		return 0;
	flags = local_irq_save();
	bus = find_locked(name);
	local_irq_restore(flags);
	return bus;
}

int bus_registered(const struct bus_type *bus)
{
	return bus && bus_find(bus->name) == bus;
}

/* 启动时串行匹配驱动。probe 可以注册子设备，应在注册表临界区外调用。 */
static void try_bind(struct device *dev, const struct device_driver *driver)
{
	uint32_t flags;
	int error;

	if (dev->state != DEVICE_REGISTERED || dev->bus != driver->bus ||
	    !dev->bus->match(dev, driver))
		return;

	/* 嵌套注册触发新一轮匹配时，跳过正在探测的设备。 */
	dev->state = DEVICE_PROBING;
	error = dev->bus->probe(dev, driver);

	flags = local_irq_save();
	dev->probe_error = error;
	if (error) {
		/* 保留失败原因，允许后续候选驱动继续尝试。 */
		dev->state = DEVICE_REGISTERED;
	} else {
		driver_bind_locked(dev, driver);
		dev->state = DEVICE_ACTIVE;
	}
	local_irq_restore(flags);
}

/* 设备后到时遍历已有驱动，首次成功绑定后停止。 */
static int probe_candidate(const struct device_driver *driver, void *data)
{
	struct device *dev = data;

	try_bind(dev, driver);
	return dev->state == DEVICE_ACTIVE;
}

void bus_probe_device(struct device *dev)
{
	driver_for_each(dev, probe_candidate);
}

/* 驱动后到时遍历已有设备，一个驱动可以绑定多个设备。 */
static int probe_existing(struct device *dev, void *data)
{
	const struct device_driver *const *driver = data;

	try_bind(dev, *driver);
	return 0;
}

void bus_probe_driver(const struct device_driver *driver)
{
	/* 本轮只处理原有设备，新发布的子设备会自行匹配该驱动。 */
	device_for_each(&driver, probe_existing);
}

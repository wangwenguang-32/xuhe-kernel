#include "device_internal.h"
#include "driver_internal.h"
#include <common.h>
#include <irqflags.h>
#include <list.h>

/* 启动期间在单核上串行注册。设备由创建者持有，发布后常驻。 */
static LIST_HEAD(device_list);
static uint32_t device_total;
static uint32_t hardware_total;

/* 内部查询。调用者已关闭本地中断。 */
static struct device *device_find_by_name_locked(const char *name)
{
	struct list_head *pos;

	__list_for_each(pos, &device_list) {
		struct device *dev = list_entry(pos, struct device, node);

		if (streq(name, dev->name))
			return dev;
	}
	return NULL;
}

/* 比较内嵌节点的地址，防止结构体副本被当作已注册的原对象。 */
static int device_registered_locked(const struct device *dev)
{
	struct list_head *pos;

	if (!dev)
		return 0;
	__list_for_each(pos, &device_list) {
		if (pos == &dev->node)
			return 1;
	}
	return 0;
}

/* 注册前检查 */

static int device_name_valid(const char *name)
{
	if (!name || !*name || streq(name, ".") || streq(name, ".."))
		return 0;
	for (; *name; name++)
		if (*name == '/')
			return 0;
	return 1;
}

static int device_validate_locked(const struct device *dev)
{
	/* 父设备可以仍在 probe 中，只要已发布就能挂接子设备。 */
	if (dev->state != DEVICE_NEW || dev->node.next || dev->node.prev ||
	    (dev->parent && !device_registered_locked(dev->parent)))
		return DEVICE_ERR_INVALID;

	/* 总线设备等待匹配，其他设备要求创建者预先指定已注册的驱动。 */
	if (dev->bus) {
		if (dev->driver || !bus_registered(dev->bus))
			return DEVICE_ERR_INVALID;
		if (hardware_total >= MAX_BUS_DEVICES)
			return DEVICE_ERR_NO_SPACE;
	} else {
		if (!driver_registered(dev->driver) || dev->driver->bus)
			return DEVICE_ERR_INVALID;
		if (device_total - hardware_total >= MAX_DEVICES)
			return DEVICE_ERR_NO_SPACE;
	}
	return 0;
}

/* 发布设备。先完成所有可能失败的检查和分配，再一次性建立各条链表关系。 */
static void device_publish_locked(struct device *dev)
{
	INIT_LIST_HEAD(&dev->children);
	if (dev->parent)
		list_add_tail(&dev->sibling, &dev->parent->children);
	if (dev->dev_class)
		class_attach_locked(dev);

	dev->probe_error = 0;
	if (dev->bus) {
		hardware_total++;
		dev->state = DEVICE_REGISTERED;
	} else {
		driver_bind_locked(dev, dev->driver);
		dev->state = DEVICE_ACTIVE;
	}
	list_add_tail(&dev->node, &device_list);
	device_total++;
}

int device_register(struct device *dev)
{
	struct device *existing;
	uint32_t flags;
	int error;

	if (!dev || !device_name_valid(dev->name))
		return DEVICE_ERR_INVALID;
	flags = local_irq_save();
	/* 同一对象可重复注册，已绑定的总线设备无需再次校验或探测。 */
	existing = device_find_by_name_locked(dev->name);
	if (existing) {
		error = existing == dev ? 0 : DEVICE_ERR_EXISTS;
		goto out;
	}
	error = device_validate_locked(dev);
	if (error)
		goto out;
	if (dev->dev_class) {
		error = device_class_register(dev->dev_class);
		if (error)
			goto out;
	}
	device_publish_locked(dev);
	local_irq_restore(flags);

	/* probe 可能立即注册子设备，先发布父设备并恢复调用者的中断状态。 */
	if (dev->bus)
		bus_probe_device(dev);
	return 0;
out:
	local_irq_restore(flags);
	return error;
}

/* 设备查询与计数 */

int device_registered(const struct device *dev)
{
	uint32_t flags = local_irq_save();
	int registered = device_registered_locked(dev);

	local_irq_restore(flags);
	return registered;
}

struct device *device_find(const char *name)
{
	struct device *dev;
	uint32_t flags;

	if (!name)
		return NULL;
	flags = local_irq_save();
	dev = device_find_by_name_locked(name);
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

/* 分区扫描用此值检查整批分区的空间。总线硬件占用独立配额。 */
uint32_t device_class_slots_free(void)
{
	uint32_t flags = local_irq_save();
	uint32_t slots = MAX_DEVICES - (device_total - hardware_total);

	local_irq_restore(flags);
	return slots;
}

/* 按发布顺序遍历全部设备或直接子设备。回调返回非零值即停止。 */
int device_for_each(void *data, int (*visit)(struct device *, void *))
{
	struct registry_walk walk;
	struct list_head *pos;
	uint32_t flags;

	if (!visit)
		return DEVICE_ERR_INVALID;
	flags = local_irq_save();
	walk = registry_walk_locked(&device_list);
	local_irq_restore(flags);

	while ((pos = registry_next(&walk))) {
		int error = visit(list_entry(pos, struct device, node), data);

		if (error)
			return error;
	}
	return 0;
}

int device_for_each_child(const struct device *parent, void *data,
			  int (*visit)(struct device *, void *))
{
	struct registry_walk walk;
	struct list_head *pos;
	uint32_t flags;

	if (!visit)
		return DEVICE_ERR_INVALID;
	flags = local_irq_save();
	if (!device_registered_locked(parent)) {
		local_irq_restore(flags);
		return DEVICE_ERR_INVALID;
	}
	walk = registry_walk_locked(&parent->children);
	local_irq_restore(flags);

	/* children 是父设备的链表头，sibling 是每个子设备的挂接节点。 */
	while ((pos = registry_next(&walk))) {
		int error =
			visit(list_entry(pos, struct device, sibling), data);

		if (error)
			return error;
	}
	return 0;
}

#include "device_internal.h"
#include <common.h>
#include <irqflags.h>
#include <list.h>

/* node 将类别挂入全局链表，devices 保存该类别下的设备。 */
struct class_entry {
	const struct device_class *cls;
	struct list_head devices;
	uint32_t count;
	struct list_head node;
};

static LIST_HEAD(class_list);
static struct kmem_cache class_cache;
static uint32_t class_total;

/* 类别查询。按名称检查冲突，访问成员时还要核对描述对象的地址。 */
static struct class_entry *find_locked(const char *name)
{
	struct list_head *pos;

	__list_for_each(pos, &class_list) {
		struct class_entry *entry =
			list_entry(pos, struct class_entry, node);

		if (streq(entry->cls->name, name))
			return entry;
	}
	return NULL;
}

static struct class_entry *entry_locked(const struct device_class *cls)
{
	struct class_entry *entry;

	if (!cls || !cls->name)
		return NULL;
	entry = find_locked(cls->name);
	return entry && entry->cls == cls ? entry : NULL;
}

/* 类别注册与设备挂接 */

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
		goto out;
	}
	if (class_total >= MAX_DEVICE_CLASSES) {
		error = DEVICE_ERR_NO_SPACE;
		goto out;
	}
	entry = registry_alloc_locked(&class_cache, "class_entry",
				      sizeof(*entry));
	if (!entry) {
		error = DEVICE_ERR_NO_SPACE;
		goto out;
	}
	entry->cls = cls;
	entry->count = 0;
	INIT_LIST_HEAD(&entry->devices);
	list_add_tail(&entry->node, &class_list);
	class_total++;
out:
	local_irq_restore(flags);
	return error;
}

/* 发布设备前已登记类别。尚未绑定驱动的设备也可以是类别成员。 */
void class_attach_locked(struct device *dev)
{
	struct class_entry *entry = entry_locked(dev->dev_class);

	list_add_tail(&dev->class_node, &entry->devices);
	entry->count++;
}

/* 公开查询与计数 */

const struct device_class *device_class_find(const char *name)
{
	uint32_t flags = local_irq_save();
	struct class_entry *entry = name ? find_locked(name) : 0;

	local_irq_restore(flags);
	return entry ? entry->cls : 0;
}

uint32_t device_count_by_class(const struct device_class *cls)
{
	uint32_t flags = local_irq_save();
	struct class_entry *entry = entry_locked(cls);
	uint32_t count = entry ? entry->count : 0;

	local_irq_restore(flags);
	return count;
}

/* 只遍历当前类别的成员，使用设备内嵌的 class_node。 */
int class_for_each_device(const struct device_class *cls, void *data,
			  int (*visit)(struct device *, void *))
{
	struct class_entry *entry;
	struct registry_walk walk;
	struct list_head *pos;
	uint32_t flags;

	if (!visit)
		return DEVICE_ERR_INVALID;
	flags = local_irq_save();
	entry = entry_locked(cls);
	if (!entry) {
		local_irq_restore(flags);
		return DEVICE_ERR_INVALID;
	}
	walk = registry_walk_locked(&entry->devices);
	local_irq_restore(flags);

	while ((pos = registry_next(&walk))) {
		struct device *dev = list_entry(pos, struct device, class_node);
		int error = visit(dev, data);

		if (error)
			return error;
	}
	return 0;
}

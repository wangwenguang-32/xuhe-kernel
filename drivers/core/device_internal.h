#ifndef XUHE_DEVICE_INTERNAL_H
#define XUHE_DEVICE_INTERNAL_H

#include <device.h>
#include <list.h>
#include <slab.h>

/* 首次注册时，在关闭本地中断的临界区内初始化对应的 Slab 缓存。
 * 登记项常驻，调用者负责初始化新分配的对象。 */
static inline void *registry_alloc_locked(struct kmem_cache *cache,
					  const char *name, uint32_t size)
{
	if (!cache->object_size && kmem_cache_init(cache, name, size, 8))
		return 0;
	return kmem_cache_alloc(cache);
}

/* 注册表只在尾部追加，已有节点不会移除。关中断时记录首尾节点，
 * 恢复中断后遍历到原尾节点为止，避免重复处理回调中新注册的对象。 */
struct registry_walk {
	struct list_head *next;
	struct list_head *last;
};

static inline struct registry_walk
registry_walk_locked(const struct list_head *head)
{
	return (struct registry_walk){
		.next = list_empty(head) ? 0 : head->next,
		.last = head->prev,
	};
}

static inline struct list_head *registry_next(struct registry_walk *walk)
{
	struct list_head *node = walk->next;

	if (node)
		walk->next = node == walk->last ? 0 : node->next;
	return node;
}

/* 设备和驱动都可能先注册。后注册的一方在退出临界区后发起匹配。 */
void bus_probe_device(struct device *dev);
void bus_probe_driver(const struct device_driver *driver);

/* 与设备发布共用临界区，调用前必须已注册 dev->dev_class。 */
void class_attach_locked(struct device *dev);

#endif

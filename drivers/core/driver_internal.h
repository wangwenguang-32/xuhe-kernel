#ifndef XUHE_DRIVER_INTERNAL_H
#define XUHE_DRIVER_INTERNAL_H

#include <device.h>

/* 驱动描述由驱动提供，核心维护已绑定设备的数量和链表。 */
struct driver_entry {
	const struct device_driver *driver;
	uint32_t device_count;
	struct list_head devices; /* 以 device.driver_node 串联已绑定设备。 */
	struct list_head node;    /* 挂入全局 driver_list。 */
};

/* 调用前必须已注册驱动并关闭本地中断。 */
void driver_bind_locked(struct device *dev, const struct device_driver *driver);

#endif

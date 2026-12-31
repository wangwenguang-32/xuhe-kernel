#ifndef XUHE_DRIVER_INTERNAL_H
#define XUHE_DRIVER_INTERNAL_H

#include <device.h>

/* Descriptors stay read-only. The core owns both lists and all counters. */
struct driver_entry {
	const struct device_driver *driver;
	uint32_t device_count;
	struct list_head devices;
	struct list_head node;
};

/* Call only with a registered driver and local IRQs disabled. */
void driver_bind_locked(struct device *dev, const struct device_driver *driver);

#endif

#ifndef XUHE_PLATFORM_H
#define XUHE_PLATFORM_H

#include <device.h>

extern const struct bus_type platform_bus_type;

/* The board supplies an instance name and the driver name it requires. */
struct platform_device {
	struct device dev;
	const char *compatible;
};

struct platform_driver {
	struct device_driver driver;
	int (*probe)(struct platform_device *device);
};

/* Initialize the bus before registering devices or drivers. */
int platform_bus_init(void);
int platform_register_device(struct platform_device *device);
int platform_register_driver(const struct platform_driver *driver);

#endif

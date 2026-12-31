#ifndef XUHE_DRIVER_H
#define XUHE_DRIVER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_DEVICE_DRIVERS 48U

struct bus_type;
struct device;

/* Permanent descriptors. A driver can provide several classes of devices. */
struct device_driver {
	const char *name;
	const char *description;
	const struct bus_type *bus;
};

/* Register before publishing a non-bus device. Bus drivers also probe
 * matching devices that have already appeared. Registration is permanent. */
int driver_register(const struct device_driver *driver);
/* Check the exact descriptor, even when several drivers share a name. */
int driver_registered(const struct device_driver *driver);
const struct device_driver *driver_find(const char *name);
const struct device_driver *driver_get(uint32_t index);
uint32_t driver_count(void);

/* Driver-local indices follow successful binding order. */
struct device *device_get_by_driver(const struct device_driver *driver,
				    uint32_t index);
uint32_t device_count_by_driver(const struct device_driver *driver);

#ifdef __cplusplus
}
#endif
#endif

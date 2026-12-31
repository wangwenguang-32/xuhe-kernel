#ifndef XUHE_BUS_H
#define XUHE_BUS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_BUSES 8U
#define MAX_BUS_DRIVERS 32U
#define MAX_BUS_DEVICES 320U

struct device;
struct device_driver;

/* Bus adapters supply matching rules and call their typed probe. Both
 * callbacks run with the caller's IRQ state. Only probe may publish children.
 * Drivers must finish fallible setup before publishing their first child. */
struct bus_type {
	const char *name;
	int (*match)(const struct device *dev, const struct device_driver *driver);
	int (*probe)(struct device *dev, const struct device_driver *driver);
};

/* Register the bus before adding drivers or devices. Reusing the same
 * descriptor is safe. A different descriptor must use a different name. */
int bus_register(const struct bus_type *bus);
int bus_registered(const struct bus_type *bus);
const struct bus_type *bus_find(const char *name);
/* Bus adapters register unbound hardware with a registered bus.
 * Success means published. Binding status lives in state and probe_error. */
int bus_register_device(struct device *dev);

#ifdef __cplusplus
}
#endif
#endif

#ifndef XUHE_USB_BUS_H
#define XUHE_USB_BUS_H

#include <device.h>

extern const struct bus_type usb_bus_type;

/* A host controller supplies a decoded device descriptor and a stable name.
 * This adapter matches whole devices by vendor/product, not interfaces. */
struct usb_device {
	struct device dev;
	uint16_t vendor_id;
	uint16_t product_id;
};

struct usb_driver {
	struct device_driver driver;
	uint16_t vendor_id;
	uint16_t product_id;
	int (*probe)(struct usb_device *device);
};

/* Initialize the bus before registering devices or drivers. */
int usb_bus_init(void);
int usb_register_device(struct usb_device *device);
int usb_register_driver(const struct usb_driver *driver);

#endif

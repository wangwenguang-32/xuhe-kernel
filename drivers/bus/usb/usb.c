#include <usb_bus.h>
#include <container_of.h>

static int usb_match(const struct device *dev, const struct device_driver *drv)
{
	const struct usb_device *device =
		container_of(dev, struct usb_device, dev);
	const struct usb_driver *driver =
		container_of(drv, struct usb_driver, driver);

	return device->vendor_id == driver->vendor_id &&
	       device->product_id == driver->product_id;
}

static int usb_probe(struct device *dev, const struct device_driver *drv)
{
	const struct usb_driver *driver =
		container_of(drv, struct usb_driver, driver);

	return driver->probe(container_of(dev, struct usb_device, dev));
}

const struct bus_type usb_bus_type = {
	.name = "usb",
	.match = usb_match,
	.probe = usb_probe,
};

int usb_bus_init(void)
{
	return bus_register(&usb_bus_type);
}

int usb_register_device(struct usb_device *device)
{
	const struct bus_type *previous;
	int error;

	if (!device ||
	    (device->dev.bus && device->dev.bus != &usb_bus_type))
		return DEVICE_ERR_INVALID;
	previous = device->dev.bus;
	device->dev.bus = &usb_bus_type;
	error = bus_register_device(&device->dev);
	if (error)
		device->dev.bus = previous;
	return error;
}

int usb_register_driver(const struct usb_driver *driver)
{
	if (!driver || driver->driver.bus != &usb_bus_type || !driver->probe)
		return DEVICE_ERR_INVALID;
	return driver_register(&driver->driver);
}

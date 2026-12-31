#include <platform.h>
#include <container_of.h>
#include <common.h>

static int platform_match(const struct device *dev, const struct device_driver *drv)
{
	const struct platform_device *device =
		container_of(dev, struct platform_device, dev);

	return streq(device->compatible, drv->name);
}

static int platform_probe(struct device *dev, const struct device_driver *drv)
{
	const struct platform_driver *driver =
		container_of(drv, struct platform_driver, driver);

	return driver->probe(container_of(dev, struct platform_device, dev));
}

const struct bus_type platform_bus_type = {
	.name = "platform",
	.match = platform_match,
	.probe = platform_probe,
};

int platform_bus_init(void)
{
	return bus_register(&platform_bus_type);
}

int platform_register_device(struct platform_device *device)
{
	const struct bus_type *previous;
	int error;

	if (!device || !device->compatible || !*device->compatible ||
	    (device->dev.bus && device->dev.bus != &platform_bus_type))
		return DEVICE_ERR_INVALID;
	previous = device->dev.bus;
	device->dev.bus = &platform_bus_type;
	error = bus_register_device(&device->dev);
	if (error)
		device->dev.bus = previous;
	return error;
}

int platform_register_driver(const struct platform_driver *driver)
{
	if (!driver || driver->driver.bus != &platform_bus_type || !driver->probe)
		return DEVICE_ERR_INVALID;
	return driver_register(&driver->driver);
}

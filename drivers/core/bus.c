#include "device_internal.h"
#include "driver_internal.h"
#include <common.h>
#include <irqflags.h>

static const struct bus_type *buses[MAX_BUSES];
static uint32_t bus_total;

static const struct bus_type *find_locked(const char *name)
{
	for (uint32_t i = 0; i < bus_total; i++)
		if (streq(buses[i]->name, name))
			return buses[i];
	return 0;
}

int bus_register(const struct bus_type *bus)
{
	const struct bus_type *existing;
	uint32_t flags;
	int error = 0;

	if (!bus || !bus->name || !*bus->name || !bus->match || !bus->probe)
		return DEVICE_ERR_INVALID;

	flags = local_irq_save();
	existing = find_locked(bus->name);
	if (existing)
		error = existing == bus ? 0 : DEVICE_ERR_EXISTS;
	else if (bus_total == MAX_BUSES)
		error = DEVICE_ERR_NO_SPACE;
	else
		buses[bus_total++] = bus;
	local_irq_restore(flags);
	return error;
}

const struct bus_type *bus_find(const char *name)
{
	const struct bus_type *bus;
	uint32_t flags;

	if (!name)
		return 0;
	flags = local_irq_save();
	bus = find_locked(name);
	local_irq_restore(flags);
	return bus;
}

int bus_registered(const struct bus_type *bus)
{
	return bus && bus_find(bus->name) == bus;
}

/* Only boot code registers devices and drivers. Callbacks may register
 * children, so never hold the registry IRQ guard across match or probe. */
static void try_bind(struct device *dev, const struct device_driver *driver)
{
	uint32_t flags;
	int error;

	if (dev->state != DEVICE_REGISTERED || dev->bus != driver->bus ||
	    !dev->bus->match(dev, driver))
		return;

	dev->state = DEVICE_PROBING;
	error = dev->bus->probe(dev, driver);

	flags = local_irq_save();
	dev->probe_error = error;
	if (error) {
		dev->state = DEVICE_REGISTERED;
	} else {
		driver_bind_locked(dev, driver);
		dev->state = DEVICE_ACTIVE;
	}
	local_irq_restore(flags);
}

void bus_probe_device(struct device *dev)
{
	const struct device_driver *driver;

	for (uint32_t i = 0; (driver = driver_get(i)); i++) {
		try_bind(dev, driver);
		if (dev->state == DEVICE_ACTIVE)
			break;
	}
}

/* New devices published from a probe already see this driver. */
void bus_probe_driver(const struct device_driver *driver)
{
	uint32_t count = device_count();

	for (uint32_t i = 0; i < count; i++)
		try_bind(device_get(i), driver);
}

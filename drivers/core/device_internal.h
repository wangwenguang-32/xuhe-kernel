#ifndef XUHE_DEVICE_INTERNAL_H
#define XUHE_DEVICE_INTERNAL_H

#include <device.h>

/* Called during serialized boot registration. Probe outside the IRQ guard. */
void bus_probe_device(struct device *dev);
void bus_probe_driver(const struct device_driver *driver);

/* Class membership is committed together with registry publication. */
void class_attach_locked(struct device *dev, const struct device_class *cls);

#endif

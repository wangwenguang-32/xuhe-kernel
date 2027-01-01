#ifndef XUHE_CHAR_INTERNAL_H
#define XUHE_CHAR_INTERNAL_H

#include <char_device.h>

struct device_number_plan;

int char_device_registered(const char_device_t *dev);

/* Disable local interrupts for _locked calls and across prepare/commit. */
int char_device_registered_locked(const char_device_t *dev);
int char_registry_prepare_locked(const struct device_driver *driver,
				 struct device_number_plan *plan);
void char_registry_commit_locked(char_device_t *dev, const char *name,
				 const struct device_number_plan *plan);
void char_registry_remove_locked(char_device_t *dev);

#endif

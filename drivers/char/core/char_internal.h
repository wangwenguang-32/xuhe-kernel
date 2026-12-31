#ifndef XUHE_CHAR_INTERNAL_H
#define XUHE_CHAR_INTERNAL_H

#include <char_device.h>

struct device_number_plan;

int char_device_registered(const char_device_t *dev);
int char_prepare_id_locked(const struct device_driver *driver,
			   struct device_number_plan *plan);
void char_insert_locked(char_device_t *dev, const char *name,
			const struct device_number_plan *plan);

#endif

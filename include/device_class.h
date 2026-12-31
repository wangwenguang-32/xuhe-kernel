#ifndef XUHE_DEVICE_CLASS_H
#define XUHE_DEVICE_CLASS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_DEVICE_CLASSES 16U

struct device;

/* Class descriptors and names live for the whole boot. Identity is by
 * descriptor address. Different classes must use distinct names. */
struct device_class {
	const char *name;
};

int device_class_register(const struct device_class *cls);
const struct device_class *device_class_find(const char *name);
struct device *device_get_by_class(const struct device_class *cls, uint32_t index);
uint32_t device_count_by_class(const struct device_class *cls);

#ifdef __cplusplus
}
#endif
#endif

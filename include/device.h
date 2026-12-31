#ifndef XUHE_DEVICE_H
#define XUHE_DEVICE_H

#include <stdint.h>
#include <list_types.h>
#include <bus.h>
#include <driver.h>
#include <device_class.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Separate capacity for class devices and bus hardware. */
#define MAX_DEVICES 48U

#define DEVICE_ERR_INVALID -1
#define DEVICE_ERR_EXISTS -5
#define DEVICE_ERR_NO_SPACE -6
#define DEVICE_ERR_BUSY -7

enum device_state {
	DEVICE_NEW,
	DEVICE_REGISTERED, /* Published, waiting for a matching driver. */
	DEVICE_PROBING,
	DEVICE_ACTIVE,
};

/* Drivers own these objects independently of any I/O interfaces.
 * Start with zeroed core fields. Objects live for this boot.
 * A parent must already be published, possibly still in its probe. */
struct device {
	const char *name;
	const struct device_driver *driver;
	void *private_data;
	struct device *parent;
	const struct bus_type *bus;
	/* Core-owned fields. */
	const struct device_class *dev_class;
	enum device_state state;
	int probe_error;
	uint32_t registry_index;
	struct list_head driver_node;
	struct list_head class_node;
	struct list_head children;
	struct list_head sibling;
};

/* Publish a non-bus device with a previously registered driver.
 * The class is registered on demand. It does not create a /dev node. */
int device_register(struct device *dev, const struct device_class *cls);
int device_registered(const struct device *dev);
/* Room for new non-bus objects during serialized boot discovery. */
uint32_t device_class_slots_free(void);

/* Borrowed pointers remain valid for the entire boot. Names are global.
 * The enumeration index follows registration order. */
struct device *device_find(const char *name);
struct device *device_get(uint32_t index);
uint32_t device_count(void);
struct device *device_get_child(const struct device *parent, uint32_t index);

#ifdef __cplusplus
}
#endif
#endif

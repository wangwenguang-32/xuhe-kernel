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

/* Separate capacity for directly bound devices and bus hardware. */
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
	void *private_data;

	struct device *parent;
	const struct bus_type *bus;
	const struct device_class *dev_class;
	const struct device_driver *driver;

	enum device_state state;
	int probe_error;

	struct list_head node;        /* Global publication order. */
	struct list_head driver_node; /* Binding order within this driver. */
	struct list_head class_node;  /* Membership in the optional class. */
	struct list_head children;    /* Head of the direct child list. */
	struct list_head sibling;     /* Link into parent->children. */
};

/* Set name, optional parent and optional dev_class before registration.
 * Bus devices start unbound. Other devices require a registered direct driver.
 * Registration is permanent. A successful publication may still await probe. */
int device_register(struct device *dev);

/* Membership checks use object identity. Names are unique across all buses. */
int device_registered(const struct device *dev);
struct device *device_find(const char *name);
uint32_t device_count(void);

/* Room for new non-bus objects during serialized boot discovery. */
uint32_t device_class_slots_free(void);

/* Visit in publication order up to the original tail, with caller IRQ state.
 * Return the first nonzero callback result, or zero after a complete walk. */
int device_for_each(void *data, int (*visit)(struct device *, void *));
int device_for_each_child(const struct device *parent, void *data,
			  int (*visit)(struct device *, void *));

#ifdef __cplusplus
}
#endif
#endif

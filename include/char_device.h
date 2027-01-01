#ifndef XUHE_CHAR_DEVICE_H
#define XUHE_CHAR_DEVICE_H

#include <device_id.h>
#include <list_types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CHAR_ERR_INVALID -1
#define CHAR_ERR_NO_DEVICE -2
#define CHAR_ERR_UNSUPPORTED -3
#define CHAR_ERR_AGAIN -4
#define CHAR_ERR_EXISTS -5
#define CHAR_ERR_NO_SPACE -6
#define CHAR_ERR_BUSY -7
#define CHAR_ERR_OVERFLOW -8

#define MAX_CHAR_DEVICES 32U

struct device;
struct device_driver;
extern const struct device_class char_class;
typedef struct char_device char_device_t;

typedef struct {
	int32_t (*read)(char_device_t *, void *buffer, uint32_t count);
	int32_t (*write)(char_device_t *, const void *buffer, uint32_t count);
} char_operations_t;

struct char_device {
	struct device *owner;
	const char *name; /* /dev name, defaults to owner->name. */
	const char_operations_t *operations;
	void *private_data;

	/* Owned by the character registry. Zero before registration. */
	device_id_t device_id;
	struct list_head node;	      /* Interface registration order. */
	struct list_head region_node; /* Same major number. */
	uint32_t ref_count; /* Open handles and other long-lived users. */
};

/* Attach to an active owner. Multiple interfaces may share one owner.
 * Keep the interface, name and operations valid until detached. */
int char_register(char_device_t *device);
/* Publish a new char-class owner and its first interface.
 * Register owner->driver first. */
int char_publish(char_device_t *device);
/* Detach an idle interface only. Its owner remains in the device model. */
int char_unregister(char_device_t *device);

/* Initialize this namespace after the heap and before reserving numbers. */
int char_registry_init(void);

/* Required before the first interface. Major 0 requests a free
 * major. The result is the first ID in the range, or DEVICE_ID_INVALID.
 * A reservation stays in effect until released with no attached interfaces. */
device_id_t char_device_region_reserve(const struct device_driver *driver,
				       uint32_t major, uint32_t first_minor,
				       uint32_t count);
int char_device_region_release(const struct device_driver *driver);

/* Lookups and enumeration return borrowed pointers. */
char_device_t *char_device_find(const char *name);
char_device_t *char_device_lookup(device_id_t id);

/* Enumeration indices follow registration order and are not IDs. */
char_device_t *char_device_get(uint32_t index);
uint32_t char_device_count(void);

/* A successful get_ref prevents detachment until the matching put_ref. */
int char_device_get_ref(char_device_t *device);
void char_device_put_ref(char_device_t *device);

/* Kernel buffers only. Return the number of bytes transferred (possibly
 * short) or a negative error. Zero-byte requests on valid devices return 0.
 * A live nonblocking stream with no data returns CHAR_ERR_AGAIN. */
int32_t char_read_device(char_device_t *device, void *buffer, uint32_t count);
int32_t char_write_device(char_device_t *device, const void *buffer,
			  uint32_t count);

/* Resolve the ID and dispatch through the same device operations. */
int32_t char_read_id(device_id_t id, void *buffer, uint32_t count);
int32_t char_write_id(device_id_t id, const void *buffer, uint32_t count);

/* Compatibility names for the original ID-based calls. */
int32_t char_read(device_id_t id, void *buffer, uint32_t count);
int32_t char_write(device_id_t id, const void *buffer, uint32_t count);

#ifdef __cplusplus
}
#endif
#endif

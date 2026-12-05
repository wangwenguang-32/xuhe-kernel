#ifndef XUHE_CHAR_DEVICE_H
#define XUHE_CHAR_DEVICE_H
#include <device_id.h>
#define CHAR_ERR_INVALID -1
#define CHAR_ERR_NO_DEVICE -2
#define CHAR_ERR_UNSUPPORTED -3
#define CHAR_ERR_AGAIN -4
#define CHAR_ERR_EXISTS -5
#define CHAR_ERR_NO_SPACE -6
typedef struct char_device char_device_t;
typedef struct {
	int32_t (*read)(char_device_t *, void *buffer, uint32_t count);
	int32_t (*write)(char_device_t *, const void *buffer, uint32_t count);
} char_operations_t;
struct char_device {
	device_id_t device_id;
	const char *name;
	const char_operations_t *operations;
	void *private_data;
};
/* Registered objects, names and operation tables must remain valid and immutable.
 * No unregister/hotplug. Kernel buffers only, not unchecked user pointers.
 * Positive return is bytes transferred; negative is an error. Zero-length I/O
 * returns zero; a live nonblocking stream with no data returns AGAIN. */
/* Set device_id to DEVICE_ID_INVALID before first registration.
 * Success assigns it automatically; repeat registration is idempotent. */
int char_register(char_device_t *device);
char_device_t *char_device_lookup(device_id_t id);
char_device_t *char_device_find(const char *name);
char_device_t *char_device_get(uint32_t index);
uint32_t char_device_count(void);
int32_t char_read(device_id_t id, void *buffer, uint32_t count);
int32_t char_write(device_id_t id, const void *buffer, uint32_t count);
#endif

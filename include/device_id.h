#ifndef XUHE_DEVICE_ID_H
#define XUHE_DEVICE_ID_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A 16:16 number is local to its character or block namespace.
 * Major zero is reserved. A device node needs both type and number. */
typedef uint32_t device_id_t;

#define DEVICE_NUMBER_MAX 0xffffU
#define DEVICE_ID_INVALID 0U

static inline device_id_t device_id_make(uint32_t major, uint32_t minor)
{
	if (!major || major > DEVICE_NUMBER_MAX || minor > DEVICE_NUMBER_MAX)
		return DEVICE_ID_INVALID;
	return (major << 16) | minor;
}

static inline uint32_t device_id_major(device_id_t id)
{
	return id >> 16;
}

static inline uint32_t device_id_minor(device_id_t id)
{
	return id & DEVICE_NUMBER_MAX;
}

#ifdef __cplusplus
}
#endif
#endif

#ifndef XUHE_DEVICE_ID_H
#define XUHE_DEVICE_ID_H
#include <stdint.h>
/* Xuhe Kernel numbering, not Linux's dev_t ABI: 16-bit major + 16-bit minor.
 * Major zero is reserved. Components must be <= DEVICE_NUMBER_MAX. */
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
	return id & 0xffffU;
}
/* Block and character registries have separate number namespaces.
 * Majors are allocated per operations table; minors per registered device.
 * Partition relationships are stored in parent/start_lba, not encoded in IDs.
 */
#endif

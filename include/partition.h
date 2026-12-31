#ifndef XUHE_PARTITION_H
#define XUHE_PARTITION_H
#include <device_id.h>
/* Scan once, before mounting. Returns number registered, or negative error.
 * Each partition gets a distinct minor under the whole disk's major. */
int partition_scan_mbr(device_id_t disk_id);
#endif

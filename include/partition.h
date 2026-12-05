#ifndef XUHE_PARTITION_H
#define XUHE_PARTITION_H
#include <device_id.h>
/* Scan once, before mounting. Returns number registered, or negative error.
 * Partition device IDs are assigned by the block registry. */
int partition_scan_mbr(device_id_t disk_id);
#endif

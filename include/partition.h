#ifndef MYOS_PARTITION_H
#define MYOS_PARTITION_H
#include <device_id.h>
/* Scan once, before mounting. Returns number registered, or negative error.
 * Parent minor must be aligned to BLOCK_DISK_MINOR_STRIDE. */
int partition_scan_mbr(device_id_t disk_id);
#endif

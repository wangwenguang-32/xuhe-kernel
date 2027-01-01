#include <partition.h>
#include <device.h>
#include "../../device_number.h"
#include "../block_internal.h"
#include <mbr.h>

static struct {
	struct device owner;
	block_device_t device;
	char name[64];
} partitions[MAX_BLOCK_DEVICES];
static uint32_t partition_used;

static void make_partition_name(char *name, const char *disk,
				uint32_t length, uint32_t index)
{
	uint32_t j, suffix = length;

	for (j = 0; j < length; j++)
		name[j] = disk[j];
	/* sda -> sda1; names ending in digits retain a p separator. */
	if (disk[length - 1] >= '0' && disk[length - 1] <= '9')
		name[suffix++] = 'p';
	name[suffix++] = '1' + index;
	name[suffix] = 0;
}

int partition_scan_mbr(device_id_t disk_id)
{
	part_t entries[4];
	block_device_t *disk = blk_device_lookup(disk_id);
	uint32_t i, count = 0, length = 0;
	if (!disk || disk->parent || disk->partitions_scanned)
		return -1;
	while (disk->name[length])
		if (++length > 60)
			return -1;
	if (mbr_read(disk_id, entries))
		return -1;
	/* Refuse protective/hybrid tables until a GPT implementation is available. */
	for (i = 0; i < 4; i++)
		if (entries[i].type == 0xee)
			return -1;
	for (i = 0; i < 4; i++) {
		uint8_t type = entries[i].type;
		if (!type || type == 5 || type == 0x0f || type == 0x85)
			continue;
		if (partition_used + count == MAX_BLOCK_DEVICES)
			return -1;
		block_device_t *part =
			&partitions[partition_used + count].device;
		char *name = partitions[partition_used + count].name;
		make_partition_name(name, disk->name, length, i);
		*part = (block_device_t){0};
		part->owner = &partitions[partition_used + count].owner;
		*part->owner = (struct device){.name = name};
		part->sectors = entries[i].sector_count;
		part->sector_size = disk->sector_size;
		part->operations =
			disk->operations; /* Routing occurs before cache/backend. */
		part->parent = disk;
		part->start_lba = entries[i].start_lba;
		if (device_find(name) || device_node_check_name(name))
			return -1;
		count++;
	}
	if (count > blk_device_region_available(disk->owner->driver) ||
	    count > device_class_slots_free())
		return -1;
	/* All registrations are prevalidated; caller must serialize discovery. */
	for (i = 0; i < count; i++) {
		if (blk_publish(&partitions[partition_used].device))
			return -1;
		partition_used++;
	}
	disk->partitions_scanned = 1;
	return count;
}

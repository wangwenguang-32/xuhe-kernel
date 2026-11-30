#include <partition.h>
#include <block_device.h>
#include <mbr.h>

static struct {
	block_device_t device;
	char name[64];
} partitions[16];
static uint32_t partition_used;
static device_id_t scanned[16];
static uint32_t scanned_count;

int partition_scan_mbr(device_id_t disk_id)
{
	part_t entries[4];
	block_device_t *disk = blk_device_lookup(disk_id);
	uint32_t i, count = 0, length = 0, minor = device_id_minor(disk_id);
	if (!disk || disk->parent || minor % BLOCK_DISK_MINOR_STRIDE ||
	    scanned_count == 16)
		return -1;
	for (i = 0; i < scanned_count; i++)
		if (scanned[i] == disk_id)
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
		if (partition_used + count == 16)
			return -1;
		block_device_t *part =
			&partitions[partition_used + count].device;
		char *name = partitions[partition_used + count].name;
		for (uint32_t j = 0; j < length; j++)
			name[j] = disk->name[j];
		name[length] = 'p';
		name[length + 1] = '1' + i;
		name[length + 2] = 0;
		*part = (block_device_t){0};
		part->device_id =
			device_id_make(device_id_major(disk_id), minor + i + 1);
		part->name = name;
		part->sectors = entries[i].sector_count;
		part->sector_size = disk->sector_size;
		part->operations =
			disk->operations; /* Routing occurs before cache/backend. */
		part->parent = disk;
		part->start_lba = entries[i].start_lba;
		if (blk_device_lookup(part->device_id) || blk_device_find(name))
			return -1;
		count++;
	}
	if (blk_device_count() + count > 16)
		return -1;
	/* All registrations are prevalidated; caller must serialize discovery. */
	for (i = 0; i < count; i++)
		if (blk_register(&partitions[partition_used + i].device))
			return -1;
	partition_used += count;
	scanned[scanned_count++] = disk_id;
	return count;
}

#include <rootfs.h>
#include <boot_info.h>
#include <block_device.h>
#include <partition.h>
#include <ext2.h>
#include <vfs.h>
#include <printf.h>

static int ready;

static void print_available_devices(void)
{
	uint32_t count = blk_device_count(), i;

	printf("[rootfs] registered block devices: %u\n", count);
	for (i = 0; i < count; i++) {
		block_device_t *device = blk_device_get(i);

		if (!device)
			continue;
		printf("[rootfs] /dev/%s (%u:%u) %s\n", device->name,
		       device_id_major(device->device_id),
		       device_id_minor(device->device_id),
		       device->parent ? "partition" : "whole disk");
	}
}

int rootfs_init(void)
{
	block_device_t *disk, *root;
	char path[VFS_PATH_MAX];
	const char *name;
	uint32_t i, disks;
	int error;

	if (ready)
		return 0;
	error = boot_get_option("root", path, sizeof(path));
	if (error <= 0) {
		printf("[rootfs] pass one root=/dev/sda2 argument in GRUB\n");
		return VFS_ERR_INVALID;
	}
	name = "/dev/";
	for (i = 0; name[i]; i++) {
		if (path[i] != name[i])
			return VFS_ERR_INVALID;
	}
	name = path + i;
	if (!*name)
		return VFS_ERR_INVALID;
	for (i = 0; name[i]; i++) {
		if (name[i] == '/')
			return VFS_ERR_INVALID;
	}
	root = blk_device_find(name);
	if (!root) {
		/* Only enumerate devices present before partition registration. */
		disks = blk_device_count();
		for (i = 0; i < disks; i++) {
			disk = blk_device_get(i);
			if (!disk || disk->parent)
				continue;
			error = partition_scan_mbr(disk->device_id);
			if (error < 0)
				printf("[rootfs] MBR scan failed on %s: %d\n",
				       disk->name, error);
			root = blk_device_find(name);
			if (root)
				break;
		}
	}
	if (!root) {
		printf("[rootfs] device %s not found\n", path);
		print_available_devices();
		return VFS_ERR_NOT_FOUND;
	}
	error = ext2_mount("/", root->device_id);
	if (error) {
		printf("[rootfs] cannot mount %s as Ext2: %d\n",
		       root->name, error);
		return error;
	}
	error = vfs_init();
	if (error) {
		printf("[rootfs] /dev initialization failed: %d\n", error);
		return error;
	}
	/* Persist creation of /dev, if needed, before starting user tasks. */
	error = vfs_sync();
	if (error) {
		printf("[rootfs] initial sync failed: %d\n", error);
		return error;
	}
	printf("[rootfs] %s (%u:%u) mounted on / as Ext2 (rw)\n",
	       root->name, device_id_major(root->device_id),
	       device_id_minor(root->device_id));
	printf("[rootfs] DEVFS mounted on /dev\n");
	ready = 1;
	return 0;
}

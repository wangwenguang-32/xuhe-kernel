/* Registration must never allocate or fetch a superblock. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vfs.h>

/* This test mounts RAMFS directly and never initializes /dev. */
int devfs_mount(const char *path)
{
	(void)path;
	abort();
}

static int unexpected_get_sb(device_id_t device, uint32_t flags,
			     vfs_superblock_t **result)
{
	(void)device;
	(void)flags;
	(void)result;
	abort();
}

static file_system_type_t ext2 = {
	.name = "ext2",
	.get_sb = unexpected_get_sb,
};
static file_system_type_t devfs = {
	.name = "devfs",
	.get_sb = unexpected_get_sb,
};

static void check_instances(void)
{
	vfs_superblock_t first = {.device = device_id_make(1, 1)};
	vfs_superblock_t second = {.device = device_id_make(1, 2)};
	vfs_superblock_t duplicate = {.device = first.device};
	file_system_type_t other = {.name = "ext2",
				    .get_sb = unexpected_get_sb};

	assert(!find_super(NULL, first.device));
	assert(!find_super(&other, first.device));
	assert(register_super(NULL, &first) == VFS_ERR_INVALID);
	assert(register_super(&ext2, NULL) == VFS_ERR_INVALID);
	assert(register_super(&other, &first) == VFS_ERR_NOT_FOUND);
	assert(unregister_super(NULL) == VFS_ERR_INVALID);
	assert(unregister_super(&first) == VFS_ERR_NOT_FOUND);
	assert(!find_super(&ext2, first.device));
	assert(register_super(&ext2, &first) == 0);
	assert(register_super(&ext2, &second) == 0);
	assert(first.fs_type == &ext2 && second.fs_type == &ext2);
	assert(register_super(&ext2, &first) == VFS_ERR_EXISTS);
	assert(register_super(&ext2, &duplicate) == VFS_ERR_EXISTS);
	assert(!duplicate.fs_type);
	/* The lookup key alone cannot authorize removal of a different object. */
	duplicate.fs_type = &ext2;
	assert(unregister_super(&duplicate) == VFS_ERR_NOT_FOUND);
	assert(register_super(&devfs, &first) == VFS_ERR_BUSY);
	assert(list_empty_careful(&devfs.fs_supers));
	assert(find_super(&ext2, first.device) == &first);
	assert(find_super(&ext2, second.device) == &second);
	assert(!find_super(&other, second.device));
	assert(!find_super(&ext2, device_id_make(1, 3)));

	/* A duplicate type registration must preserve both instances. */
	assert(register_filesystem(&ext2) == VFS_ERR_EXISTS);
	assert(register_filesystem(&other) == VFS_ERR_EXISTS);
	assert(unregister_filesystem(&other) == VFS_ERR_NOT_FOUND);
	assert(unregister_filesystem(&ext2) == VFS_ERR_BUSY);
	assert(ext2.fs_supers.next == &first.fs_instance);
	assert(ext2.fs_supers.prev == &second.fs_instance);
	assert(first.fs_instance.prev == &ext2.fs_supers);
	assert(second.fs_instance.next == &ext2.fs_supers);
	assert(first.fs_instance.next == &second.fs_instance);
	assert(second.fs_instance.prev == &first.fs_instance);

	assert(unregister_super(&first) == 0);
	assert(!first.fs_type && list_empty_careful(&first.fs_instance));
	assert(unregister_super(&first) == VFS_ERR_NOT_FOUND);
	assert(!find_super(&ext2, first.device));
	assert(find_super(&ext2, second.device) == &second);
	assert(unregister_filesystem(&ext2) == VFS_ERR_BUSY);
	assert(register_super(&ext2, &first) == 0);
	assert(unregister_super(&first) == 0);
	assert(unregister_super(&second) == 0);
	assert(list_empty_careful(&ext2.fs_supers));
}

static vfs_superblock_t *synced[2];
static unsigned sync_count;
static vfs_superblock_t *failing;

static int record_sync(vfs_superblock_t *sb)
{
	assert(sync_count < 2);
	synced[sync_count++] = sb;
	return sb == failing ? VFS_ERR_AGAIN : 0;
}

static int check_sync_type(void)
{
	const struct vfs_super_operations ops = {.sync = record_sync};
	const struct vfs_super_operations no_sync = {0};
	vfs_superblock_t first = {.device = device_id_make(1, 1),
				  .operations = &ops};
	vfs_superblock_t second = {.device = device_id_make(1, 2),
				   .operations = &ops};
	vfs_superblock_t skip = {.device = device_id_make(1, 3)};
	vfs_superblock_t other = {.operations = &ops};
	int error;

	assert(vfs_sync_type(NULL) == VFS_ERR_INVALID);
	assert(vfs_sync_type(&ext2) == VFS_ERR_NOT_FOUND);
	assert(register_filesystem(&ext2) == 0);
	assert(register_filesystem(&devfs) == 0);
	assert(register_super(&devfs, &other) == 0);
	assert(vfs_sync_type(&ext2) == 0 && !sync_count);
	assert(register_super(&ext2, &first) == 0);
	assert(register_super(&ext2, &skip) == 0);
	assert(register_super(&ext2, &second) == 0);
	error = vfs_sync_type(&ext2);
	if (error == VFS_ERR_UNSUPPORTED) {
		puts("vfs_sync_type pending in fs/vfs/super.c");
		return 1;
	}
	assert(!error && sync_count == 2);
	assert(synced[0] == &first && synced[1] == &second);

	sync_count = 0;
	skip.operations = &no_sync;
	failing = &second;
	assert(vfs_sync_type(&ext2) == VFS_ERR_AGAIN && sync_count == 2);
	sync_count = 0;
	failing = &first;
	assert(vfs_sync_type(&ext2) == VFS_ERR_AGAIN && sync_count == 1);
	assert(synced[0] == &first);
	assert(unregister_super(&first) == 0);
	sync_count = 0;
	assert(vfs_sync_type(&ext2) == 0 && sync_count == 1);
	assert(synced[0] == &second);
	assert(unregister_super(&second) == 0);
	sync_count = 0;
	assert(vfs_sync_type(&ext2) == 0 && !sync_count);
	assert(unregister_super(&skip) == 0);
	assert(unregister_super(&other) == 0);
	assert(unregister_filesystem(&ext2) == 0);
	assert(unregister_filesystem(&devfs) == 0);
	puts("VFS type sync: order, skipped callbacks, isolation and errors passed");
	return 0;
}

static void check_mount(void)
{
	vfs_superblock_t virtual_sb = {0};
	static vfs_superblock_t direct;
	static vfs_inode_t root = {
		.type = VFS_INODE_DIRECTORY,
		.super = &direct,
	};
	static file_system_type_t ramfs = {
		.name = "ramfs",
		.get_sb = unexpected_get_sb,
	};

	assert(register_filesystem(&ramfs) == 0);
	assert(register_filesystem(&devfs) == 0);
	assert(register_super(&ramfs, &ramfs_superblock) == 0);
	assert(register_super(&devfs, &virtual_sb) == 0);
	assert(find_super(&ramfs, DEVICE_ID_INVALID) == &ramfs_superblock);
	assert(find_super(&devfs, DEVICE_ID_INVALID) == &virtual_sb);
	assert(vfs_mount("/", &ramfs_superblock) == 0);
	assert(unregister_super(&ramfs_superblock) == VFS_ERR_BUSY);
	assert(find_super(&ramfs, DEVICE_ID_INVALID) == &ramfs_superblock);
	assert(unregister_filesystem(&ramfs) == VFS_ERR_BUSY);
	assert(unregister_super(&virtual_sb) == 0);
	direct.root = &root;
	direct.file_ops = ramfs_superblock.file_ops;
	assert(vfs_mount("/direct", &direct) == 0);
	assert(register_super(&devfs, &direct) == VFS_ERR_BUSY);
	assert(!direct.fs_type && list_empty_careful(&devfs.fs_supers));
	assert(unregister_filesystem(&devfs) == 0);
}

int main(int argc, char **argv)
{
	char name[] = "ext2";
	file_system_type_t other = {0};

	if (argc == 2 && !strcmp(argv[1], "sync"))
		return check_sync_type();
	assert(argc == 1);

	assert(!get_fs_type(NULL) && !get_fs_type("") && !get_fs_type(name));
	assert(unregister_filesystem(NULL) == VFS_ERR_INVALID);
	assert(unregister_filesystem(&ext2) == VFS_ERR_NOT_FOUND);
	assert(register_filesystem(NULL) == VFS_ERR_INVALID);
	other.name = "missing_callback";
	assert(register_filesystem(&other) == VFS_ERR_INVALID);
	other.get_sb = unexpected_get_sb;
	other.name = NULL;
	assert(register_filesystem(&other) == VFS_ERR_INVALID);
	other.name = "";
	assert(register_filesystem(&other) == VFS_ERR_INVALID);

	assert(register_filesystem(&ext2) == 0);
	assert(list_empty_careful(&ext2.fs_supers));
	assert(get_fs_type(name) == &ext2);
	assert(!get_fs_type("ext") && !get_fs_type("ext20"));
	assert(register_filesystem(&devfs) == 0);
	assert(list_empty_careful(&devfs.fs_supers));
	assert(get_fs_type("devfs") == &devfs && get_fs_type(name) == &ext2);

	assert(register_filesystem(&devfs) == VFS_ERR_EXISTS);
	check_instances();
	assert(devfs.next == &ext2 && get_fs_type("devfs") == &devfs);

	other.name = "ramfs";
	other.next = &ext2;
	assert(register_filesystem(&other) == VFS_ERR_INVALID);
	assert(!get_fs_type("ramfs"));

	/* Start with ramfs -> devfs -> ext2. Remove the middle and tail. */
	other.next = NULL;
	assert(register_filesystem(&other) == 0);
	assert(unregister_filesystem(&devfs) == 0);
	assert(!devfs.next && !get_fs_type("devfs"));
	assert(other.next == &ext2 && get_fs_type(name) == &ext2);
	assert(unregister_filesystem(&devfs) == VFS_ERR_NOT_FOUND);
	assert(unregister_filesystem(&ext2) == 0);
	assert(!other.next && !get_fs_type(name));

	/* Reuse the detached descriptor, then remove the head and last node. */
	assert(register_filesystem(&devfs) == 0);
	assert(unregister_filesystem(&devfs) == 0);
	assert(!devfs.next && get_fs_type("ramfs") == &other);
	assert(unregister_filesystem(&other) == 0);
	assert(!get_fs_type("ramfs") && !get_fs_type("devfs"));
	check_mount();
	return 0;
}

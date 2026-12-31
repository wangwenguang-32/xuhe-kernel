/* Explicitly requested guest regression tests; never format a device. */
#include "ext2_internal.h"
#include "../vfs/vfs_internal.h"
#include <block_device.h>
#include <boot_info.h>
#include <printf.h>

#define TEST_MOUNT "/ext2-test"
#define TEST_WORK TEST_MOUNT "/.xuhe-selftest"
#define TEST_FILE TEST_WORK "/file"
#define TEST_REUSE TEST_WORK "/reuse"

#define CHECK(condition) do { \
	checks++; \
	if (!(condition)) { \
		printf("[ext2 test] FAIL %s line=%u: %s\n", \
		       stage, (uint32_t)__LINE__, #condition); \
		result = -__LINE__; \
		goto out; \
	} \
} while (0)

#define EXPECT(call, expected) do { \
	int actual = (call); \
	checks++; \
	if (actual != (expected)) { \
		printf("[ext2 test] FAIL %s line=%u actual=%d expected=%d\n", \
		       stage, (uint32_t)__LINE__, actual, (int)(expected)); \
		result = -__LINE__; \
		goto out; \
	} \
} while (0)

static struct ext2_instance *test_fs;
static uint8_t pattern[512], readback[512];
static int running;

static int prepare(device_id_t device)
{
	block_device_t *block = blk_device_lookup(device);
	const struct vfs_mount *mount;
	vfs_inode_t *inode;
	int error, created = 0;

	if (!block || !block->parent)
		return VFS_ERR_INVALID;
	if (test_fs)
		return test_fs->vfs.device == device ? 0 : VFS_ERR_BUSY;
	/* This excludes the root device and every already-mounted filesystem. */
	if (ext2_find_instance(device))
		return VFS_ERR_BUSY;
	mount = vfs_find_mount(TEST_MOUNT);
	if (!mount || mount->length != 1)
		return VFS_ERR_BUSY;
	error = vfs_lookup_path(TEST_MOUNT, &inode);
	if (error == VFS_ERR_NOT_FOUND) {
		error = vfs_mkdir(TEST_MOUNT);
		if (error)
			return error;
		created = 1;
	} else if (error) {
		return error;
	} else if (inode->type != VFS_INODE_DIRECTORY) {
		return VFS_ERR_NOT_DIRECTORY;
	}
	error = ext2_mount(TEST_MOUNT, device);
	if (error) {
		if (created)
			vfs_rmdir(TEST_MOUNT);
		return error;
	}
	test_fs = ext2_find_instance(device);
	return test_fs ? 0 : VFS_ERR_INVALID;
}

static void cleanup_error(const char *operation, int error, int *result)
{
	if (!error)
		return;
	printf("[ext2 test] cleanup %s failed: %d\n", operation, error);
	if (!*result)
		*result = error;
}

int ext2_selftest(device_id_t device)
{
	vfs_file_t *a = 0, *b = 0, *c = 0;
	vfs_stat_t by_path, by_handle;
	vfs_inode_t *root;
	const char *stage = "prepare";
	uint64_t offsets[4], fanout, root_blocks_before;
	uint32_t block_size, sectors_shift;
	uint64_t position;
	uint32_t free_blocks_before, free_inodes_before;
	uint32_t i, checks = 0;
	uint8_t value, data[4];
	int result = 0, prepared = 0, work_created = 0;
	int file_created = 0, reuse_created = 0;

	if (running)
		return VFS_ERR_BUSY;
	running = 1;
	printf("[ext2 test] begin device=%u:%u\n",
	       device_id_major(device), device_id_minor(device));
	EXPECT(prepare(device), 0);
	prepared = 1;
	CHECK(!test_fs->failed && !test_fs->vfs.readonly && !test_fs->orphans);
	block_size = test_fs->fs.block_size;
	sectors_shift = test_fs->super.block_size + 1;
	fanout = block_size / 4;
	EXPECT(ext2_get_inode(test_fs, 2, &root), 0);
	root_blocks_before = root->blocks;
	free_blocks_before = test_fs->super.free_blocks_count;
	free_inodes_before = test_fs->super.free_inodes_count;
	/* Never reuse or remove an existing directory with this name. */
	EXPECT(vfs_mkdir(TEST_WORK), 0);
	work_created = 1;

	stage = "create/shared handles";
	printf("[ext2 test] %s\n", stage);
	EXPECT(vfs_open(TEST_FILE, VFS_CREATE | VFS_READ | VFS_WRITE, &a), 0);
	file_created = 1;
	EXPECT(vfs_write(a, "abc", 3), 3);
	EXPECT(vfs_open(TEST_FILE, VFS_READ | VFS_WRITE, &b), 0);
	EXPECT(vfs_stat(TEST_FILE, &by_path), 0);
	EXPECT(vfs_fstat(b, &by_handle), 0);
	CHECK(by_path.type == VFS_INODE_REGULAR && by_path.size == 3);
	CHECK(by_path.device == device && by_path.rdev == DEVICE_ID_INVALID);
	CHECK(by_path.number == by_handle.number && by_handle.size == 3);
	CHECK(by_handle.links == 1 && by_handle.blocks == (block_size >> 9));
	CHECK(a->inode == b->inode && a->position == 3 && b->position == 0);
	EXPECT(vfs_read(b, data, 3), 3);
	CHECK(data[0] == 'a' && data[1] == 'b' && data[2] == 'c');
	EXPECT(vfs_open(TEST_FILE, VFS_READ, &c), 0);
	EXPECT(vfs_write(c, "x", 1), VFS_ERR_ACCESS);
	EXPECT(vfs_truncate(c, 0), VFS_ERR_ACCESS);
	EXPECT(vfs_close(c), 0);
	c = 0;
	EXPECT(vfs_mkdir(TEST_WORK), VFS_ERR_EXISTS);
	EXPECT(vfs_unlink(TEST_WORK), VFS_ERR_ACCESS);
	EXPECT(vfs_open(TEST_FILE "/child", VFS_CREATE | VFS_WRITE, &c),
	       VFS_ERR_NOT_DIRECTORY);

	stage = "cross-block write/reopen/backend read";
	printf("[ext2 test] %s\n", stage);
	for (i = 0; i < sizeof(pattern); i++)
		pattern[i] = (i * 37 + 11) & 0xff;
	EXPECT(vfs_seek(a, block_size - 16), 0);
	EXPECT(vfs_write(a, pattern, sizeof(pattern)), sizeof(pattern));
	EXPECT(vfs_close(b), 0);
	b = 0;
	EXPECT(vfs_sync(), 0);
	/* Force the next file read through the real block backend. */
	EXPECT(blk_cache_clear(), 0);
	EXPECT(vfs_open(TEST_FILE, VFS_READ | VFS_WRITE, &b), 0);
	EXPECT(vfs_seek(b, block_size - 16), 0);
	EXPECT(vfs_read(b, readback, sizeof(readback)), sizeof(readback));
	for (i = 0; i < sizeof(pattern); i++)
		CHECK(pattern[i] == readback[i]);
	EXPECT(vfs_truncate(a, 3), 0);

	stage = "sparse direct/indirect boundaries";
	printf("[ext2 test] %s\n", stage);
	offsets[0] = block_size - 1;
	offsets[1] = 12 * block_size;
	offsets[2] = (12 + fanout) * block_size;
	offsets[3] = (12 + fanout + fanout * fanout) * block_size;
	for (i = 0; i < 4; i++) {
		if (offsets[i] >= 0x7fffffffU) {
			printf("[ext2 test] skip boundary %u: file size limit\n", i);
			continue;
		}
		value = 'A' + i;
		EXPECT(vfs_seek(a, offsets[i]), 0);
		EXPECT(vfs_write(a, &value, 1), 1);
		EXPECT(vfs_seek(b, offsets[i] - 1), 0);
		EXPECT(vfs_read(b, data, 2), 2);
		CHECK(data[0] == 0 && data[1] == value);
	}

	stage = "truncate/shrink/grow/EOF";
	printf("[ext2 test] %s\n", stage);
	position = a->position;
	EXPECT(vfs_truncate(a, 2), 0);
	EXPECT(vfs_fstat(b, &by_handle), 0);
	CHECK(by_handle.size == 2 && a->position == position);
	EXPECT(vfs_seek(b, 2), 0);
	EXPECT(vfs_read(b, data, 1), 0);
	EXPECT(vfs_truncate(a, 65536), 0);
	EXPECT(vfs_seek(b, 0), 0);
	EXPECT(vfs_read(b, data, 4), 4);
	CHECK(data[0] == 'a' && data[1] == 'b' && data[2] == 0 && data[3] == 0);
	EXPECT(vfs_seek(b, 65535), 0);
	EXPECT(vfs_read(b, data, 1), 1);
	CHECK(data[0] == 0);
	EXPECT(vfs_rmdir(TEST_WORK), VFS_ERR_NOT_EMPTY);

	stage = "unlink while open/recreate";
	printf("[ext2 test] %s\n", stage);
	EXPECT(vfs_unlink(TEST_FILE), 0);
	file_created = 0;
	EXPECT(vfs_stat(TEST_FILE, &by_path), VFS_ERR_NOT_FOUND);
	EXPECT(vfs_fstat(a, &by_handle), 0);
	CHECK(by_handle.links == 0 && test_fs->orphans == 1);
	EXPECT(vfs_open(TEST_FILE, VFS_READ, &c), VFS_ERR_NOT_FOUND);
	EXPECT(vfs_open(TEST_FILE, VFS_CREATE | VFS_WRITE, &c), 0);
	file_created = 1;
	CHECK(c->inode != a->inode);
	EXPECT(vfs_write(c, "new", 3), 3);
	EXPECT(vfs_stat(TEST_FILE, &by_path), 0);
	EXPECT(vfs_fstat(a, &by_handle), 0);
	CHECK(by_path.number != by_handle.number && by_path.size == 3);
	CHECK(by_handle.links == 0 && by_handle.size == 65536);
	EXPECT(vfs_seek(a, 0), 0);
	EXPECT(vfs_read(a, data, 2), 2);
	CHECK(data[0] == 'a' && data[1] == 'b');
	EXPECT(vfs_close(a), 0);
	a = 0;
	CHECK(test_fs->orphans == 1);
	EXPECT(vfs_close(b), 0);
	b = 0;
	CHECK(test_fs->orphans == 0);
	EXPECT(vfs_close(c), 0);
	c = 0;
	EXPECT(vfs_open(TEST_FILE, VFS_WRITE | VFS_TRUNCATE, &a), 0);
	CHECK(a->inode->size == 0);
	EXPECT(vfs_close(a), 0);
	a = 0;
	EXPECT(vfs_unlink(TEST_FILE), 0);
	file_created = 0;

	stage = "inode/block reuse";
	printf("[ext2 test] %s\n", stage);
	for (i = 0; i < 128; i++) {
		EXPECT(vfs_open(TEST_REUSE, VFS_CREATE | VFS_WRITE, &a), 0);
		reuse_created = 1;
		EXPECT(vfs_write(a, "x", 1), 1);
		EXPECT(vfs_close(a), 0);
		a = 0;
		EXPECT(vfs_unlink(TEST_REUSE), 0);
		reuse_created = 0;
	}
	EXPECT(vfs_rmdir(TEST_WORK), 0);
	work_created = 0;
	EXPECT(vfs_sync(), 0);

	stage = "space accounting";
	EXPECT(ext2_get_inode(test_fs, 2, &root), 0);
	CHECK(!test_fs->failed && !test_fs->orphans);
	CHECK(test_fs->super.free_inodes_count == free_inodes_before);
	/* The parent directory may legitimately retain a newly grown data block. */
	CHECK((uint64_t)test_fs->super.free_blocks_count +
	      (root->blocks >> sectors_shift) ==
	      (uint64_t)free_blocks_before + (root_blocks_before >> sectors_shift));
out:
	if (a)
		cleanup_error("close a", vfs_close(a), &result);
	if (b)
		cleanup_error("close b", vfs_close(b), &result);
	if (c)
		cleanup_error("close c", vfs_close(c), &result);
	if (file_created)
		cleanup_error("unlink file", vfs_unlink(TEST_FILE), &result);
	if (reuse_created)
		cleanup_error("unlink reuse", vfs_unlink(TEST_REUSE), &result);
	if (work_created)
		cleanup_error("rmdir work", vfs_rmdir(TEST_WORK), &result);
	if (prepared)
		cleanup_error("sync", vfs_sync(), &result);
	if (!result)
		printf("[ext2 test] PASS checks=%u\n", checks);
	else
		printf("[ext2 test] FAILED result=%d checks=%u\n", result, checks);
	running = 0;
	return result;
}

int ext2_selftest_boot(void)
{
	char path[VFS_PATH_MAX];
	const char *prefix = "/dev/";
	block_device_t *device;
	uint32_t i;
	int option = boot_get_option("ext2_selftest", path, sizeof(path));

	if (!option)
		return 0;
	if (option < 0) {
		printf("[ext2 test] invalid or duplicate ext2_selftest argument\n");
		return VFS_ERR_INVALID;
	}
	for (i = 0; prefix[i]; i++) {
		if (path[i] != prefix[i])
			return VFS_ERR_INVALID;
	}
	if (!path[i])
		return VFS_ERR_INVALID;
	device = blk_device_find(path + i);
	if (!device) {
		printf("[ext2 test] device %s not found\n", path);
		return VFS_ERR_NOT_FOUND;
	}
	return ext2_selftest(device->device_id);
}

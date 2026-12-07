# Ext2 read/write support

This implementation supports the requested ordinary-file and directory
operations on Linux-format Ext2 images with 1, 2 or 4 KiB blocks:

- regular file creation, open/read/write and sparse file extension;
- direct, single, double and triple indirect block trees;
- truncate to zero through VFS_TRUNCATE and arbitrary resize through
  vfs_truncate(file, size), without changing the open file position;
- mkdir with dot/dotdot and parent link counts, unlink and empty-directory
  removal, including unlink of an open regular file;
- inode/block bitmap allocation, free counts and directory counts;
- inode attribute loading, metadata timestamps and selected attribute writes;
- explicit sync and read-only mount mode.

The current file size limit is 0x7fffffff bytes. No hard-link creation,
rename, symlink traversal, ACL editing, indexed-directory modification,
journalling, permissions enforcement, multi-CPU locking or unmount is
provided. Existing extra-attribute/flagged inodes can be read, but mutating
inodes with unsupported flags, external ACL blocks or fragments is refused.
There is no claim of complete Ext2 feature coverage.

## Layout

- ext2.c: superblock/mount validation, data reads, directory scanning and
  legacy public API adapters.
- inode.c: disk inode decoding, shared VFS inode cache, filesystem-owned
  path open/lookup/create preparation and inode/file callbacks.
- write.c: staged block transactions, bitmap management, block trees,
  file writes, resize and sync.
- directory.c: directory-record encoding, insertion, removal and node creation.
- ext2_internal.h: private cross-file contracts.

## Mount and sync

ext2_mount(path, device_id) defaults to read/write. For read-only access use
ext2_mount_flags(path, device_id, EXT2_MOUNT_READ_ONLY). Writable mounts reject
unsupported features and validate group-local bitmap/table layout. Filesystems
must be clean on mount. ext2_init reuses a mounted instance of that device,
otherwise creates the legacy instance. Repeated mounts of the same device ID
are rejected; callers must not register overlapping aliases of one partition.
Boot calls drivers_init after memory and TTY initialization. PCI enumeration
then matches the AHCI driver, whose probe registers sda. rootfs_init runs
afterward and only uses registered block devices. Multiboot2 copies
the GRUB command line to a bounded kernel buffer, and rootfs_init requires
exactly one root=/dev/<device> option. For example:

    multiboot2 /boot/kernel.bin root=/dev/sda2

The AHCI disk is registered as sda; MBR primary partitions are sda1 through
sda4. Partition numbers reflect table slots, not device minors. The root device
is selected directly from the block registry before /dev is mounted. VFS then
verifies/creates /dev and mounts DEVFS there, and sync completes before user
tasks start. Missing/invalid/duplicate root, nonexistent device or invalid Ext2
stops boot. There is no hardcoded fallback root partition and no disk formatting.
Only device paths are supported (no UUID/PARTUUID selection yet); the current
AHCI driver still discovers one disk.

arch/boot/grub.cfg is the GRUB configuration template. update.sh now installs
both kernel.bin and that template onto the boot partition. PARTITION_NUM in
update.sh selects the host-mounted BOOT partition (default 1); root=/dev/sda2
selects the guest ROOT filesystem independently. Change the template to select
another existing Ext2 partition. GRUB's own root/search locates kernel.bin and
is independent of the kernel's root= option. No image/config has been written
by this source change; run the update script on Linux after preparing the image.
The currently booted disk must already contain the selected Ext2 partition.

Call vfs_sync before shutting down; ext2_sync covers the legacy instance.
A transaction first synchronizes an unclean marker, submits its staged blocks,
and synchronizes the block device. Sync marks the filesystem clean only after
all pending IO completes and there are no unlinked-open files. Each later
transaction writes the unclean marker again before publishing modifications.

Staging handles allocation/validation failures before publication by discarding
all staged changes. Each transaction is limited to 256 modified blocks. File
writes commit a block at a time and may return a partial count. Very large
namespace operations or fragmented truncations may exceed staging capacity and
fail without publishing their staged changes.

This is NOT an on-disk journal or crash-atomic transaction. A failure during
publication may leave partial changes in the disk/cache: the instance stops
further writes and requires offline e2fsck. Unlinked-open files have no persistent
orphan recovery list; after a crash e2fsck is required. Primary superblock/GDT
are updated; backup copies are not refreshed by this implementation. ATA cache
flush is not yet implemented by the underlying AHCI driver, so block sync does
not promise power-loss durability. Do not use this implementation on valuable
filesystem images until guest and offline consistency tests pass.

## Verification

No kernel build or QEMU execution was performed while implementing this change.

Run the source-algorithm tests without a compiler:

    python fs/ext2/test_algorithms.py

They interpret the actual C AST with mocked allocation/IO. They cover mapping
boundaries and partial/full tree release for all three block sizes, randomized
bitmap accounting, and old/new directory-record insertion/removal/reuse. They
are not a substitute for testing the real block cache or disk writes.

The guest test code is always linked, but boot execution is disabled unless
explicitly requested. No EXT2_SELFTEST build flag is needed anymore. Add the
following option to the GRUB multiboot2 line (use a disposable test partition):

    multiboot2 /boot/kernel.bin root=/dev/sda2 ext2_selftest=/dev/sda3

main calls ext2_selftest_boot after rootfs_init and before starting tasks.
Absent option returns immediately without looking up or modifying a device.
Missing/invalid device, an already mounted filesystem (including the root),
or an attempted whole-disk test is rejected. A failing requested test stops boot
with its phase, failing line, actual return code and expected value printed.

The test mounts the selected partition at /ext2-test, then creates the private
.xuhe-selftest work directory. An existing work directory is refused and never
recursively removed. Linked handles, independent positions, cross-block writes,
read-only-handle errors, sparse indirect boundaries, truncate/extend/EOF,
open-unlink/recreate, nonempty directories and 128 create/delete cycles are
checked. Sync plus block-cache invalidation forces a later read through the
real block backend. Free inode/block accounting is compared after cleanup,
allowing the parent directory to retain newly grown blocks. A PASS summary
contains the number of checks; failures include the current stage and line.

Cleanup closes all live handles, removes only names the current invocation
created, removes its work directory and syncs even after a failed test. Cleanup
errors are reported without replacing an earlier failure. The /ext2-test mount
and its root-side mount directory remain, because unmount is not implemented.
A successful invocation can be repeated for the same device without mounting
it again. A different target cannot be substituted during that boot. No global
legacy ext2_init instance is used. Unexpected leftovers after a failed cleanup
are preserved and cause the next invocation to refuse the work directory.

Run the non-destructive test-control regression separately:

    python fs/ext2/test_selftest.py

This interprets the actual C prepare/boot/cleanup-control functions with mocked
services; it covers root-device refusal, bad targets, occupied mount paths,
failed mounts, same-device reuse, disabled boot execution, result propagation
and preservation of the original failure. It does not execute guest disk IO.
Actual QEMU and offline e2fsck validation remain pending.

For a new, disposable image on Linux, create a previously nonexistent file:

    (
        set -eC
        : > ext2-test.img
        truncate -s 32M ext2-test.img
        mke2fs -t ext2 -F -b 1024 -I 128 -O filetype,sparse_super ext2-test.img
    )

Only format the new test image, never the boot disk. Attach it as a separate
QEMU SATA device and select its registered device ID for the guest test. After
successful sync and stopping QEMU, run:

    e2fsck -fn ext2-test.img

Repeat with 2048 and 4096 byte blocks, full-disk/full-inode cases, and injected
read/write failures. Guest and e2fsck tests remain pending; passing source
algorithm checks alone does not establish filesystem consistency.

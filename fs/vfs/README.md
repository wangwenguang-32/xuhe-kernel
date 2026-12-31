# Virtual filesystem

## Source layout

| File | Responsibility |
| --- | --- |
| [registry.c](registry.c) | Register, look up and unregister filesystem types |
| [super.c](super.c) | Track superblocks by filesystem type and backing device |
| [mount.c](mount.c) | Store mounts, match the longest mount prefix, sync and set up /dev |
| [path.c](path.c) | Normalize paths, walk components and dispatch mkdir, unlink and rmdir |
| [inode.c](inode.c) | Track inode references, prune borrowed inodes and copy metadata for stat |
| [file.c](file.c) | Manage open handles, IO, seek, truncate, readdir, fstat and close |
| [vfs_internal.h](vfs_internal.h) | Declare helpers shared across VFS source files |

The public API lives in [include/vfs.h](../../include/vfs.h).
The [Makefile](Makefile) lists the kernel objects. Host tests and their
memory and interrupt substitutes live under [tests/](tests/).

## Mounts and open paths

Each permanent mount binds an absolute path to a vfs_superblock. The filesystem
owns that superblock and its root directory. Ext2 embeds a separate VFS
superblock in each instance, alongside its on-disk Ext2 superblock. RamFS and
DevFS each provide a single static instance. To mount RamFS, call
vfs_mount("/tmp", &ramfs_superblock) after setting up the mount point.

| Table | Responsibilities |
| --- | --- |
| vfs_super_operations | Sync the instance, evict inodes and prune temporary lookup results |
| vfs_inode_operations | Lookup, create, mkdir, unlink, rmdir and truncate |
| vfs_file_operations | Open, read, write, seek, readdir and close |

Each inode points back to its superblock. The device field identifies the
backing block device, while i_rdev identifies the device represented by a node.
Ext2 uses super->private_data to reach its instance. A failure that switches
Ext2 to read-only also prevents further VFS writes on existing handles.

VFS normalizes an absolute path and selects the longest matching mount. It
initializes a handle and calls super->file_ops->open(super, relative, flags,
file). The filesystem resolves the path, applies creation policy and returns
a borrowed inode from that superblock. VFS acquires an inode reference before
publishing the handle. All calls require serialized execution on one CPU.

- Ext2 open_file resolves components from its cached root, looks up or creates
  the final inode and performs its read-only/type/truncation checks.
- RAMFS open_file resolves RAMFS directories, creates the final file when
  requested and prepares the handle, including requested truncation.
- DEVFS open_device resolves a single device name and binds the registered
  character/block object using the inode's type and i_rdev.

Missing intermediate directories are not created automatically. Lookup errors
other than NOT_FOUND never trigger creation. Existing files are reused with
VFS_CREATE. Only DEVFS currently allows a read-only directory open. Normalization and global
mount selection retain their previous behavior. Symlinks remain unsupported.

The steps below show how VFS opens /dev/tty1.

    vfs_open
      -> select /dev and allocate a handle
      -> devfs_file_operations.open(super, "/tty1", flags, file)
      -> char_device_find("tty1") and inode_for_device()
      -> devfs_open_inode() calls char_device_lookup(inode->i_rdev)
      -> bind the registered device to the shared inode
      -> VFS acquires the inode reference and publishes the handle

DevFS enumerates the character and block lists, in that order, and resolves
names using char_device_find and blk_device_find. An owner may have several
interfaces with distinct names. Publishing a model object alone creates no node.
Each open file pins its interface until the final close, including through fork.
An idle device number can be reassigned. Lookup refreshes the cached inode size
and clears its borrowed interface pointer before the next binding.

The devfs_file_operations table serves both device types. The seek callback
checks block alignment. Its read_device/write_device callbacks dispatch by
inode type. Reads/writes reuse the bound device pointer. DevFS passes it to
char_read_device/char_write_device for character I/O and maps the result
to VFS errors, including AGAIN. Block IO keeps the block
cache and partition translation by calling blk_read_device/blk_write_device
with the selected whole-device or partition object. Block offsets/transfers
require 512-byte alignment. Character devices reject seeks. Device creation
and truncation through open are rejected.

## Registering filesystem types

`register_filesystem(fs)` records a type by its exact name. The caller must
keep the descriptor and name alive, provide a `get_sb` callback and start
with `next` set to zero. Use `get_fs_type(name)` to find a registered type.
Registration links types through `next` and initializes a separate empty
`fs_supers` list for each type. Duplicate names return `VFS_ERR_EXISTS`
without disturbing either list.

`unregister_filesystem(fs)` requires the same descriptor passed to
`register_filesystem`. A different object with the same name returns
`VFS_ERR_NOT_FOUND`. While `fs_supers` has entries, removal returns
`VFS_ERR_BUSY`. Success detaches the descriptor and clears its `next`
pointer so the caller can register it again.

## Tracking superblocks

Register the type first, then call `register_super(fs, sb)` before mounting
the instance. Start with zeroed `sb->fs_type` and `sb->fs_instance`. VFS
records the owner in `fs_type` and links `fs_instance` into `fs->fs_supers`.
All registry operations require serialized execution.

`find_super(fs, device)` borrows the registered instance or returns NULL.
The pair must be unique. Two Ext2 partitions can use different device IDs
under one type. DevFS and RAMFS can each use `DEVICE_ID_INVALID` (zero).
Keep the type, device and object addresses stable during registration.

`unregister_super(sb)` detaches the exact object and clears its owner.
The filesystem retains its storage. A mounted instance returns
`VFS_ERR_BUSY` because the mount table still points at it.

During boot, `vfs_init()` calls `devfs_mount("/dev")`. DevFS registers its
type, retrieves its static superblock through `get_sb`, registers the
instance and mounts it. A failed mount rolls back both registrations.
Ext2 and RAMFS still use the direct `vfs_mount(path, sb)` interface,
which leaves the type registry unchanged. Global `vfs_sync()` continues
to visit the mount table.

## Querying file metadata

`vfs_stat(path, &info)` resolves an absolute path and copies the current
inode metadata into a caller-owned `vfs_stat_t`. It works on directories
and device nodes without opening them. `vfs_fstat(file, &info)` uses the
inode held by a live handle, including a write-only handle. Both kernel
interfaces return 0 on success or a negative VFS error. A failed query
leaves `info` unchanged. Neither call changes the file position or retains
an inode reference.

After unlink, the path lookup returns `VFS_ERR_NOT_FOUND` while the handle
can still report the original inode with zero links. Recreating the path
gives it a new inode. Call again to refresh a previous snapshot.

- `size` is in bytes. `blocks` counts allocated 512-byte units as reported
  by the filesystem. Sparse files can have a large size with few blocks.
- `type` is separate from the permission and special bits in `mode`.
  Times are seconds since the Unix epoch. `ctime` tracks metadata changes.
- `device` identifies the filesystem's backing device. For `/dev/sda1`,
  DevFS has no backing device, so `device` is `DEVICE_ID_INVALID` and
  `rdev` is the partition's device number. Regular files and directories
  report `DEVICE_ID_INVALID` in `rdev`.

## Reading /dev

Open `/dev` with `VFS_READ` and call `vfs_readdir(file, &entry)` until it
returns 0 (end of directory) or a negative error. A return of 1 supplies a
caller-owned name, type and inode number. Only a successful call advances
`file->position`. Use `vfs_seek(file, 0)` to restart enumeration, even after
EOF. Nonzero directory seeks return `VFS_ERR_INVALID` and preserve the cursor.
Independent opens have independent cursors. Retaining a file with
`vfs_file_get` shares its cursor. Close the handle on every path.

Character devices appear first, followed by block devices including partitions.
Each group follows its own registration order. The kernel interface has no
userspace directory syscall yet.

Run `python fs/devfs/test_readdir.py` for directory access, enumeration and
retry behavior. Add `--blocks` to check disks and partitions both with and
without preceding character devices.

DevFS resolves names through the [shared device registry](../../drivers/core/device.c).
Registration rejects duplicate names across both kinds. The driver descriptor
determines the major number. Each instance receives a distinct minor under
that major. Lookup and readdir use the same metadata helper, recording the
device number in i_rdev. The inode type selects the operations for that device.
Open handles share matching inodes, and live cache entries are not recycled.
Inode private_data belongs to its filesystem. tty0 still resolves the active
terminal in its driver. Devices tty1 through tty6 keep fixed bindings.

## Shared open file descriptions

The first successful mount initializes the vfs_file Slab cache. Every open
allocates one object. Failures return it to the cache. A table of 64 chains
tracks live handles so validation can reject unknown pointers before reading
them. Chains grow with available memory. Each process still has 16 descriptor
slots and the global mount table has eight slots. Callers must drop their
pointer on final close because Slab can reuse the same address.

vfs_open publishes a handle with references=1. vfs_file_get retains that same
handle for an inherited fork descriptor. The processes share its position and
private state. Each descriptor close drops one handle reference. Only the last
close unregisters the handle, invokes close, puts the inode and frees the object.
Two separate open calls still allocate two handles and retain two inode references.

## Host tests

Run `python fs/vfs/tests/run.py` from the repository root for all three suites.
To select one suite, append its name to the command.

| Suite | Coverage | Dependency |
| --- | --- | --- |
| `registry` | Type and device lookup, duplicate keys, removal, reuse and mounted instances | Clang |
| `devices` | Mount selection, device routing, metadata, shared handles and allocation failures | pycparser |
| `open` | RAMFS operations, Ext2 path resolution and read-only behavior | pycparser |

The separate command `python fs/vfs/tests/run.py sync` checks the pending
`vfs_sync_type` implementation. It expects registration order, skipped
missing callbacks, isolation between types and propagation of the first
error. The scaffold returns `VFS_ERR_UNSUPPORTED` for a nonempty list.

Run `python init/test_rootfs.py` to check boot-time mounting. These tests
use simulated hardware. Booting the kernel and testing disk IO are separate checks.

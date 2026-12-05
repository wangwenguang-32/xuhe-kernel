# VFS inode ownership

`vfs_file.inode` identifies the shared file object. File position and open
flags remain per-open state. `vfs_inode.references` counts active VFS file
handles, not directory links, descriptors duplicated within a process, or
persistent filesystem ownership. Calls must remain serialized on this UP kernel.

VFS increments the count after a successful open and decrements it on close.
The optional `evict` callback runs at the last close. Filesystem close callbacks
must not free or replace the inode; they only release per-open private data.
A filesystem open callback must return a valid inode on success, and clean up
its own allocations on failure. Inode numbers are local to a filesystem;
device inode identity additionally includes character versus block type.

RAMFS embeds the common inode in each persistent RAM node. Closing the last
handle retains the node and its contents. Size changes and truncation are
visible to all handles; each handle retains its own position.

DEVFS shares active device inodes by type and device ID. Its 64 static slots
can be reused after the last close. Device registrations remain permanent.
The inode holds the registered device pointer and device ID.

Ext2 caches loaded inodes per mounted instance and on-disk inode number.
The private wrapper embeds the common VFS inode and Ext2-specific fields. Last close
unlinks and frees this wrapper. The on-disk format is unchanged; Ext2 now supports basic read/write operations. Ext2 supplies a root inode, directory lookup operations and an
inode-based file open callback. Root is inode 2. VFS drives component lookup;
Ext2 resolves directory entries to inode numbers, then loads or reuses the
matching wrapper. Only regular files and directories are supported; symlinks
and regular files with a nonzero high size word remain unsupported.

Lookup results are borrowed, so traversal objects with no open references
are reclaimed at the beginning of the next traversal, never during one.
The root stays cached for the permanent mount lifetime. Active file inodes
are evicted on last close. A failed mount frees all cached inodes.
Ext2 inode callbacks implement create/mkdir/unlink/rmdir. Explicit read-only
mounts return VFS_ERR_READ_ONLY for mutations; IO failures and missing names
remain distinct. Existing direct
ext2_read_inode/ext2_read_file helpers remain available.

DEVFS retains its path-open adapter and rejects namespace mutation as
unsupported. Boot mounts the Ext2 device selected by GRUB root= at / through rootfs_init, then
vfs_init verifies/creates /dev and mounts DEVFS there. Other mounts still use
ext2_mount(path, device_id).

## Directory operations

`vfs_inode_operations` provides lookup/create/mkdir/unlink/rmdir on a parent
directory. RAMFS implements all five. VFS resolves a normalized path within
the selected mount component by component, using lookup on directory inodes.
Creation uses the final parent inode and basename. Mount selection retains
the existing longest-prefix policy; this is not a dentry cache or a symlink
resolver. Paths remain absolute and are normalized lexically as before.

RAMFS has an explicit root inode and 64 reusable child-node slots. Nodes store
parent pointers and basenames instead of full paths. `links` is 1 while a node
has a name and 0 after unlink; hard links are not implemented. A removed but
open file remains alive and consumes its slot until last close. Recreating the
same name creates a distinct inode. Closing a linked file retains its data.
Only empty directories may be removed. Mount roots and their ancestors are
protected from unlink/rmdir. Unmount, permissions, rename, hard links,
symlinks, directory enumeration and concurrent access remain future work.

## Verification scenarios (requires a running kernel)

- Create /test and /test/file, open twice: same inode, independent positions.
- Write through one handle and read through the other: shared contents/size.
- Unlink /test/file while open: reopening without CREATE fails; old handles
  still read/write. Recreate that name: inode differs from the old handles.
- Close the old handles: only the removed object's memory/slot is reclaimed.
- rmdir a nonempty directory: VFS_ERR_NOT_EMPTY; unlink a directory fails.
- Remove /dev or /: VFS_ERR_BUSY. Create beneath a regular file fails.
- Repeated create/unlink cycles reuse slots; 64 occupied slots return NO_SPACE.
- Ext2: open a nested regular file twice and verify shared inode identity.
- Ext2: intermediate regular file returns NOT_DIRECTORY; absent name returns
  NOT_FOUND; malformed directory data returns IO.
- Ext2: read-only mount mutations return READ_ONLY. Writable mounts support
  create/write/resize/mkdir/unlink/rmdir; symlinks return UNSUPPORTED. Mutate DEVFS: unsupported; existing device IO still works.
- Ext2: repeated failed lookups reclaim unused traversal objects on the next
  traversal; closing one of two handles must not invalidate the second.

These runtime scenarios have not been executed by the editor-side changes.


## Ext2 source layout

- `ext2/inode.c`: disk inode loading, in-memory inode cache, eviction,
  directory inode callbacks and VFS open/read adapters.
- `ext2/ext2.c`: block and file-content reads, directory entry scanning,
  superblock validation, mount management and existing public helper APIs.
- `ext2/ext2_internal.h`: private mount state and cross-file interfaces.
- `ext2/Makefile`: links both implementation objects.

The common inode is embedded in the private `ext2_inode_info` structure;
this structure is kept local to inode.c. Other implementation files release
its cache through ext2_release_inodes rather than accessing its fields.

## Canonical metadata

VFS inode owns size, allocated blocks (512-byte units), permission/special
bits (mode), uid/gid, link count, and atime/mtime/ctime (epoch seconds).
`type` stores file kind separately from mode. ctime is metadata-change time,
not creation time. These fields are kernel-internal, not a public stat ABI.

Ext2 decodes a temporary disk inode into these common fields once when
loading the object. Linux-origin Ext2 UID/GID high halves are decoded too.
The persistent private wrapper no longer contains a complete disk inode:
it retains block addresses, flags, generation, ACL block information,
deletion time and OS-specific format fields. File and directory reads use
the common inode size, so no second in-memory size is authoritative.
The public raw ext2_read_inode helper still returns the disk representation.
The 128-byte disk layout is unchanged; supported metadata is updated by the
new writable Ext2 paths. See ext2/README.md for feature and durability limits.

RAMFS defaults to mode 0755 for directories and 0644 for regular files;
DEVFS defaults to 0600. Ownership defaults to root. These are metadata only:
permission enforcement and a common stat interface are not implemented.
Without a filesystem timestamp update policy, RAMFS/DEVFS times remain zero.
Their blocks field remains zero (no filesystem block accounting); Ext2 blocks
is loaded from its on-disk allocated-sector count.

## VFS source layout

- `vfs/vfs.c`: permanent mount registry, path normalization and mount selection,
  open file handle pool, read/write/seek/close, sync and initialization.
- `vfs/inode.c`: component traversal, inode-based open/create, mkdir/unlink/
  rmdir dispatch and inode reference get/put with last-reference eviction.
- `vfs/vfs_internal.h`: private cross-file helpers and read-only mount views.
  The mount array and its count remain static in vfs.c.
- `vfs/Makefile`: registers both vfs.o and inode.o.

This split preserves the public vfs.h interfaces and existing filesystem
behavior. Inode get/put are internal handle-management helpers; lookup results
retain their existing borrowed lifetime contract.

## Boot root selection

init/rootfs.c reads root=/dev/sda2 (or another device path) from the saved
Multiboot2 command line; the root selection policy is outside VFS. Before
this step, drivers_init registers bus drivers and PCI enumeration invokes
matched probes to register disks; rootfs_init never invokes AHCI directly. VFS init
requires a pre-mounted root directory, validates an existing /dev directory or
creates it if absent, and installs DEVFS. RAMFS stays available as a filesystem
implementation but is not mounted automatically. vfs_lookup_path is an internal
borrowed-inode lookup used for these initialization checks; callers must not
retain that pointer across independent operations.

Run python init/test_rootfs.py to exercise the actual boot/VFS initialization
control flow with mocked drivers and mounts. It does not compile the kernel,
access a disk image or verify real AHCI/Ext2 IO.

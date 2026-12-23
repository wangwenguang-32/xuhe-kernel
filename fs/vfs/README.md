# VFS and filesystem-owned open paths

VFS normalizes an absolute path, selects the longest matching permanent mount,
allocates a file handle and calls mount->ops->open(context, relative, flags,
file). A mounted filesystem must provide open. There is no public open_inode
callback or vfs_open_by_inode fallback.

The filesystem owns lookup within the mount, creation policy and final open
preparation. VFS does not traverse the filesystem's root or call inode lookup
or create during vfs_open. It initializes file flags, position and operations
before the callback; after success it acquires the inode reference and publishes
the active handle. Failed opens do not consume a handle slot. Filesystem open
callbacks return a borrowed inode in file->inode and must keep it valid until
VFS takes the reference during the same serialized operation.

- Ext2 open_file resolves components from its cached root, looks up or creates
  the final inode and performs its read-only/type/truncation checks.
- RAMFS open_file resolves RAMFS directories, creates the final file when
  requested and prepares the handle, including requested truncation.
- DEVFS open_device resolves a single device name and binds the registered
  character/block object using the inode's type and i_rdev.

Missing intermediate directories are not created automatically. Lookup errors
other than NOT_FOUND never trigger creation. Existing files are reused with
VFS_CREATE. Opening directories remains unsupported. Normalization and global
mount selection retain their previous behavior; symlink traversal is not added.

Opening /dev/tty1 follows this path:

    vfs_open
      -> select /dev and allocate a handle
      -> devfs_operations.open(context, "/tty1", flags, file)
      -> DEVFS lookup and device inode
      -> private devfs_open_inode: char_device_lookup(inode->i_rdev)
      -> cache the device in file->private_data
      -> VFS acquires the inode reference and publishes the handle

Mounts and device handles share one devfs_operations table with
open/root/read/write/sync. Its read_device/write_device callbacks dispatch by
inode type. Reads/writes do not repeat path/name/device-number lookup. Character
errors are translated to VFS errors, including AGAIN. Block IO keeps the block
cache and partition translation by calling blk_read_device/blk_write_device
with the selected whole-device or partition object. Block offsets/transfers
require 512-byte alignment; character devices are not seekable. Device creation
and truncation through open are rejected.

DEVFS name lookup produces cached inode metadata with i_rdev, the represented
device number, distinct from the filesystem's storage device. Character and
block registries have separate number namespaces. Ambiguous names are rejected,
open handles share matching inodes, and live cache entries are not recycled.
Inode private_data belongs to its filesystem. tty0 still resolves the active
terminal in its driver; tty1..tty6 keep fixed bindings.

root and inode namespace operations remain available for VFS lookup/mkdir/
unlink/rmdir and boot setup. This change moves the open path only; it does not
move unrelated namespace operations or add mknod, Ext2 device-node support,
permissions enforcement, hot unplug, SMP locking or unmount. Registry objects
and operation tables remain permanent; calls remain serialized UP operations.

Verification without a compiler, kernel build or disk IO:

    python fs/vfs/test_devices.py
    python fs/vfs/test_open.py
    python init/test_rootfs.py

These tests interpret actual C functions with simulated devices/Ext2 metadata.
They cover device routing, shared inodes/tables, errors and exhausted pools;
VFS direct path delegation; real RAMFS create/read/write/truncate; Ext2 path,
creation and read-only/truncation checks; and boot/rootfs initialization. They
are not compiler or QEMU integration tests.

## Shared open file descriptions

vfs_open publishes a handle with references=1. vfs_file_get retains that same
handle for an inherited fork descriptor; the processes share its position and
private state. Each descriptor close drops one handle reference. Only the last
close invokes the filesystem close callback, clears the slot and puts the inode.
Two separate open calls still allocate two handles and retain two inode references.

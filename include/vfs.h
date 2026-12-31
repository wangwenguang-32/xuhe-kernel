#ifndef XUHE_VFS_H
#define XUHE_VFS_H
#include <list.h>
#include <stdint.h>
#include <device_id.h>
#include <block_device.h>
#include <char_device.h>
#define VFS_READ 1U
#define VFS_WRITE 2U
#define VFS_CREATE 4U
#define VFS_TRUNCATE 8U
#define VFS_PATH_MAX 128U
#define VFS_ERR_INVALID -1
#define VFS_ERR_NOT_FOUND -2
#define VFS_ERR_NO_SPACE -3
#define VFS_ERR_ACCESS -4
#define VFS_ERR_UNSUPPORTED -5
#define VFS_ERR_AGAIN -6
#define VFS_ERR_EXISTS -7
#define VFS_ERR_NOT_EMPTY -8
#define VFS_ERR_BUSY -9
#define VFS_ERR_NOT_DIRECTORY -10
#define VFS_ERR_IO -11
#define VFS_ERR_READ_ONLY -12
typedef struct vfs_superblock vfs_superblock_t;
typedef struct vfs_file vfs_file_t;
typedef struct vfs_inode vfs_inode_t;
typedef struct file_system_type file_system_type_t;

enum vfs_inode_type {
	VFS_INODE_REGULAR = 1,
	VFS_INODE_DIRECTORY,
	VFS_INODE_CHARACTER,
	VFS_INODE_BLOCK
};

/* Owned by the caller. No borrowed inode or driver pointers escape lookup. */
typedef struct vfs_dirent {
	uint64_t number;
	uint32_t type;
	char name[VFS_PATH_MAX];
} vfs_dirent_t;

/* Caller-owned snapshot. Times are in seconds since the Unix epoch. */
typedef struct vfs_stat {
	uint64_t number;
	uint64_t size;	 /* Bytes. */
	uint64_t blocks; /* Allocated storage in 512-byte units. */
	uint64_t atime;
	uint64_t mtime;
	uint64_t ctime; /* Last metadata change. */
	uint32_t type;
	uint32_t mode; /* Permission and special bits. */
	uint32_t uid;
	uint32_t gid;
	uint32_t links;
	device_id_t device; /* Backing device of the filesystem. */
	device_id_t rdev; /* Device represented by a character or block node. */
} vfs_stat_t;

/* A mounted filesystem owns its superblock, root and operation tables. */
struct vfs_super_operations {
	int (*sync)(vfs_superblock_t *);
	void (*evict_inode)(vfs_inode_t *);
	/* Drop borrowed traversal inodes before the next serialized lookup. */
	void (*prune_inodes)(vfs_superblock_t *);
};

struct vfs_superblock {
	device_id_t device; /* DEVICE_ID_INVALID for virtual filesystems. */
	uint32_t block_size;
	uint32_t readonly;
	vfs_inode_t *root;
	const struct vfs_super_operations *operations;
	const struct vfs_file_operations *file_ops;
	void *private_data;
	/* VFS owns these links. Zero-initialize them before first use. */
	file_system_type_t *fs_type;
	struct list_head fs_instance;
};

/* Returned lookup/create inodes are borrowed during serialized operations. */
struct vfs_inode_operations {
	int (*lookup)(vfs_inode_t *, const char *, vfs_inode_t **);
	int (*create)(vfs_inode_t *, const char *, vfs_inode_t **);
	int (*mkdir)(vfs_inode_t *, const char *, vfs_inode_t **);
	int (*unlink)(vfs_inode_t *, const char *);
	int (*rmdir)(vfs_inode_t *, const char *);
	int (*truncate)(vfs_inode_t *, uint64_t);
};

/* One shared object per loaded file. references counts open file descriptions.
 * Filesystems own inode storage; eviction is called at the last close.
 * All operations currently require serialized UP execution.
 */
struct vfs_inode {
	vfs_superblock_t *super;
	uint64_t number;
	uint64_t size;
	uint64_t blocks; /* Allocated storage in 512-byte units. */
	uint64_t atime;  /* Seconds since the Unix epoch. */
	uint64_t mtime;
	uint64_t ctime;  /* Last metadata change, not creation time. */
	uint32_t mode;   /* Permission and special bits; type is separate. */
	uint32_t uid;
	uint32_t gid;
	uint32_t type;
	uint32_t references;
	uint32_t links;
	const struct vfs_inode_operations *operations;
	/* Represented device, not the filesystem containing this inode. */
	device_id_t i_rdev;
	union {
		block_device_t *block_device;
		char_device_t *char_device;
	};
	void *private_data;
};

struct vfs_file_operations {
	/* The filesystem resolves a normalized, mount-relative path. On success
	 * it returns a borrowed inode and any per-open state in file.
	 */
	int (*open)(vfs_superblock_t *, const char *, uint32_t, vfs_file_t *);
	int32_t (*read)(vfs_file_t *, void *, uint32_t);
	int32_t (*write)(vfs_file_t *, const void *, uint32_t);
	int (*seek)(vfs_file_t *, uint64_t);
	void (*close)(vfs_file_t *);
	int (*readdir)(vfs_file_t *, vfs_dirent_t *);
};

struct vfs_file {
	vfs_inode_t *inode;
	uint32_t flags;
	uint64_t position;
	/* Per-open state. Device bindings are shared on the inode. */
	void *private_data;
	const struct vfs_file_operations *operations;
	uint32_t references; /* Inherited descriptors share the file position. */
	struct vfs_file *next; /* Live handle registry, owned by VFS. */
};

struct file_system_type {
	const char *name;
	uint32_t fs_flags;
	int (*get_sb)(device_id_t device, uint32_t flags,
		      vfs_superblock_t **result);
	void (*kill_sb)(vfs_superblock_t *sb);
	file_system_type_t *next;   /* Registered types, owned by VFS. */
	struct list_head fs_supers; /* Superblocks of this type only. */
};

struct vfs_mount {
	char path[VFS_PATH_MAX];
	uint32_t length;
	vfs_superblock_t *super;
};

/* Serialized registration. Keep the descriptor and name alive and stable.
 * Start with next == NULL. VFS initializes fs_supers on success. */
int register_filesystem(file_system_type_t *fs);
/* Only the registered object can be removed, once fs_supers is empty. */
int unregister_filesystem(file_system_type_t *fs);
file_system_type_t *get_fs_type(const char *name);

/* One instance per (registered type, device). Lookup borrows the result.
 * Register before mounting. Keep the object and device stable until removal. */
vfs_superblock_t *find_super(file_system_type_t *fs, device_id_t device);
int register_super(file_system_type_t *fs, vfs_superblock_t *sb);
/* Detach an unmounted instance. Its filesystem retains ownership. */
int unregister_super(vfs_superblock_t *sb);
/* Sync registered instances in registration order, stopping on first error. */
int vfs_sync_type(file_system_type_t *fs);

int vfs_init(void);
int vfs_mount(const char *path, vfs_superblock_t *super);
int vfs_regular_seek(vfs_file_t *file, uint64_t position);
int vfs_open(const char *path, uint32_t flags, vfs_file_t **result);

int vfs_stat(const char *path, vfs_stat_t *result);
int vfs_fstat(vfs_file_t *file, vfs_stat_t *result);

int vfs_readdir(vfs_file_t *file, vfs_dirent_t *entry);
int32_t vfs_read(vfs_file_t *file, void *buffer, uint32_t size);
int32_t vfs_write(vfs_file_t *file, const void *buffer, uint32_t size);
int vfs_seek(vfs_file_t *file, uint64_t absolute);
int vfs_file_get(vfs_file_t *file);
int vfs_close(vfs_file_t *file);
int vfs_truncate(vfs_file_t *file, uint64_t size);
int vfs_mkdir(const char *path);
int vfs_unlink(const char *path);
int vfs_rmdir(const char *path);
int vfs_sync(void);
int devfs_mount(const char *path);
extern vfs_superblock_t ramfs_superblock;
extern vfs_superblock_t devfs_superblock;
#endif

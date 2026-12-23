#ifndef XUHE_VFS_H
#define XUHE_VFS_H
#include <stdint.h>
#include <device_id.h>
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
typedef struct vfs_file vfs_file_t;
typedef struct vfs_inode vfs_inode_t;

enum vfs_inode_type {
	VFS_INODE_REGULAR = 1,
	VFS_INODE_DIRECTORY,
	VFS_INODE_CHARACTER,
	VFS_INODE_BLOCK
};

/* Returned lookup/create inodes are borrowed during serialized operations. */
struct vfs_inode_operations {
	int (*lookup)(vfs_inode_t *, const char *, vfs_inode_t **);
	int (*create)(vfs_inode_t *, const char *, vfs_inode_t **);
	int (*mkdir)(vfs_inode_t *, const char *, vfs_inode_t **);
	int (*unlink)(vfs_inode_t *, const char *);
	int (*rmdir)(vfs_inode_t *, const char *);
};

/* One shared object per loaded file. references counts open file descriptions.
 * Filesystems own inode storage; eviction is called at the last close.
 * All operations currently require serialized UP execution.
 */
struct vfs_inode {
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
	void *private_data;
	void (*evict)(vfs_inode_t *inode);
};
typedef struct {
	/* Required: owns normalized mount-relative lookup/create and preparation.
	 * VFS preinitializes file flags/position/operations. On success set inode
	 * (borrowed until VFS takes a reference) and any per-open state.
	 */
	int (*open)(void *context, const char *path, uint32_t flags,
		    vfs_file_t *file);
	int32_t (*read)(vfs_file_t *, void *, uint32_t);
	int32_t (*write)(vfs_file_t *, const void *, uint32_t);
	int (*mkdir)(void *context, const char *path);
	int (*sync)(void *context);
	void (*close)(vfs_file_t *);
	vfs_inode_t *(*root)(void *context);
	int (*truncate)(vfs_inode_t *, uint64_t);
} vfs_operations_t;
struct vfs_file {
	vfs_inode_t *inode;
	uint32_t flags;
	uint64_t position;
	/* Per-open state; device handles cache their registered device here. */
	void *private_data;
	const vfs_operations_t *operations;
	uint32_t active;
	uint32_t references; /* Shared open handle: fork/dup share position. */
	uint32_t seekable;
};
/* Kernel handles/buffers only. Serialized UP calls.
 * Mounts and operation tables live permanently; no unmount currently. */
/* Requires / to be mounted; verifies/creates /dev and mounts DEVFS there. */
int vfs_init(void);
int vfs_mount(const char *path, const vfs_operations_t *operations,
	      void *context);
int vfs_open(const char *path, uint32_t flags, vfs_file_t **result);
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
extern const vfs_operations_t ramfs_operations;
extern const vfs_operations_t devfs_operations;
#endif

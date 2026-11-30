#ifndef MYOS_VFS_H
#define MYOS_VFS_H
#include <stdint.h>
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
typedef struct vfs_file vfs_file_t;
typedef struct {
	int (*open)(void *context, const char *path, uint32_t flags,
		    vfs_file_t *file);
	int32_t (*read)(vfs_file_t *, void *, uint32_t);
	int32_t (*write)(vfs_file_t *, const void *, uint32_t);
	int (*mkdir)(void *context, const char *path);
	int (*sync)(void *context);
	void (*close)(vfs_file_t *);
} vfs_operations_t;
struct vfs_file {
	uint32_t flags;
	uint64_t position;
	void *private_data;
	const vfs_operations_t *operations;
	uint32_t active;
	uint32_t seekable;
	uint32_t
		device_kind; /* devfs: 1 character, 2 block; 0 ordinary file. */
};
/* Kernel handles/buffers only. Serialized UP calls, no process fd table yet.
 * Mounts and operation tables live permanently; no unmount currently. */
int vfs_init(void);
int vfs_mount(const char *path, const vfs_operations_t *operations,
	      void *context);
int vfs_open(const char *path, uint32_t flags, vfs_file_t **result);
int32_t vfs_read(vfs_file_t *file, void *buffer, uint32_t size);
int32_t vfs_write(vfs_file_t *file, const void *buffer, uint32_t size);
int vfs_seek(vfs_file_t *file, uint64_t absolute);
int vfs_close(vfs_file_t *file);
int vfs_mkdir(const char *path);
int vfs_sync(void);
extern const vfs_operations_t ramfs_operations;
extern const vfs_operations_t devfs_operations;
#endif

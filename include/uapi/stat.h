#ifndef XUHE_UAPI_STAT_H
#define XUHE_UAPI_STAT_H

/* Xuhe i386 stat ABI. Both calls write the same fixed-size record. */
#define XUHE_STAT_SIZE 80
#define XUHE_STAT_REGULAR 1
#define XUHE_STAT_DIRECTORY 2
#define XUHE_STAT_CHARACTER 3
#define XUHE_STAT_BLOCK 4

#ifndef __ASSEMBLER__
#include <stdint.h>

struct xuhe_stat {
	uint64_t st_ino;
	uint64_t st_size;   /* Bytes. */
	uint64_t st_blocks; /* Allocated 512-byte units. */
	uint64_t st_atime;  /* Times are seconds since the Unix epoch. */
	uint64_t st_mtime;
	uint64_t st_ctime;
	uint32_t st_type; /* XUHE_STAT_* */
	uint32_t st_mode; /* Permission and special bits. */
	uint32_t st_uid;
	uint32_t st_gid;
	uint32_t st_nlink;
	uint32_t st_dev;
	uint32_t st_rdev;
	uint32_t reserved; /* Always zero. */
};
#endif

#endif

/* Exercise the real dispatcher, user copies, VFS and RAMFS on the host. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <process.h>
#include <syscall.h>
#include <uapi/stat.h>
#include <vfs.h>
#include <highmem.h>

#define BASE 0x08048000U
#define PATH_ADDR (BASE + PAGE_SIZE - 2)
#define OUT_ADDR (BASE + 2 * PAGE_SIZE - 8)

static uint8_t pages[3 * PAGE_SIZE];
static int last_page_readonly;
static task_t task;
task_t *current = &task;

int devfs_mount(const char *path)
{
	(void)path;
	abort();
}

int vm_resolve_user_page(mm_struct_t *mm, uint32_t address, int writable,
			 uint32_t sp, uint32_t *physical)
{
	(void)mm;
	(void)sp;
	if (address < BASE || address - BASE >= sizeof(pages))
		return -1;
	if (writable && last_page_readonly && address >= BASE + 2 * PAGE_SIZE)
		return -1;
	*physical = address;
	return 0;
}

void *kmap_page(uint32_t physical)
{
	assert(physical >= BASE && physical - BASE < sizeof(pages));
	return pages + (physical - BASE);
}

int kunmap_page(void *address)
{
	(void)address;
	return 0;
}

/* Unrelated dispatcher branches must stay unreachable. */
void schedule(void)
{
	abort();
}

void task_exit(int32_t status)
{
	(void)status;
	abort();
}

int do_fork(const uint32_t *frame)
{
	(void)frame;
	abort();
}

int vm_brk(mm_struct_t *mm, uint32_t end)
{
	(void)mm;
	(void)end;
	abort();
}

uint32_t vm_get_brk(mm_struct_t *mm)
{
	(void)mm;
	abort();
}

void vga_putchar(uint8_t c)
{
	(void)c;
	abort();
}

static int32_t invoke(uint32_t number, uint32_t arg, uint32_t out)
{
	struct syscall_frame frame = {
		.cs = 0x1b,
		.eax = number,
		.ebx = arg,
		.ecx = out,
	};

	return syscall_dispatch(&frame);
}

static int check_query(uint32_t number, uint32_t arg, uint32_t links)
{
	const char *name = number == SYS_STAT ? "sys_stat" : "sys_fstat";
	uint8_t *output = pages + (OUT_ADDR - BASE);
	struct xuhe_stat info;
	int result;

	memset(output - 1, 0xa5, sizeof(info) + 2);
	result = invoke(number, arg, OUT_ADDR);
	if (result == SYS_ERR_NOT_IMPLEMENTED) {
		assert(output[0] == 0xa5);
		fprintf(stderr, "%s pending (-38) in file_syscalls.c\n", name);
		return 1;
	}
	assert(result == 0);
	memcpy(&info, output, sizeof(info));
	assert(info.st_ino == current->files[0]->inode->number);
	assert(info.st_size == 5 && info.st_nlink == links);
	assert(info.st_type == XUHE_STAT_REGULAR && info.st_mode == 0644);
	assert(!info.st_dev && !info.st_rdev && !info.reserved);
	assert(output[-1] == 0xa5 && output[sizeof(info)] == 0xa5);
	assert(current->files[0]->position == 5);
	assert(current->files[0]->references == 1);
	assert(current->files[0]->inode->references == 1);
	assert(invoke(number, arg, 0) == -14);
	assert(invoke(number, arg, USER_SPACE_END - 1) == -14);
	last_page_readonly = 1;
	memset(output, 0xa5, sizeof(info));
	assert(invoke(number, arg, OUT_ADDR) == -14);
	assert(output[0] == 0xa5);
	last_page_readonly = 0;
	return 0;
}

int main(int argc, char **argv)
{
	int stat_test = argc == 1 || !strcmp(argv[1], "stat");
	int fstat_test = argc == 1 || !strcmp(argv[1], "fstat");
	uint8_t *path = pages + (PATH_ADDR - BASE);
	struct xuhe_stat info;
	int pending = 0;

	assert(vfs_mount("/", &ramfs_superblock) == 0);
	memset(path, 'x', VFS_PATH_MAX);
	assert(sys_open(PATH_ADDR, VFS_READ) == VFS_ERR_INVALID);
	memcpy(path, "/file", sizeof("/file"));
	assert(sys_open(PATH_ADDR, VFS_CREATE | VFS_WRITE) == 0);
	assert(vfs_write(current->files[0], "hello", 5) == 5);

	if (stat_test) {
		pending = check_query(SYS_STAT, PATH_ADDR, 1);
		if (!pending) {
			assert(invoke(SYS_STAT, 0, OUT_ADDR) == -14);
			memset(path, 'x', VFS_PATH_MAX);
			assert(invoke(SYS_STAT, PATH_ADDR, OUT_ADDR) ==
			       VFS_ERR_INVALID);
			memcpy(path, "/", sizeof("/"));
			assert(invoke(SYS_STAT, PATH_ADDR, OUT_ADDR) == 0);
			memcpy(&info, pages + (OUT_ADDR - BASE), sizeof(info));
			assert(info.st_type == XUHE_STAT_DIRECTORY);
			memcpy(path, "/file", sizeof("/file"));
		}
	}
	assert(vfs_unlink("/file") == 0);
	if (stat_test && !pending) {
		assert(invoke(SYS_STAT, PATH_ADDR, OUT_ADDR) ==
		       VFS_ERR_NOT_FOUND);
		puts("sys_stat passed");
	}
	if (fstat_test) {
		if (check_query(SYS_FSTAT, 0, 0)) {
			pending = 1;
		} else {
			assert(invoke(SYS_FSTAT, TASK_MAX_FILES, OUT_ADDR) ==
			       -9);
			assert(invoke(SYS_FSTAT, 1, OUT_ADDR) == -9);
			assert(invoke(SYS_CLOSE, 0, 0) == 0);
			assert(invoke(SYS_FSTAT, 0, OUT_ADDR) == -9);
			puts("sys_fstat passed");
		}
	}
	if (current->files[0])
		assert(invoke(SYS_CLOSE, 0, 0) == 0);
	return pending;
}

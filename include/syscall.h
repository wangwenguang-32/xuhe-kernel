#ifndef XUHE_SYSCALL_H
#define XUHE_SYSCALL_H
/* POSIX does not define trap numbers. These follow the Linux i386 ABI.
 * Defining a number does not imply the corresponding call is implemented. */
#define SYS_EXIT 1
#define SYS_FORK 2
#define SYS_READ 3
#define SYS_WRITE 4
#define SYS_OPEN 5
#define SYS_CLOSE 6
#define SYS_WAITPID 7
#define SYS_BRK 45
#define SYS_STAT 106
#define SYS_FSTAT 108
#define SYS_SCHED_YIELD 158

/* Xuhe Kernel-only wait-for-wakeup operation; NOT POSIX wait()/waitpid(). */
#define SYS_XUHE_WAIT 0x10000
/* Debug console: EBX=user buffer, ECX=length; bypasses VFS. */
#define SYS_XUHE_CONSOLE_WRITE 0x10001
#define SYS_ERR_NOT_IMPLEMENTED (-38)

#ifndef __ASSEMBLER__
#include <stdint.h>
/* EAX number; EBX/ECX/EDX arguments; EAX signed result.
 * Open flags are VFS_READ/WRITE/CREATE/TRUNCATE, not Linux O_*.
 * Descriptors start at 0; stdin/stdout/stderr are not preopened.
 * I/O may be short (at most 4096 bytes per call).
 * brk: EBX=0 queries; returns the current byte break, including on failure.
 * fork: parent receives child PID; child receives 0. waitpid is not implemented.
 */
struct syscall_frame {
	uint32_t eax, ebx, ecx, edx, esi, edi, ebp;
	uint32_t fs, es, ds;
	uint32_t eip, cs, eflags, esp, ss;
};
int32_t sys_open(uint32_t user_path, uint32_t flags);
/* EBX holds the path or fd. ECX points to the result in uapi/stat.h. */
int32_t sys_stat(uint32_t user_path, uint32_t user_result);
int32_t sys_fstat(uint32_t fd, uint32_t user_result);
int32_t sys_read(uint32_t fd, uint32_t user_buffer, uint32_t count);
int32_t sys_write(uint32_t fd, uint32_t user_buffer, uint32_t count);
int32_t sys_close(uint32_t fd);
int32_t sys_console_write(uint32_t user_buffer, uint32_t count);
int32_t syscall_dispatch(const struct syscall_frame *frame);
#endif /* !__ASSEMBLER__ */
#endif /* XUHE_SYSCALL_H */

#include <syscall.h>
#include <process.h>
#include <scheduler.h>

int32_t syscall_dispatch(const struct syscall_frame *frame)
{
	if (!frame || (frame->cs & 3U) != 3U || !current)
		return -38;
	switch (frame->eax) {
	case SYS_SCHED_YIELD:
		schedule();
		return 0;
	case SYS_XUHE_WAIT:
		current->state = TASK_INTERRUPTIBLE;
		schedule();
		return 0;
	case SYS_XUHE_CONSOLE_WRITE:
		return sys_console_write(frame->ebx, frame->ecx);
	case SYS_OPEN:
		return sys_open(frame->ebx, frame->ecx);
	case SYS_READ:
		return sys_read(frame->ebx, frame->ecx, frame->edx);
	case SYS_WRITE:
		return sys_write(frame->ebx, frame->ecx, frame->edx);
	case SYS_CLOSE:
		return sys_close(frame->ebx);
	default:
		return -38;
	}
}

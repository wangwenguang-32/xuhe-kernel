#include <syscall.h>
#include <process.h>
#include <scheduler.h>
#include <printf.h>

static int32_t dispatch_user_call(const struct syscall_frame *frame)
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

/* Boot init has no error-output descriptor yet. */
int32_t syscall_dispatch(const struct syscall_frame *frame)
{
	int trace = frame && current && current == init_process &&
		(frame->eax == SYS_OPEN || frame->eax == SYS_WRITE ||
		 frame->eax == SYS_CLOSE);
	int32_t result;

	if (trace) {
		printf("[init syscall] nr=%u cs=0x%x\n",
		       frame->eax, frame->cs);
		printf("[init syscall] arg1=0x%x arg2=0x%x arg3=%u\n",
		       frame->ebx, frame->ecx, frame->edx);
	}
	if (frame && current && current == init_process &&
	    frame->eax == SYS_XUHE_WAIT)
		printf("[init syscall] user init reached wait.\n");
	result = dispatch_user_call(frame);
	if (trace)
		printf("[init syscall] nr=%u result=%d\n", frame->eax, result);
	return result;
}

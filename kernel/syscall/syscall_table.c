#include <syscall.h>
#include <process.h>
#include <scheduler.h>

int32_t syscall_dispatch(const struct syscall_frame *frame)
{
	if (!frame || (frame->cs & 3U) != 3U || !current)
		return SYS_ERR_NOT_IMPLEMENTED;
	current->user_stack_pointer = frame->esp;
	switch (frame->eax) {
	case SYS_EXIT:
		task_exit((frame->ebx & 0xffU) << 8);
	case SYS_FORK:
		return do_fork((const uint32_t *)frame);
	case SYS_BRK:
		/* Linux raw brk ABI: return the old break on failure. */
		if (frame->ebx)
			vm_brk(current->mm, frame->ebx);
		return vm_get_brk(current->mm);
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
	case SYS_STAT:
		return sys_stat(frame->ebx, frame->ecx);
	case SYS_FSTAT:
		return sys_fstat(frame->ebx, frame->ecx);
	case SYS_READ:
		return sys_read(frame->ebx, frame->ecx, frame->edx);
	case SYS_WRITE:
		return sys_write(frame->ebx, frame->ecx, frame->edx);
	case SYS_CLOSE:
		return sys_close(frame->ebx);
	default:
		return SYS_ERR_NOT_IMPLEMENTED;
	}
}

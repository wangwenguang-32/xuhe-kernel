#include <process.h>
#include <physical_memory.h>
#include <direct_map.h>
#include <kernel.h>
#include <pid.h>
#include <vfs.h>
#include <irqflags.h>

extern void fork_return(void);

int do_fork(const uint32_t *frame)
{
	uint32_t irq, physical, i, *child_frame;
	task_t *child;
	task_context_t *context;
	int32_t pid;

	if (!current || !frame || (frame[11] & 3U) != 3U ||
	    (current->flags & TASK_FLAG_KERNEL_THREAD))
		return -1;
	irq = local_irq_save();
	pid = pid_alloc();
	if (pid == PID_INVALID)
		goto failed_pid;
	physical = alloc_page(GFP_KERNEL | __GFP_ZERO);
	if (!physical)
		goto failed_page;
	child = direct_map_pointer(physical);
	*child = *current;
	child->pid = pid;
	child->ppid = current->pid;
	child->state = TASK_NEW;
	child->flags &= ~(TASK_FLAG_IN_SYSCALL | TASK_FLAG_NEED_RESCHED);
	child->on_cpu = 0;
	child->time_slice = PROCESS_TIME_SLICE;
	child->exit_code = 0;
	child->sleep_ticks = 0;
	child->mm = 0;
	INIT_LIST_HEAD(&child->ready_node);
	INIT_LIST_HEAD(&child->all_tasks_node);
	INIT_LIST_HEAD(&child->sibling_node);
	INIT_LIST_HEAD(&child->block_node);
	INIT_LIST_HEAD(&child->sleep_node);
	for (i = 0; i < TASK_MAX_FILES; i++)
		child->files[i] = 0;
	for (i = 0; i < TASK_MAX_FILES; i++) {
		if (!current->files[i])
			continue;
		if (vfs_file_get(current->files[i]))
			goto failed_child;
		child->files[i] = current->files[i];
	}
	child->mm = mm_create();
	if (!child->mm || mm_copy(child->mm, current->mm))
		goto failed_child;
	/* Ten saved register slots followed by the five-word user iret frame. */
	child_frame = (uint32_t *)((uint32_t)child + PAGE_SIZE) - 15;
	for (i = 0; i < 15; i++)
		child_frame[i] = frame[i];
	child_frame[0] = 0;
	context = (task_context_t *)child_frame - 1;
	*context = (task_context_t){0};
	context->eip = (uint32_t)fork_return;
	child->context = context;
	child->state = TASK_READY;
	list_add_tail(&child->all_tasks_node, &all_task_head);
	list_add_tail(&child->ready_node, &ready_task_head);
	local_irq_restore(irq);
	return pid;
failed_child:
	mm_release(child->mm);
	for (i = 0; i < TASK_MAX_FILES; i++)
		if (child->files[i])
			vfs_close(child->files[i]);
	physical_page_put(physical);
failed_page:
	pid_free(pid);
failed_pid:
	local_irq_restore(irq);
	return -1;
}

#include <process.h>
#include <scheduler.h>
#include <kernel.h>
#include <gdt.h>
#include <irqflags.h>
#include <printf.h>
extern struct tss_struct tss_globel;

/* UP round-robin scheduler with a dedicated idle fallback. */
void schedule(void)
{
	uint32_t flags = local_irq_save();
	task_t *prev = current, *next;
	if (!prev || !init_task0) {
		local_irq_restore(flags);
		return;
	}
	if (list_empty(&ready_task_head)) {
		if (prev->state == TASK_RUNNING && prev != init_task0) {
			prev->time_slice = PROCESS_TIME_SLICE;
			local_irq_restore(flags);
			return;
		}
		next = init_task0;
	} else
		next = list_entry(ready_task_head.next, task_t, ready_node);
	if (next == prev || (next != init_task0 && next->state != TASK_READY) ||
	    !next->context || !next->mm || !next->mm->pgd) {
		local_irq_restore(flags);
		return;
	}
	if (next != init_task0) {
		list_del(&next->ready_node);
		INIT_LIST_HEAD(&next->ready_node);
	}
	if (prev->state == TASK_RUNNING && prev != init_task0) {
		prev->state = TASK_READY;
		list_add_tail(&prev->ready_node, &ready_task_head);
	}
	if (prev == init_task0)
		prev->state = TASK_READY;
	next->state = TASK_RUNNING;
	next->time_slice = PROCESS_TIME_SLICE;
	next->on_cpu = 0; /* CPU number, not a boolean. */
	tss_globel.esp0 = (uint32_t)next + PAGE_SIZE;
	tss_globel.ss0 = SEG_KERNEL_DATA;
	if (!prev->mm || !prev->mm->pgd) {
		printf("[sched] invalid previous address space\n");
		for (;;)
			__asm__ volatile("cli; hlt");
	}

	if (prev->mm->pgd != next->mm->pgd) {
		uint32_t physical = (uint32_t)next->mm->pgd - PAGE_OFFSET;
		__asm__ volatile("movl %0, %%cr3" ::"r"(physical) : "memory");
	}
	current = next;
	swtch(&prev->context, &next->context);
	/* Runs when this task is selected again, on its own saved stack. */
	local_irq_restore(flags);
}

/* Hardware-independent tick policy; callers need not manage IRQ exclusion. */
void scheduler_tick(void)
{
	uint32_t flags = local_irq_save();

	if (current && current->state == TASK_RUNNING) {
		if (current->time_slice)
			current->time_slice--;
		if (!current->time_slice)
			schedule();
	}
	local_irq_restore(flags);
}

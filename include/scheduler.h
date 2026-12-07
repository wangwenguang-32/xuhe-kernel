#ifndef XUHE_SCHEDULER_H
#define XUHE_SCHEDULER_H
#include <process.h>

#define save_com_regs()                                                        \
	__asm__ __volatile__("pushl %eax\n\t"                                  \
			     "pushl %ebx\n\t"                                  \
			     "pushl %ecx\n\t"                                  \
			     "pushl %edx\n\t"                                  \
			     "pushl %esi\n\t"                                  \
			     "pushl %edi\n\t"                                  \
			     "pushl %ebp\n\t"                                  \
			     "push  %ds \n\t"                                  \
			     "push  %es \n\t"                                  \
			     "push  %fs \n\t")

#define restore_com_regs()                                                     \
	__asm__ __volatile__("pop  %fs\n\t"                                    \
			     "pop  %es\n\t"                                    \
			     "pop  %ds\n\t"                                    \
			     "popl %ebp\n\t"                                   \
			     "popl %edi\n\t"                                   \
			     "popl %esi\n\t"                                   \
			     "popl %edx\n\t"                                   \
			     "popl %ecx\n\t"                                   \
			     "popl %ebx\n\t"                                   \
			     "popl %eax\n\t")

void schedule(void);
/* Account one timer tick and schedule when the current slice expires. */
void scheduler_tick(void);
void swtch(task_context_t **old_context, task_context_t **new_context);

#endif
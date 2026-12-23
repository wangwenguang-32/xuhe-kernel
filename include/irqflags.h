#ifndef XUHE_IRQFLAGS_H
#define XUHE_IRQFLAGS_H

#include <stdint.h>

/* Mask interrupts on this CPU only. Restore nested saves in reverse order. */
static inline uint32_t local_irq_save(void)
{
	uint32_t flags;

	__asm__ volatile("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
	return flags;
}

static inline void local_irq_restore(uint32_t flags)
{
	__asm__ volatile("pushl %0; popfl" : : "r"(flags) : "memory", "cc");
}

#endif

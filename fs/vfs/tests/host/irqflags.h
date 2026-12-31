#ifndef VFS_HOST_IRQFLAGS_H
#define VFS_HOST_IRQFLAGS_H

#include <stdint.h>

/* Only the single-threaded host test includes this directory. */
static inline uint32_t local_irq_save(void)
{
	return 0;
}

static inline void local_irq_restore(uint32_t flags)
{
	(void)flags;
}

#endif

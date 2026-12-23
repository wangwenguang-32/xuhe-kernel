#include <memory.h>
#include <bootmem.h>
#include <physical_memory.h>
#include <heap.h>
#include <io_mapping.h>
#include <paging.h>
#include <irqflags.h>
#include <highmem.h>

static memory_state_t state;
static int initialization_error;

memory_state_t memory_get_state(void)
{
	return state;
}
int memory_get_init_error(void)
{
	return initialization_error;
}

int memory_init(void)
{
	uint32_t flags = local_irq_save();
	int result = 0;

	if (state == MEMORY_READY) {
		local_irq_restore(flags);
		return 0;
	}
	if (state != MEMORY_OFFLINE) {
		result = initialization_error ? initialization_error : -1;
		local_irq_restore(flags);
		return result;
	}
	state = MEMORY_INITIALIZING;
	if (bootmem_init())
		result = MEMORY_ERR_PHYSICAL;
	else if (paging_init())
		result = MEMORY_ERR_PAGING;
	else if (physical_memory_init())
		result = MEMORY_ERR_PHYSICAL;
	bootmem_destroy();

	if (!result) {
		if (io_mapping_init() || highmem_init())
			result = MEMORY_ERR_VIRTUAL;
		else if (heap_init())
			result = MEMORY_ERR_HEAP;
	}

	if (result) {
		initialization_error = result;
		state = MEMORY_FAILED;
	} else {
		state = MEMORY_READY;
	}
	local_irq_restore(flags);
	return result;
}

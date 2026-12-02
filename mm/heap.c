#include <heap.h>
#include <slab.h>
#include <physical_memory.h>
#include <direct_map.h>
#include <mm_lock.h>
#include <stdint.h>

#define LARGE_MAGIC 0x48454150U
#define CLASS_COUNT 8U

/* Keep large allocations aligned to at least eight bytes on i386. */
struct large_object {
	uint32_t magic;
	uint32_t pages;
	uint32_t reserved[2];
};

static const uint32_t class_sizes[CLASS_COUNT] = {16,  32,  64,	  128,
						  256, 512, 1024, 2048};
static const char *const class_names[CLASS_COUNT] = {
	"kmalloc-16",  "kmalloc-32",  "kmalloc-64",   "kmalloc-128",
	"kmalloc-256", "kmalloc-512", "kmalloc-1024", "kmalloc-2048"};
static struct kmem_cache caches[CLASS_COUNT];
static int heap_ready;

int _init_kmalloc(void)
{
	uint32_t i;

	if (heap_ready)
		return 0;
	for (i = 0; i < CLASS_COUNT; i++) {
		if (kmem_cache_init(&caches[i], class_names[i], class_sizes[i],
				    8)) {
			while (i)
				kmem_cache_destroy(&caches[--i]);
			return -1;
		}
	}
	heap_ready = 1;
	return 0;
}

uint32_t kmalloc(uint32_t size)
{
	uint32_t i, physical, pages;
	struct large_object *object;

	if (!heap_ready || !size || size > UINT32_MAX - sizeof(*object) - 4095U)
		return 0;
	for (i = 0; i < CLASS_COUNT; i++)
		if (size <= class_sizes[i])
			return (uint32_t)kmem_cache_alloc(&caches[i]);
	pages = (size + sizeof(*object) + 4095U) >> 12;
	physical = alloc_pages(pages, GFP_KERNEL);
	if (!physical)
		return 0;
	object = direct_map_pointer(physical);
	object->magic = LARGE_MAGIC;
	object->pages = pages;
	object->reserved[0] = 0;
	object->reserved[1] = 0;
	return (uint32_t)(object + 1);
}

uint32_t kzalloc(uint32_t size)
{
	uint8_t *pointer = (void *)kmalloc(size);
	uint32_t i;

	if (pointer)
		for (i = 0; i < size; i++)
			pointer[i] = 0;
	return (uint32_t)pointer;
}

void kfree(void *pointer)
{
	struct large_object *object;
	uint32_t flags, physical, pages;

	if (!pointer || direct_map_physical(pointer, &physical))
		return;
	flags = mm_irq_save();
	if (physical_page_refcount(physical & ~4095U) != 1)
		goto out;
	/* Large allocations always return the address just after the page header. */
	if ((physical & 4095U) != sizeof(*object)) {
		(void)slab_free(pointer);
		goto out;
	}
	object = direct_map_pointer(physical & ~4095U);
	if (object->magic != LARGE_MAGIC)
		goto out;
	pages = object->pages;
	object->magic = 0;
	if (free_pages_checked(physical & ~4095U, pages))
		object->magic = LARGE_MAGIC;
out:
	mm_irq_restore(flags);
}

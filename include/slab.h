#ifndef XUHE_SLAB_H
#define XUHE_SLAB_H

#include <stdint.h>

#define SLAB_MAX_OBJECT_SIZE 2048U

struct slab;

/* Cache descriptors must remain alive until kmem_cache_destroy() succeeds. */
struct kmem_cache {
	const char *name;
	uint32_t object_size;
	uint32_t stride;
	uint32_t alignment;
	uint32_t magic;
	uint32_t slab_count;
	uint32_t active_objects;
	struct slab *partial;
	struct slab *full;
};

/* Use a zero-initialized descriptor; no allocation is needed for init. */
int kmem_cache_init(struct kmem_cache *cache, const char *name, uint32_t size,
		    uint32_t alignment);
int kmem_cache_destroy(struct kmem_cache *cache);
void *kmem_cache_alloc(struct kmem_cache *cache);
int kmem_cache_free(struct kmem_cache *cache, void *object);

/* Resolve the owning cache from a kmalloc/slab object and release it. */
int slab_free(void *object);

#endif

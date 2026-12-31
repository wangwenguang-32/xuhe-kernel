/* Use host memory for file handles when testing the VFS outside the kernel. */
#include <stdlib.h>
#include <slab.h>

int kmem_cache_init(struct kmem_cache *cache, const char *name, uint32_t size,
		    uint32_t alignment)
{
	(void)name;
	(void)alignment;
	cache->object_size = size;
	return 0;
}

void *kmem_cache_alloc(struct kmem_cache *cache)
{
	return malloc(cache->object_size);
}

int kmem_cache_free(struct kmem_cache *cache, void *object)
{
	(void)cache;
	free(object);
	return 0;
}

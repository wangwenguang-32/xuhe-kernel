#include <slab.h>
#include <physical_memory.h>
#include <direct_map.h>
#include <irqflags.h>

#define SLAB_PAGE_SIZE 4096U
#define CACHE_MAGIC 0x43414348U
#define SLAB_MAGIC 0x534c4142U
#define SLAB_BITMAP_WORDS 16U

struct slab {
	uint32_t magic;
	struct kmem_cache *cache;
	struct slab *next;
	struct slab *previous;
	void *freelist;
	uint32_t offset;
	uint32_t capacity;
	uint32_t inuse;
	uint32_t allocated[SLAB_BITMAP_WORDS];
};

static void slab_link(struct slab **head, struct slab *slab)
{
	slab->previous = 0;
	slab->next = *head;
	if (*head)
		(*head)->previous = slab;
	*head = slab;
}

static void slab_unlink(struct slab **head, struct slab *slab)
{
	if (slab->previous)
		slab->previous->next = slab->next;
	else
		*head = slab->next;
	if (slab->next)
		slab->next->previous = slab->previous;
}

int kmem_cache_init(struct kmem_cache *cache, const char *name, uint32_t size,
		    uint32_t alignment)
{
	uint32_t flags;

	if (!cache || !size || size > SLAB_MAX_OBJECT_SIZE)
		return -1;
	if (alignment < 8)
		alignment = 8;
	if ((alignment & (alignment - 1)) || alignment > SLAB_MAX_OBJECT_SIZE)
		return -1;
	flags = local_irq_save();
	if (cache->magic == CACHE_MAGIC) {
		local_irq_restore(flags);
		return -1;
	}
	*cache = (struct kmem_cache){0};
	cache->name = name;
	cache->object_size = size;
	cache->alignment = alignment;
	cache->stride = (size + alignment - 1) & ~(alignment - 1);
	cache->magic = CACHE_MAGIC;
	local_irq_restore(flags);
	return 0;
}

static struct slab *slab_create(struct kmem_cache *cache)
{
	uint32_t physical = alloc_page(GFP_KERNEL), i;
	struct slab *slab;

	if (!physical)
		return 0;
	slab = direct_map_pointer(physical);
	*slab = (struct slab){0};
	slab->magic = SLAB_MAGIC;
	slab->cache = cache;
	slab->offset = (sizeof(*slab) + cache->alignment - 1) &
		       ~(cache->alignment - 1);
	slab->capacity = (SLAB_PAGE_SIZE - slab->offset) / cache->stride;
	if (!slab->capacity || slab->capacity > SLAB_BITMAP_WORDS * 32) {
		free_page(physical);
		return 0;
	}
	for (i = slab->capacity; i; i--) {
		void *object = (uint8_t *)slab + slab->offset +
			       (i - 1) * cache->stride;

		*(void **)object = slab->freelist;
		slab->freelist = object;
	}
	slab_link(&cache->partial, slab);
	cache->slab_count++;
	return slab;
}

/* Validate the slot boundary before reading a freelist link or bitmap bit. */
static int object_index(struct slab *slab, void *object, uint32_t *index)
{
	uint32_t offset = (uint32_t)object - (uint32_t)slab;

	if (offset < slab->offset || offset >= SLAB_PAGE_SIZE)
		return -1;
	offset -= slab->offset;
	if (offset % slab->cache->stride)
		return -1;
	*index = offset / slab->cache->stride;
	return *index < slab->capacity ? 0 : -1;
}

void *kmem_cache_alloc(struct kmem_cache *cache)
{
	uint32_t flags = local_irq_save(), index;
	struct slab *slab;
	void *object = 0;

	if (!cache || cache->magic != CACHE_MAGIC)
		goto out;
	slab = cache->partial;
	if (!slab)
		slab = slab_create(cache);
	if (!slab)
		goto out;
	object = slab->freelist;
	if (object_index(slab, object, &index) ||
	    (slab->allocated[index >> 5] & (1U << (index & 31U)))) {
		object = 0;
		goto out;
	}
	slab->freelist = *(void **)object;
	slab->allocated[index >> 5] |= 1U << (index & 31U);
	slab->inuse++;
	cache->active_objects++;
	if (slab->inuse == slab->capacity) {
		slab_unlink(&cache->partial, slab);
		slab_link(&cache->full, slab);
	}
out:
	local_irq_restore(flags);
	return object;
}

static int slab_release(struct kmem_cache *cache, void *object)
{
	uint32_t physical, index, mask;
	struct slab *slab;

	if (direct_map_physical(object, &physical))
		return -1;
	physical &= ~4095U;
	if (physical_page_refcount(physical) != 1)
		return -1;
	slab = direct_map_pointer(physical);
	if (slab->magic != SLAB_MAGIC || !slab->cache ||
	    (cache && slab->cache != cache))
		return -1;
	cache = slab->cache;
	if (cache->magic != CACHE_MAGIC || object_index(slab, object, &index))
		return -1;
	mask = 1U << (index & 31U);
	if (!(slab->allocated[index >> 5] & mask))
		return -1;
	if (slab->inuse == slab->capacity) {
		slab_unlink(&cache->full, slab);
		slab_link(&cache->partial, slab);
	}
	slab->allocated[index >> 5] &= ~mask;
	*(void **)object = slab->freelist;
	slab->freelist = object;
	slab->inuse--;
	cache->active_objects--;
	/* No empty-page retention: return fully unused slabs immediately. */
	if (!slab->inuse) {
		slab_unlink(&cache->partial, slab);
		cache->slab_count--;
		slab->magic = 0;
		free_page(physical);
	}
	return 0;
}

int kmem_cache_free(struct kmem_cache *cache, void *object)
{
	uint32_t flags;
	int result;

	if (!cache || !object)
		return -1;
	flags = local_irq_save();
	result = slab_release(cache, object);
	local_irq_restore(flags);
	return result;
}

int slab_free(void *object)
{
	uint32_t flags = local_irq_save();
	int result = object ? slab_release(0, object) : -1;

	local_irq_restore(flags);
	return result;
}

int kmem_cache_destroy(struct kmem_cache *cache)
{
	uint32_t flags = local_irq_save();
	int result = -1;

	if (cache && cache->magic == CACHE_MAGIC && !cache->slab_count &&
	    !cache->active_objects) {
		*cache = (struct kmem_cache){0};
		result = 0;
	}
	local_irq_restore(flags);
	return result;
}

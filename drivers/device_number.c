#include "device_number.h"
#include <common.h>
#include <device.h>
#include <irqflags.h>

/* No global numbering state. The caller selects either the character
 * namespace or the block namespace and keeps registration serialized. */
static struct device_region *by_driver(struct device_number_space *space,
				       const struct device_driver *driver)
{
	struct list_head *node;

	__list_for_each(node, &space->regions) {
		struct device_region *region =
			list_entry(node, struct device_region, node);

		if (region->driver == driver)
			return region;
	}
	return NULL;
}

struct device_region *
device_region_lookup_locked(struct device_number_space *space, uint32_t major)
{
	struct list_head *pos;

	__list_for_each(pos, &space->regions) {
		struct device_region *region =
			list_entry(pos, struct device_region, node);

		if (region->major == major)
			return region;
		if (region->major > major)
			break;
	}
	return NULL;
}

static struct device_region *free_slot(struct device_number_space *space)
{
	for (uint32_t i = 0; i < space->capacity; i++)
		if (!space->pool[i].driver)
			return &space->pool[i];
	return NULL;
}

/* The sorted list lets automatic allocation fill gaps left by reservations. */
static uint32_t free_major(struct device_number_space *space)
{
	struct list_head *node;
	uint32_t major = 1;

	__list_for_each(node, &space->regions) {
		struct device_region *region =
			list_entry(node, struct device_region, node);

		if (region->major != major)
			break;
		major++;
	}
	return major;
}

static void add_region(struct device_number_space *space,
		       struct device_region *region,
		       const struct device_driver *driver, device_id_t base,
		       uint32_t reserved_count)
{
	struct list_head *pos;

	region->driver = driver;
	region->major = device_id_major(base);
	region->first_minor = device_id_minor(base);
	region->next_minor = region->first_minor;
	region->reserved_count = reserved_count;
	INIT_LIST_HEAD(&region->devices);
	__list_for_each(pos, &space->regions) {
		if (list_entry(pos, struct device_region, node)->major >
		    region->major)
			break;
	}
	list_add_tail(&region->node, pos);
}

static void drop_region(struct device_region *region)
{
	list_del(&region->node);
	*region = (struct device_region){0};
}

device_id_t device_region_reserve(struct device_number_space *space,
				  const struct device_driver *driver,
				  uint32_t major, uint32_t first,
				  uint32_t count)
{
	struct device_region *region;
	device_id_t base = DEVICE_ID_INVALID;
	uint32_t flags;

	if (!driver || !driver->name || !*driver->name ||
	    major > DEVICE_NUMBER_MAX || first > DEVICE_NUMBER_MAX || !count ||
	    count > DEVICE_NUMBER_MAX + 1U - first)
		return DEVICE_ID_INVALID;

	flags = local_irq_save();
	if (by_driver(space, driver) ||
	    (major && device_region_lookup_locked(space, major)))
		goto out;
	region = free_slot(space);
	if (!region)
		goto out;
	base = device_id_make(major ? major : free_major(space), first);
	if (base)
		add_region(space, region, driver, base, count);
out:
	local_irq_restore(flags);
	return base;
}

int device_region_release(struct device_number_space *space,
			  const struct device_driver *driver)
{
	uint32_t flags = local_irq_save();
	struct device_region *region = by_driver(space, driver);
	int error = DEVICE_ERR_INVALID;

	if (region) {
		if (region->device_count)
			error = DEVICE_ERR_BUSY;
		else {
			drop_region(region);
			error = 0;
		}
	}
	local_irq_restore(flags);
	return error;
}

static uint32_t available_locked(const struct device_number_space *space,
				 const struct device_region *region)
{
	uint32_t available = space->capacity - space->count;

	if (region->reserved_count)
		available = MIN(available,
				region->reserved_count - region->device_count);
	return available;
}

/* Used by the partition scanner to validate a whole batch before insertion. */
uint32_t device_region_available(struct device_number_space *space,
				 const struct device_driver *driver)
{
	uint32_t flags = local_irq_save();
	struct device_region *region = by_driver(space, driver);
	uint32_t count = region ? available_locked(space, region) : 0;

	local_irq_restore(flags);
	return count;
}

int device_number_prepare_locked(struct device_number_space *space,
				 const struct device_driver *driver,
				 struct device_number_plan *plan)
{
	struct device_region *region;

	if (!driver || !plan)
		return DEVICE_ERR_INVALID;
	if (space->count >= space->capacity)
		return DEVICE_ERR_NO_SPACE;
	region = by_driver(space, driver);
	if (region) {
		if (!available_locked(space, region))
			return DEVICE_ERR_NO_SPACE;
		plan->id = device_id_make(region->major, region->next_minor);
	} else {
		region = free_slot(space);
		if (!region)
			return DEVICE_ERR_NO_SPACE;
		plan->id = device_id_make(free_major(space), 0);
	}
	if (!plan->id)
		return DEVICE_ERR_NO_SPACE;
	plan->region = region;
	plan->driver = driver;
	return 0;
}

void device_number_commit_locked(struct device_number_space *space,
				 const struct device_number_plan *plan,
				 struct list_head *node,
				 struct list_head *region_node)
{
	struct device_region *region = plan->region;
	uint32_t offset, limit;

	if (!region->driver)
		add_region(space, region, plan->driver, plan->id, 0);
	list_add_tail(node, &space->interfaces);
	list_add_tail(region_node, &region->devices);
	space->count++;
	region->device_count++;

	/* The bitmap is relative to first_minor, even for a high fixed ID.
	 * next_minor can be one past the end only while the region is full. */
	offset = device_id_minor(plan->id) - region->first_minor;
	region->used[offset / 32] |= 1U << (offset % 32);
	limit = space->capacity;
	if (region->reserved_count)
		limit = MIN(limit, region->reserved_count);
	do {
		offset++;
	} while (offset < limit &&
		 (region->used[offset / 32] & (1U << (offset % 32))));
	region->next_minor = region->first_minor + offset;
}

/* The typed registry has verified object identity and absence of users. */
void device_number_remove_locked(struct device_number_space *space,
				 device_id_t id, struct list_head *node,
				 struct list_head *region_node)
{
	struct device_region *region =
		device_region_lookup_locked(space, device_id_major(id));
	uint32_t minor = device_id_minor(id);
	uint32_t offset = minor - region->first_minor;

	list_del(node);
	list_del(region_node);
	*node = (struct list_head){0};
	*region_node = (struct list_head){0};
	space->count--;
	region->device_count--;
	region->used[offset / 32] &= ~(1U << (offset % 32));
	region->next_minor = MIN(region->next_minor, minor);
	if (!region->device_count && !region->reserved_count)
		drop_region(region);
}

int device_node_check_name(const char *name)
{
	if (!name || !*name || streq(name, ".") || streq(name, ".."))
		return DEVICE_ERR_INVALID;
	for (const char *p = name; *p; p++)
		if (*p == '/')
			return DEVICE_ERR_INVALID;
	if (char_device_find(name) || blk_device_find(name))
		return DEVICE_ERR_EXISTS;
	return 0;
}

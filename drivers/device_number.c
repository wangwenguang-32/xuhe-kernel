#include "device_number.h"
#include <common.h>
#include <device.h>
#include <irqflags.h>
#include <slab.h>

/* Region allocation and lookup. */
static struct device_region *region_alloc(struct device_number_space *space)
{
	struct device_region *region;

	region = kmem_cache_alloc(&space->region_cache);
	if (!region)
		return NULL;
	*region = (struct device_region){0};
	return region;
}

static struct device_region *
region_find_by_driver_locked(struct device_number_space *space,
			     const struct device_driver *driver)
{
	struct list_head *pos;

	__list_for_each(pos, &space->regions) {
		struct device_region *region =
			list_entry(pos, struct device_region, node);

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

static uint32_t find_free_major_locked(struct device_number_space *space)
{
	struct list_head *pos;
	uint32_t major = 1;

	__list_for_each(pos, &space->regions) {
		struct device_region *region =
			list_entry(pos, struct device_region, node);

		if (region->major != major)
			break;
		major++;
	}
	return major;
}

static uint32_t find_free_minor_locked(const struct device_region *region)
{
	uint32_t offset;

	for (offset = 0; offset < region->reserved_count; offset++) {
		if (!(region->used[offset / 32] & (1U << (offset % 32))))
			break;
	}
	/* A full region uses a one-past-the-end sentinel until removal. */
	return region->first_minor + offset;
}

static void region_insert_locked(struct device_number_space *space,
				 struct device_region *region,
				 const struct device_driver *driver,
				 device_id_t base, uint32_t reserved_count)
{
	struct list_head *pos;

	region->driver = driver;
	region->major = device_id_major(base);
	region->first_minor = device_id_minor(base);
	region->next_minor = region->first_minor;
	region->reserved_count = reserved_count;
	INIT_LIST_HEAD(&region->devices);
	__list_for_each(pos, &space->regions) {
		if (list_entry(pos, struct device_region, node)->major > region->major)
			break;
	}
	list_add_tail(&region->node, pos);
}

static int region_remove_locked(struct device_number_space *space,
				struct device_region *region)
{
	struct list_head *next = region->node.next;
	int error;

	list_del(&region->node);
	error = kmem_cache_free(&space->region_cache, region);
	if (error)
		list_add_tail(&region->node, next);
	return error;
}

device_id_t device_region_reserve(struct device_number_space *space,
				  const struct device_driver *driver,
				  uint32_t major, uint32_t first,
				  uint32_t reserved_count)
{
	struct device_region *region;
	device_id_t base = DEVICE_ID_INVALID;
	uint32_t flags;

	if (!space || !space->region_cache.object_size || !driver ||
	    !driver->name || !*driver->name ||
	    major > DEVICE_NUMBER_MAX || first > DEVICE_NUMBER_MAX ||
	    !reserved_count || reserved_count > DEVICE_REGION_SLOTS ||
	    reserved_count > DEVICE_NUMBER_MAX + 1U - first)
		return DEVICE_ID_INVALID;

	flags = local_irq_save();
	if (region_find_by_driver_locked(space, driver) ||
	    (major && device_region_lookup_locked(space, major)))
		goto out;
	if (!major)
		major = find_free_major_locked(space);
	if (major > DEVICE_NUMBER_MAX)
		goto out;
	region = region_alloc(space);
	if (!region)
		goto out;
	base = device_id_make(major, first);
	region_insert_locked(space, region, driver, base, reserved_count);
out:
	local_irq_restore(flags);
	return base;
}

int device_region_release(struct device_number_space *space,
			  const struct device_driver *driver)
{
	struct device_region *region;
	uint32_t flags;
	int error = DEVICE_ERR_INVALID;

	if (!space || !driver)
		return DEVICE_ERR_INVALID;

	flags = local_irq_save();
	region = region_find_by_driver_locked(space, driver);
	if (region) {
		if (region->device_count)
			error = DEVICE_ERR_BUSY;
		else
			error = region_remove_locked(space, region);
	}
	local_irq_restore(flags);
	return error;
}

uint32_t device_region_available(struct device_number_space *space,
				 const struct device_driver *driver)
{
	struct device_region *region;
	uint32_t flags, available = 0;

	if (!space || !driver)
		return 0;
	flags = local_irq_save();
	region = region_find_by_driver_locked(space, driver);
	if (region && region->device_count < region->reserved_count)
		available = region->reserved_count - region->device_count;
	local_irq_restore(flags);
	return available;
}

/* Preparation only borrows an existing reservation until commit. */
int device_number_prepare_locked(struct device_number_space *space,
				 const struct device_driver *driver,
				 struct device_number_plan *plan)
{
	struct device_region *region;

	if (!space || !driver || !plan)
		return DEVICE_ERR_INVALID;
	region = region_find_by_driver_locked(space, driver);
	if (!region)
		return DEVICE_ERR_INVALID;
	if (region->device_count >= region->reserved_count)
		return DEVICE_ERR_NO_SPACE;

	plan->id = device_id_make(region->major, region->next_minor);
	if (plan->id == DEVICE_ID_INVALID)
		return DEVICE_ERR_NO_SPACE;
	plan->region = region;
	return 0;
}

void device_number_commit_locked(struct device_number_space *space,
				 const struct device_number_plan *plan,
				 struct list_head *node,
				 struct list_head *region_node)
{
	struct device_region *region = plan->region;
	uint32_t offset;

	list_add_tail(node, &space->interfaces);
	list_add_tail(region_node, &region->devices);
	space->count++;
	region->device_count++;

	offset = device_id_minor(plan->id) - region->first_minor;
	region->used[offset / 32] |= 1U << (offset % 32);
	region->next_minor = find_free_minor_locked(region);
}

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

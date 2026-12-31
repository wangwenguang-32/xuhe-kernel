#ifndef XUHE_DEVICE_NUMBER_H
#define XUHE_DEVICE_NUMBER_H

#include <block_device.h>
#include <char_device.h>
#include <list.h>

/* Minors are allocated from the bottom of the range. At most the interface
 * capacity can be live, even when the reserved range spans all 16 bits. */
#define DEVICE_REGION_SLOTS                                                    \
	(MAX_CHAR_DEVICES > MAX_BLOCK_DEVICES ? MAX_CHAR_DEVICES               \
					      : MAX_BLOCK_DEVICES)

struct device_region {
	uint32_t major;
	const struct device_driver *driver;
	uint32_t next_minor;
	uint32_t device_count;
	struct list_head devices;
	struct list_head node;

	uint32_t first_minor;
	uint32_t reserved_count; /* Zero for an automatically created region. */
	uint32_t used[(DEVICE_REGION_SLOTS + 31) / 32];
};

/* Each subsystem supplies its own storage. Regions are ordered by major,
 * interfaces by registration order regardless of their major. */
struct device_number_space {
	struct list_head regions;
	struct list_head interfaces;
	struct device_region *pool;
	uint32_t capacity;
	uint32_t count;
};

#define DEVICE_NUMBER_SPACE_INIT(name, storage)                                \
	{                                                                      \
		.regions = LIST_HEAD_INIT(name.regions),                       \
		.interfaces = LIST_HEAD_INIT(name.interfaces),                 \
		.pool = (storage),                                             \
		.capacity = sizeof(storage) / sizeof((storage)[0]),            \
	}

/* A plan borrows an existing region or an unused slot. No state changes
 * until commit. Hold the same local IRQ guard across both calls. */
struct device_number_plan {
	struct device_region *region;
	const struct device_driver *driver;
	device_id_t id;
};

struct device_region *
device_region_lookup_locked(struct device_number_space *space, uint32_t major);
int device_number_prepare_locked(struct device_number_space *space,
				 const struct device_driver *driver,
				 struct device_number_plan *plan);
void device_number_commit_locked(struct device_number_space *space,
				 const struct device_number_plan *plan,
				 struct list_head *node,
				 struct list_head *region_node);
void device_number_remove_locked(struct device_number_space *space,
				 device_id_t id, struct list_head *node,
				 struct list_head *region_node);

device_id_t device_region_reserve(struct device_number_space *space,
				  const struct device_driver *driver,
				  uint32_t major, uint32_t first,
				  uint32_t count);
int device_region_release(struct device_number_space *space,
			  const struct device_driver *driver);
uint32_t device_region_available(struct device_number_space *space,
				 const struct device_driver *driver);

/* A flat /dev shares names across both kinds, but not numbers. */
int device_node_check_name(const char *name);

#endif

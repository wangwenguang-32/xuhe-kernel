#ifndef XUHE_TEST_COLLECT_H
#define XUHE_TEST_COLLECT_H

#include <device.h>

/* Host tests compare a single traversal with expected publication order. */
struct device_snapshot {
	struct device *items[MAX_DEVICES + MAX_BUS_DEVICES];
	uint32_t count;
};

static inline int collect_device(struct device *dev, void *data)
{
	struct device_snapshot *snapshot = data;

	if (snapshot->count == MAX_DEVICES + MAX_BUS_DEVICES)
		return DEVICE_ERR_NO_SPACE;
	snapshot->items[snapshot->count++] = dev;
	return 0;
}

#endif

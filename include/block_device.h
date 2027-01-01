#ifndef XUHE_BLOCK_DEVICE_H
#define XUHE_BLOCK_DEVICE_H

#include <device_id.h>
#include <list_types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLK_SECTOR_SIZE 512U
#define MAX_BLOCK_DEVICES 16U

/* Errors returned by blk_device_get_ref(). */
#define BLK_ERR_INVALID -1
#define BLK_ERR_NO_DEVICE -2
#define BLK_ERR_OVERFLOW -8

struct device;
struct device_driver;
extern const struct device_class block_class;
typedef struct block_device block_device_t;

/* Backend callbacks receive whole-disk LBAs. Flush is optional. */
typedef struct {
	int (*read)(block_device_t *, uint64_t lba, uint32_t count,
		    void *buffer);
	int (*write)(block_device_t *, uint64_t lba, uint32_t count,
		     const void *buffer);
	int (*flush)(block_device_t *);
} block_operations_t;

struct block_device {
	struct device *owner;
	const char *name; /* /dev name, defaults to owner->name. */
	uint64_t sectors;
	uint32_t sector_size;
	const block_operations_t *operations;
	void *private_data;
	block_device_t *parent; /* NULL for a whole disk. */
	uint64_t start_lba;	/* Partition offset within parent. */

	/* Owned by the block layer. Zero before registration. */
	device_id_t device_id;
	struct list_head node;	      /* Interface registration order. */
	struct list_head region_node; /* Same major number. */
	uint32_t ref_count; /* Open handles and other long-lived users. */
	int partitions_scanned;
};

/* Keep the interface, name and operations valid until detached. */
void blk_init(void);
int blk_is_initialized(void);
/* Attach to an active owner; partition I/O is relative to parent. */
int blk_register(block_device_t *device);
/* Publish a new block-class owner and its first interface. Register the
 * disk driver first. Partitions inherit it from their parent disk. */
int blk_publish(block_device_t *device);
/* Detach an idle interface only. Its owner remains in the device model. */
int blk_unregister(block_device_t *device);

/* Initialize this namespace after the heap and before reserving numbers. */
int blk_registry_init(void);

/* Required before the first interface. Major 0 requests a free
 * major. The result is the first ID in the range, or DEVICE_ID_INVALID.
 * A reservation stays in effect until released with no attached interfaces. */
device_id_t blk_device_region_reserve(const struct device_driver *driver,
				      uint32_t major, uint32_t first_minor,
				      uint32_t count);
int blk_device_region_release(const struct device_driver *driver);

/* Lookups and enumeration return borrowed pointers. */
block_device_t *blk_device_find(const char *name);
block_device_t *blk_device_lookup(device_id_t id);

/* Enumeration indices follow registration order and are not IDs. */
block_device_t *blk_device_get(uint32_t index);
uint32_t blk_device_count(void);

/* A successful get_ref prevents detachment until the matching put_ref. */
int blk_device_get_ref(block_device_t *device);
void blk_device_put_ref(block_device_t *device);

/* Serialized sector I/O. LBA is relative to the selected disk or partition.
 * Count is a nonzero number of BLK_SECTOR_SIZE sectors. Return 0 on success
 * or a negative error. A failed request may have transferred some sectors.
 * Successful writes enter the cache and may still need writeback. */
int blk_read_device(block_device_t *device, uint64_t lba, void *buffer,
		    uint32_t count);
int blk_write_device(block_device_t *device, uint64_t lba, const void *buffer,
		     uint32_t count);
int blk_sync_device(block_device_t *device);

/* ID-based callers use the same I/O path after lookup. */
int blk_read_id(device_id_t id, uint64_t lba, void *buffer, uint32_t count);
int blk_write_id(device_id_t id, uint64_t lba, const void *buffer,
		 uint32_t count);
int blk_sync_id(device_id_t id);

/* Per-device sync covers the entire backing disk. Global sync writes all
 * dirty sectors and invokes each whole disk's optional flush callback. */
int blk_sync(void);

/* Cache management. Clear fails if a node is pinned or writeback fails. */
int blk_cache_clear(void);
void blk_get_cache_stats(uint32_t *hits, uint32_t *misses);
void blk_get_cache_stats_detailed(uint32_t *hits, uint32_t *misses,
				  uint32_t *evictions, uint32_t *used_entries);
uint32_t blk_get_cache_hit_rate(void);

/* Compatibility API for the first block device. New callers should select
 * a device explicitly and use the 64-bit LBA interfaces above. */
#define blk_SECTOR_SIZE BLK_SECTOR_SIZE
#define blk_MODE_AHCI 2

typedef struct {
	uint8_t present;
	uint32_t sectors; /* Saturates at UINT32_MAX. */
} blk_info_t;

int blk_read(uint32_t lba, uint8_t *buffer, uint32_t count);
int blk_write(uint32_t lba, const uint8_t *buffer, uint32_t count);
int blk_zero_sectors(uint32_t lba, uint32_t count);
blk_info_t *blk_get_info(void);
int blk_is_ready(void);
uint8_t blk_get_mode(void);
const char *blk_get_mode_name(void);

/* Read-only borrowed sector. Pair each successful get with one put. */
typedef struct blk_cache_node {
	block_device_t *device;
	uint64_t lba;
	uint8_t *data;
	uint16_t valid;
	uint16_t dirty;
	uint32_t ref_count;
	uint32_t access_time;
	struct blk_cache_node *lru_prev;
	struct blk_cache_node *lru_next;
	struct blk_cache_node *hash_next;
} blk_cache_node_t;

blk_cache_node_t *blk_cache_get(uint32_t lba);
void blk_cache_put(blk_cache_node_t *node);

#ifdef __cplusplus
}
#endif

#endif

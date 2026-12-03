#ifndef XUHE_PAGE_REFCOUNT_H
#define XUHE_PAGE_REFCOUNT_H

#include <stdint.h>

/* Legacy names backed by physical page descriptors, without heap allocation.
 * del_count() releases the page when its last reference is dropped.
 */

void insert_count_node(uint32_t addr);
uint8_t add_count(uint32_t addr);
uint8_t del_count(uint32_t addr);
uint32_t get_count(uint32_t addr);

#endif

#ifndef XUHE_HIGHMEM_H
#define XUHE_HIGHMEM_H

#include <stdint.h>

int highmem_init(void);
/* Physical page bases only. High mappings keep IRQs disabled until unmap.
 * UP, non-sleeping, at most 16 nested high mappings, unmap in reverse order.
 * Not NMI-safe. Not Linux kmap_local_page(): never schedule while mapped.
 */
void *kmap_page(uint32_t physical);
int kunmap_page(void *address);

#endif

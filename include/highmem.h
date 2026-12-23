#ifndef XUHE_HIGHMEM_H
#define XUHE_HIGHMEM_H

#include <stdint.h>

/* Allocate all PKMAP tables from buddy low memory before tasks copy PDEs.
 * Tables are shared and retained for kernel lifetime. Failure rolls back all
 * newly allocated tables without publishing PDEs; initialization may retry. */
int highmem_init(void);
/* True once all PKMAP page tables and slots are usable. */
int highmem_is_ready(void);

/* Physical page bases only. Low pages use the existing direct map. High pages
 * get a globally shared, reference-counted mapping and one physical-page pin
 * per occupied slot. Each successful map requires one matching unmap.
 * Mappings survive scheduling and may be released in any order. Interrupt
 * state is restored before return; data access needs caller synchronization.
 * Nonblocking: invalid pages, pin/refcount failure or slot exhaustion return
 * NULL. No implicit reclaim or waiting. UP only; not NMI/SMP safe.
 */
void *kmap_page(uint32_t physical);
/* Pass the exact returned page base. Pointer invalid after final unmap. Low
 * direct mappings need no slot cleanup; page ownership remains with caller.
 */
int kunmap_page(void *address);

#endif

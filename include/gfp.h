#ifndef XUHE_GFP_H
#define XUHE_GFP_H

#include <stdint.h>

typedef uint32_t gfp_t;

/* Xuhe Kernel placement flags only: no sleeping, reclaim or migration semantics. */
#define __GFP_HIGHMEM (1U << 0)
#define __GFP_ZERO (1U << 1)
#define __GFP_NOFALLBACK (1U << 2)
#define __GFP_USER (1U << 3)
#define GFP_KERNEL 0U
#define GFP_USER __GFP_USER
#define GFP_HIGHUSER (__GFP_USER | __GFP_HIGHMEM)
#define GFP_HIGHMEM_ONLY (__GFP_HIGHMEM | __GFP_NOFALLBACK)
#define GFP_SUPPORTED_MASK                                                     \
	(__GFP_HIGHMEM | __GFP_ZERO | __GFP_NOFALLBACK | __GFP_USER)

#endif

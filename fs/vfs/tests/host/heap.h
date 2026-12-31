#ifndef XUHE_HOST_HEAP_H
#define XUHE_HOST_HEAP_H

/* Keep host pointers at their native width when exercising RAMFS. */
#include <stdlib.h>

#define kmalloc(size) malloc(size)
#define kzalloc(size) calloc(1, (size))
#define kfree(ptr) free(ptr)

#endif

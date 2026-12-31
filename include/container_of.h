#ifndef XUHE_CONTAINER_OF_H
#define XUHE_CONTAINER_OF_H

/* ptr must point to the named member of an actual object of type. */
#define container_of(ptr, type, member)                                        \
	((type *)((char *)(ptr) - __builtin_offsetof(type, member)))

#endif

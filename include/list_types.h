#ifndef XUHE_LIST_TYPES_H
#define XUHE_LIST_TYPES_H

typedef struct list_head {
	struct list_head *next, *prev;
} list_node_t;

#endif

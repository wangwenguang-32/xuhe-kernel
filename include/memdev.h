#ifndef XUHE_MEMDEV_H
#define XUHE_MEMDEV_H

int memdev_register_driver(void);
/* Publish null, zero and full after memdev_register_driver() succeeds. */
int memdev_register(void);

#endif

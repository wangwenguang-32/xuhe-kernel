#ifndef XUHE_SECTIONS_H
#define XUHE_SECTIONS_H

#define BOOT_DATA __attribute__((section(".boot.data")))

#define DATA __attribute__((section(".data")))
#define DATA_MEM_PAGE __attribute__((section(".data.mem_page")))

#endif
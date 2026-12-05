#ifndef XUHE_BOOT_INFO_H
#define XUHE_BOOT_INFO_H
#include <stdint.h>

#define BOOT_COMMAND_LINE_MAX 1024U

/* 1: found; 0: absent; -1: invalid, duplicate or insufficient output space. */
int boot_get_option(const char *name, char *value, uint32_t capacity);
int multiboot_info_process(unsigned long magic, unsigned long physical);
#endif

#ifndef KERNEL_H
#define KERNEL_H

#include <stdint.h>

extern uint32_t boot_kernel_start;
extern uint32_t boot_kernel_end;
extern uint32_t task0_phys_start;
extern uint32_t task0_phys_end;
extern uint32_t kernel_virt_start;
extern uint32_t kernel_virt_end;

#define PAGE_OFFSET 0xC0000000U

#define sym_val(x) ((uint32_t)&x)

#define pa(x) ((uint32_t)x - PAGE_OFFSET)
#define va(x) ((page_table_t *)((uint32_t)x + PAGE_OFFSET))

#define KERNEL_VIRT_BASE 0xC0000000UL

#define DIRECT_MAP_SIZE (896UL * 1024 * 1024) /* 896 MiB direct mapping */
#define VMALLOC_SIZE (64UL * 1024 * 1024)     /* 64 MiB vmalloc */
#define IOREMAP_SIZE (16UL * 1024 * 1024)     /* 16 MiB ioremap/MMIO */
#define PKMAP_SIZE (48UL * 1024 * 1024)       /* Persistent highmem mappings */

/*direct mapping area */
#define DIRECT_MAP_START KERNEL_VIRT_BASE
#define DIRECT_MAP_END (DIRECT_MAP_START + DIRECT_MAP_SIZE - 1)

/*vmalloc区 */
#define VMALLOC_START (DIRECT_MAP_END + 1)
#define VMALLOC_END (VMALLOC_START + VMALLOC_SIZE - 1)

/*ioremap / MMIO区 */
#define IOREMAP_START (VMALLOC_END + 1)
#define IOREMAP_END (IOREMAP_START + IOREMAP_SIZE - 1)

/* Persistent mapping area. */
#define PKMAP_START (IOREMAP_END + 1)
#define PKMAP_END (PKMAP_START + PKMAP_SIZE - 1)

/* Fit the complete layout into the upper 1 GiB of the 32-bit address space. */
#if (DIRECT_MAP_SIZE + VMALLOC_SIZE + IOREMAP_SIZE + PKMAP_SIZE) != 0x40000000UL
#error "Invalid kernel virtual address layout"
#endif

#if (PKMAP_START & 0x3fffffUL) || (PKMAP_SIZE & 0x3fffffUL)
#error "PKMAP must cover complete page tables"
#endif

#define KERNEL_VIRT_END 0xFFFFFFFFUL

#endif

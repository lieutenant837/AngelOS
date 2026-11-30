
#ifndef HALOROOT_GDT_H
#define HALOROOT_GDT_H

#include <stdint.h>

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_USER_DATA   0x1B
#define GDT_USER_CODE   0x23
#define GDT_TSS         0x28

int gdt_init(void);

int gdt_set_kernel_stack(uint64_t stack_address);

uint64_t gdt_get_kernel_stack(void);

uint64_t gdt_get_double_fault_stack(void);

#endif

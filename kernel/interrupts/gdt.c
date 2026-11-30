
#include <stdint.h>
#include <stddef.h>

#include "gdt.h"

#define GDT_ENTRY_COUNT 7
#define GDT_KERNEL_STACK_SIZE 16384
#define GDT_DOUBLE_FAULT_STACK_SIZE 16384

struct tss64 {
    uint32_t reserved0;

    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;

    uint64_t reserved1;

    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;

    uint64_t reserved2;

    uint16_t reserved3;
    uint16_t iomap_base;
} __attribute__((packed));

struct gdt_pointer {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static uint64_t gdt[GDT_ENTRY_COUNT]
    __attribute__((aligned(16)));

static struct tss64 tss
    __attribute__((aligned(16)));

static uint8_t kernel_stack[GDT_KERNEL_STACK_SIZE]
    __attribute__((aligned(16)));

static uint8_t double_fault_stack[GDT_DOUBLE_FAULT_STACK_SIZE]
    __attribute__((aligned(16)));

static int gdt_initialized = 0;

extern void gdt_load(const struct gdt_pointer *pointer);

static void gdt_set_tss_descriptor(
    uint64_t base,
    uint32_t limit
)
{
    uint64_t low = 0;

    low |= (uint64_t)(limit & 0xFFFF);
    low |= (base & 0xFFFFFF) << 16;
    low |= 0x89ULL << 40;
    low |= ((uint64_t)(limit >> 16) & 0xF) << 48;
    low |= ((base >> 24) & 0xFF) << 56;

    gdt[5] = low;
    gdt[6] = base >> 32;
}

int gdt_init(void)
{
    if (gdt_initialized)
        return 1;

    for (uint32_t i = 0; i < GDT_ENTRY_COUNT; i++)
        gdt[i] = 0;

    /*
     * Kernel code:
     * 64-bit executable, ring 0.
     */
    gdt[1] = 0x00AF9A000000FFFFULL;

    /*
     * Kernel data:
     * Ring 0, writable.
     */
    gdt[2] = 0x00CF92000000FFFFULL;

    /*
     * User data:
     * Ring 3, writable.
     */
    gdt[3] = 0x00CFF2000000FFFFULL;

    /*
     * User code:
     * 64-bit executable, ring 3.
     */
    gdt[4] = 0x00AFFA000000FFFFULL;

    /*
     * Initialize the 64-bit TSS.
     */
    for (uint32_t i = 0; i < sizeof(tss); i++)
        ((uint8_t *)&tss)[i] = 0;

    uint64_t stack_top =
        (uint64_t)(uintptr_t)&kernel_stack[GDT_KERNEL_STACK_SIZE];

    uint64_t double_fault_stack_top =
        (uint64_t)(uintptr_t)
        &double_fault_stack[GDT_DOUBLE_FAULT_STACK_SIZE];

    tss.rsp0 = stack_top;

    /*
     * Dedicated double-fault stack.
     * IDT IST index 1 selects this stack.
     */
    tss.ist1 = double_fault_stack_top;

    /*
     * Disable the TSS I/O permission bitmap.
     */
    tss.iomap_base = sizeof(tss);

    gdt_set_tss_descriptor(
        (uint64_t)(uintptr_t)&tss,
        sizeof(tss) - 1
    );

    struct gdt_pointer pointer;

    pointer.limit = sizeof(gdt) - 1;
    pointer.base = (uint64_t)(uintptr_t)&gdt;

    /*
     * Load the GDT, reload segment registers,
     * and activate the TSS.
     */
    gdt_load(&pointer);

    gdt_initialized = 1;

    return 1;
}

int gdt_set_kernel_stack(uint64_t stack_address)
{
    if (!gdt_initialized || stack_address == 0)
        return 0;

    if ((stack_address & 0xF) != 0)
        return 0;

    tss.rsp0 = stack_address;

    return 1;
}

uint64_t gdt_get_kernel_stack(void)
{
    return tss.rsp0;
}

/*
 * Return the dedicated double-fault IST stack.
 */
uint64_t gdt_get_double_fault_stack(void)
{
    return tss.ist1;
}

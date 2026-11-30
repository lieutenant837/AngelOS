
#ifndef HALOROOT_PROCESS_H
#define HALOROOT_PROCESS_H

#include <stdint.h>

#include "../memory/vmm.h"

#define PROCESS_MAX_PROCESSES 64
#define PROCESS_NAME_MAX 32
#define PROCESS_KERNEL_STACK_SIZE 4096ULL

typedef enum {
    PROCESS_STATE_UNUSED = 0,
    PROCESS_STATE_CREATED,
    PROCESS_STATE_READY,
    PROCESS_STATE_RUNNING,
    PROCESS_STATE_BLOCKED,
    PROCESS_STATE_TERMINATED
} process_state_t;

typedef struct process {
    uint64_t pid;

    char name[PROCESS_NAME_MAX];

    process_state_t state;

    struct vmm_address_space address_space;

    uint64_t kernel_stack_physical;
    uintptr_t kernel_stack_base;
    uintptr_t kernel_stack_top;

    uint64_t entry_point;
    uint8_t priority;

    /* Scheduler context */
    uint64_t saved_stack_pointer;
    uint64_t time_slice;
    uint8_t context_initialized;

    uint8_t allocated;
} process_t;

int process_manager_init(void);

int process_create_kernel(
    const char *name,
    void (*entry)(void),
    uint8_t priority,
    uint64_t *pid_out
);

int process_destroy(uint64_t pid);

process_t *process_get(uint64_t pid);
process_t *process_get_next_ready(void);
process_t *process_get_next_ready_after(uint64_t pid);

uint64_t process_get_count(void);
uint64_t process_get_ready_count(void);

int process_test(void);

#endif

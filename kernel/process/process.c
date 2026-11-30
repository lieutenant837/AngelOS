#include "process.h"

#include "../memory/pmm.h"
#include "../memory/vmm.h"
#include "../interrupts/interrupts.h"

#define PROCESS_INVALID_SLOT 0xFFFFFFFFU

static process_t process_table[PROCESS_MAX_PROCESSES];

static uint32_t ready_queue[PROCESS_MAX_PROCESSES];
static uint32_t ready_count = 0;

static uint64_t process_count = 0;
static uint64_t next_pid = 1;

static int manager_initialized = 0;

extern void scheduler_process_return_trampoline(void);

static void clear_bytes(void *destination, uint64_t size)
{
    uint8_t *bytes = (uint8_t *)destination;

    for (uint64_t i = 0; i < size; i++) {
        bytes[i] = 0;
    }
}

static void copy_name(char *destination, const char *source)
{
    uint64_t i = 0;

    if (source == 0) {
        source = "unnamed";
    }

    while (i < PROCESS_NAME_MAX - 1 &&
           source[i] != '\0') {
        destination[i] = source[i];
        i++;
    }

    destination[i] = '\0';
}

static int find_free_slot(void)
{
    for (uint32_t i = 0; i < PROCESS_MAX_PROCESSES; i++) {
        if (!process_table[i].allocated) {
            return (int)i;
        }
    }

    return -1;
}

static int find_process_slot(uint64_t pid)
{
    if (pid == 0) {
        return -1;
    }

    for (uint32_t i = 0; i < PROCESS_MAX_PROCESSES; i++) {
        if (process_table[i].allocated &&
            process_table[i].pid == pid) {
            return (int)i;
        }
    }

    return -1;
}

static int ready_queue_push(uint32_t slot)
{
    if (ready_count >= PROCESS_MAX_PROCESSES) {
        return 0;
    }

    if (slot >= PROCESS_MAX_PROCESSES) {
        return 0;
    }

    for (uint32_t i = 0; i < ready_count; i++) {
        if (ready_queue[i] == slot) {
            return 0;
        }
    }

    ready_queue[ready_count++] = slot;

    return 1;
}

static void ready_queue_remove(uint32_t slot)
{
    for (uint32_t i = 0; i < ready_count; i++) {
        if (ready_queue[i] != slot) {
            continue;
        }

        for (uint32_t j = i; j + 1 < ready_count; j++) {
            ready_queue[j] = ready_queue[j + 1];
        }

        ready_count--;

        ready_queue[ready_count] = 0;

        return;
    }
}

int process_manager_init(void)
{
    if (manager_initialized) {
        return 1;
    }

    clear_bytes(
        process_table,
        sizeof(process_table)
    );

    clear_bytes(
        ready_queue,
        sizeof(ready_queue)
    );

    process_count = 0;
    ready_count = 0;
    next_pid = 1;

    manager_initialized = 1;

    return 1;
}

int process_create_kernel(
    const char *name,
    void (*entry)(void),
    uint8_t priority,
    uint64_t *pid_out
)
{
    if (!manager_initialized) {
        return 0;
    }

    if (entry == 0) {
        return 0;
    }

    if (process_count >= PROCESS_MAX_PROCESSES) {
        return 0;
    }

    int slot = find_free_slot();

    if (slot < 0) {
        return 0;
    }

    process_t *process = &process_table[slot];

    clear_bytes(process, sizeof(process_t));

    /*
     * Create the process's private address space.
     * Its kernel-half mappings remain shared.
     */

    if (!vmm_address_space_create(&process->address_space)) {
        clear_bytes(process, sizeof(process_t));
        return 0;
    }

    /*
     * Allocate one dedicated physical page for the
     * initial kernel stack.
     */

    uint64_t stack_physical =
        pmm_alloc_page_owned(PMM_PAGE_OWNER_KERNEL);

    if (stack_physical == 0) {
        vmm_address_space_destroy(&process->address_space);
        clear_bytes(process, sizeof(process_t));
        return 0;
    }

    uintptr_t stack_virtual =
        vmm_phys_to_virt(stack_physical);

    if (stack_virtual == 0) {
        pmm_free_page_owned(
            stack_physical,
            PMM_PAGE_OWNER_KERNEL
        );

        vmm_address_space_destroy(&process->address_space);
        clear_bytes(process, sizeof(process_t));
        return 0;
    }

    /*
     * Clear the stack before assigning it to the process.
     */

    clear_bytes(
        (void *)stack_virtual,
        PROCESS_KERNEL_STACK_SIZE
    );

    uint64_t pid = next_pid++;

    if (pid == 0) {
        pid = next_pid++;
    }

    process->pid = pid;

    copy_name(process->name, name);

    process->state = PROCESS_STATE_READY;

    process->kernel_stack_physical = stack_physical;
    process->kernel_stack_base = stack_virtual;

    process->kernel_stack_top =
        (stack_virtual + PROCESS_KERNEL_STACK_SIZE) & ~0xFULL;
    /*
     * Construct the initial interrupt frame.
     * The ISR will restore this frame and enter the task.
     */

    uintptr_t initial_stack =
        process->kernel_stack_top - sizeof(uint64_t);

    *(uint64_t *)initial_stack =
        (uint64_t)(uintptr_t)scheduler_process_return_trampoline;

    struct interrupt_frame *initial_frame =
        (struct interrupt_frame *)(
            initial_stack - sizeof(struct interrupt_frame)
        );

    clear_bytes(initial_frame, sizeof(struct interrupt_frame));

    initial_frame->rip =
        (uint64_t)(uintptr_t)entry;

    initial_frame->cs = 0x08;
    initial_frame->rflags = 0x202;

    process->saved_stack_pointer =
        (uint64_t)(uintptr_t)initial_frame;

    process->time_slice = 0;
    process->context_initialized = 1;

    process->entry_point = (uint64_t)(uintptr_t)entry;
    process->priority = priority;

    process->allocated = 1;

    if (!ready_queue_push((uint32_t)slot)) {
        process->allocated = 0;

        vmm_address_space_destroy(&process->address_space);

        pmm_free_page_owned(
            stack_physical,
            PMM_PAGE_OWNER_KERNEL
        );

        clear_bytes(process, sizeof(process_t));

        return 0;
    }

    process_count++;

    if (pid_out != 0) {
        *pid_out = pid;
    }

    return 1;
}

int process_destroy(uint64_t pid)
{
    if (!manager_initialized) {
        return 0;
    }

    int slot = find_process_slot(pid);

    if (slot < 0) {
        return 0;
    }

    process_t *process = &process_table[slot];

    /*
     * A running process cannot be destroyed by this
     * initial process manager.
     */

    if (process->state == PROCESS_STATE_RUNNING) {
        return 0;
    }

    /*
     * Destroy the private address space first.
     * If that fails, preserve the process and its stack.
     */

    if (!pmm_is_page_owned_by(
        process->kernel_stack_physical,
        PMM_PAGE_OWNER_KERNEL)) {
    return 0;
}

    if (!vmm_address_space_destroy(&process->address_space)) {
        return 0;
    }

    /*
     * The address space is now destroyed.
     * Release the dedicated kernel stack page.
     */

    if (!pmm_free_page_owned(
            process->kernel_stack_physical,
            PMM_PAGE_OWNER_KERNEL)) {
        return 0;
    }

    ready_queue_remove((uint32_t)slot);

    clear_bytes(process, sizeof(process_t));

    if (process_count > 0) {
        process_count--;
    }

    return 1;
}

process_t *process_get(uint64_t pid)
{
    if (!manager_initialized) {
        return 0;
    }

    int slot = find_process_slot(pid);

    if (slot < 0) {
        return 0;
    }

    return &process_table[slot];
}

process_t *process_get_next_ready(void)
{
    if (!manager_initialized || ready_count == 0) {
        return 0;
    }

    for (uint32_t i = 0; i < ready_count; i++) {
        uint32_t slot = ready_queue[i];

        if (slot >= PROCESS_MAX_PROCESSES) {
            continue;
        }

        process_t *process = &process_table[slot];

        if (process->allocated &&
            process->state == PROCESS_STATE_READY) {
            return process;
        }
    }

    return 0;
}

process_t *process_get_next_ready_after(uint64_t pid)
{
    if (!manager_initialized || ready_count == 0) {
        return 0;
    }

    int current_slot = find_process_slot(pid);

    if (current_slot < 0) {
        return process_get_next_ready();
    }

    int current_position = -1;

    for (uint32_t i = 0; i < ready_count; i++) {
        if (ready_queue[i] == (uint32_t)current_slot) {
            current_position = (int)i;
            break;
        }
    }

    if (current_position < 0) {
        return process_get_next_ready();
    }

    /*
     * Circular round-robin search.
     * The current process may be selected again if
     * it is the only READY process.
     */

    for (uint32_t step = 1; step <= ready_count; step++) {
        uint32_t position =
            ((uint32_t)current_position + step) % ready_count;

        uint32_t slot = ready_queue[position];

        if (slot >= PROCESS_MAX_PROCESSES) {
            continue;
        }

        process_t *process = &process_table[slot];

        if (process->allocated &&
            process->state == PROCESS_STATE_READY &&
            process->context_initialized &&
            process->saved_stack_pointer != 0) {
            return process;
        }
    }

    return 0;
}

uint64_t process_get_count(void)
{
    return process_count;
}

uint64_t process_get_ready_count(void)
{
    uint64_t count = 0;

    for (uint32_t i = 0; i < PROCESS_MAX_PROCESSES; i++) {
        if (process_table[i].allocated &&
            process_table[i].state == PROCESS_STATE_READY) {
            count++;
        }
    }

    return count;
}

/*
 * Test entry points are stored, but never executed.
 */

static void process_test_entry_one(void)
{
}

static void process_test_entry_two(void)
{
}

int process_test(void)
{
    if (!manager_initialized) {
        return 1;
    }

    if (process_count != 0 || ready_count != 0) {
        return 2;
    }

    uint64_t first_pid = 0;
    uint64_t second_pid = 0;

    if (!process_create_kernel(
            "process-test-one",
            process_test_entry_one,
            1,
            &first_pid)) {
        return 3;
    }

    if (!process_create_kernel(
            "process-test-two",
            process_test_entry_two,
            1,
            &second_pid)) {

        process_destroy(first_pid);

        return 4;
    }

    process_t *first = process_get(first_pid);
    process_t *second = process_get(second_pid);

    if (first == 0 || second == 0) {
        process_destroy(second_pid);
        process_destroy(first_pid);
        return 5;
    }

    if (first_pid == second_pid) {
        process_destroy(second_pid);
        process_destroy(first_pid);
        return 6;
    }

    if (first->address_space.pml4_physical ==
        second->address_space.pml4_physical) {
        process_destroy(second_pid);
        process_destroy(first_pid);
        return 7;
    }

    if (first->kernel_stack_physical ==
        second->kernel_stack_physical) {
        process_destroy(second_pid);
        process_destroy(first_pid);
        return 8;
    }

    if (first->kernel_stack_top <=
        first->kernel_stack_base) {
        process_destroy(second_pid);
        process_destroy(first_pid);
        return 9;
    }

    if (second->kernel_stack_top <=
        second->kernel_stack_base) {
        process_destroy(second_pid);
        process_destroy(first_pid);
        return 10;
    }

    if (first->state != PROCESS_STATE_READY ||
        second->state != PROCESS_STATE_READY) {
        process_destroy(second_pid);
        process_destroy(first_pid);
        return 11;
    }

    if (process_get_count() != 2 ||
        process_get_ready_count() != 2) {
        process_destroy(second_pid);
        process_destroy(first_pid);
        return 12;
    }

    if (process_get_next_ready() == 0) {
        process_destroy(second_pid);
        process_destroy(first_pid);
        return 13;
    }

    if (!pmm_is_page_owned_by(
            first->kernel_stack_physical,
            PMM_PAGE_OWNER_KERNEL)) {
        process_destroy(second_pid);
        process_destroy(first_pid);
        return 14;
    }

    if (!pmm_is_page_owned_by(
            second->kernel_stack_physical,
            PMM_PAGE_OWNER_KERNEL)) {
        process_destroy(second_pid);
        process_destroy(first_pid);
        return 15;
    }

    if (!process_destroy(second_pid)) {
        return 16;
    }

    if (!process_destroy(first_pid)) {
        return 17;
    }

    if (process_get_count() != 0 ||
        process_get_ready_count() != 0) {
        return 18;
    }

    return 0;
}

#include "scheduler.h"

#include "../memory/vmm.h"

extern void serial_write(const char *text);

static process_t *current_process = 0;

static struct interrupt_frame *bootstrap_frame = 0;

static uint64_t last_scheduled_pid = 0;
static volatile uint64_t switch_count = 0;

static volatile uint64_t test_counter_a = 0;
static volatile uint64_t test_counter_b = 0;

static int scheduler_initialized = 0;

/* ------------------------------------------ */
/* Test tasks                                 */
/* ------------------------------------------ */

static void scheduler_test_print(const char *message)
{
    /*
     * Prevent timer preemption while writing a test
     * message to the shared console.
     */

    __asm__ volatile ("cli" ::: "memory");

    serial_write(message);

    __asm__ volatile ("sti" ::: "memory");
}

static void scheduler_test_task_a(void)
{
    scheduler_test_print(
        "[SCHED] Kernel task A started.\n"
    );

    for (;;) {
        test_counter_a++;
    }
}

static void scheduler_test_task_b(void)
{
    scheduler_test_print(
        "[SCHED] Kernel task B started.\n"
    );

    for (;;) {
        test_counter_b++;
    }
}

/* ------------------------------------------ */
/* Initialization                             */
/* ------------------------------------------ */

int scheduler_init(void)
{
    if (scheduler_initialized) {
        return 1;
    }

    current_process = 0;
    bootstrap_frame = 0;

    last_scheduled_pid = 0;
    switch_count = 0;

    test_counter_a = 0;
    test_counter_b = 0;

    scheduler_initialized = 1;

    return 1;
}

/* ------------------------------------------ */
/* Timer scheduling                           */
/* ------------------------------------------ */

struct interrupt_frame *scheduler_on_timer(
    struct interrupt_frame *frame
)
{
    if (!scheduler_initialized || frame == 0) {
        return frame;
    }

    /*
     * Bootstrap context:
     *
     * Save the interrupted shell/kernel context.
     * Select the next READY process.
     */

    if (current_process == 0) {
        bootstrap_frame = frame;

        process_t *next;

        if (last_scheduled_pid == 0) {
            next = process_get_next_ready();
        } else {
            next = process_get_next_ready_after(
                last_scheduled_pid
            );
        }

        if (next == 0) {
            return frame;
        }

        if (!next->context_initialized ||
            next->saved_stack_pointer == 0) {
            return frame;
        }

        if (!vmm_switch_address_space(
                &next->address_space)) {
            return frame;
        }

        next->state = PROCESS_STATE_RUNNING;

        current_process = next;

        next->time_slice++;

        switch_count++;

        return (struct interrupt_frame *)
            (uintptr_t)next->saved_stack_pointer;
    }

    /*
     * A kernel process was interrupted.
     * Save its interrupt frame.
     */

    process_t *previous = current_process;

    previous->saved_stack_pointer =
        (uint64_t)(uintptr_t)frame;

    last_scheduled_pid = previous->pid;

    /*
     * Return normally running processes to READY.
     * Terminated processes remain TERMINATED.
     */

    if (previous->state == PROCESS_STATE_RUNNING) {
        previous->state = PROCESS_STATE_READY;
    }

    current_process = 0;

    /*
     * Return to the suspended shell/bootstrap context.
     */

    if (bootstrap_frame != 0) {
        if (!vmm_switch_to_kernel_address_space()) {
            current_process = previous;

            if (previous->state == PROCESS_STATE_READY) {
                previous->state = PROCESS_STATE_RUNNING;
            }

            return frame;
        }

        switch_count++;

        return bootstrap_frame;
    }

    /*
     * Defensive fallback: retain the current context
     * if no bootstrap frame has been saved.
     */

    current_process = previous;

    return frame;
}

/* ------------------------------------------ */
/* Process return                             */
/* ------------------------------------------ */

void scheduler_process_exit(void)
{
    if (current_process == 0) {
        return;
    }

    current_process->state = PROCESS_STATE_TERMINATED;
}

/* ------------------------------------------ */
/* Test initialization                        */
/* ------------------------------------------ */

int scheduler_test_start(void)
{
    if (!scheduler_initialized) {
        return 0;
    }

    uint64_t first_pid = 0;
    uint64_t second_pid = 0;

    if (!process_create_kernel(
            "scheduler-test-a",
            scheduler_test_task_a,
            1,
            &first_pid)) {
        return 0;
    }

    if (!process_create_kernel(
            "scheduler-test-b",
            scheduler_test_task_b,
            1,
            &second_pid)) {

        process_destroy(first_pid);

        return 0;
    }

    return 1;
}

/* ------------------------------------------ */
/* Scheduler information                      */
/* ------------------------------------------ */

process_t *scheduler_get_current(void)
{
    return current_process;
}

uint64_t scheduler_get_switch_count(void)
{
    return switch_count;
}

uint64_t scheduler_get_test_counter_a(void)
{
    return test_counter_a;
}

uint64_t scheduler_get_test_counter_b(void)
{
    return test_counter_b;
}

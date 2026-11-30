
#ifndef HALOROOT_SCHEDULER_H
#define HALOROOT_SCHEDULER_H

#include <stdint.h>

#include "process.h"
#include "../interrupts/interrupts.h"

int scheduler_init(void);

struct interrupt_frame *scheduler_on_timer(
    struct interrupt_frame *frame
);

int scheduler_test_start(void);

process_t *scheduler_get_current(void);

uint64_t scheduler_get_switch_count(void);

uint64_t scheduler_get_test_counter_a(void);

uint64_t scheduler_get_test_counter_b(void);

void scheduler_process_exit(void);

#endif

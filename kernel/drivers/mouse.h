#ifndef HALOROOT_MOUSE_H
#define HALOROOT_MOUSE_H

#include <stdint.h>

#define MOUSE_BUTTON_LEFT   0x01
#define MOUSE_BUTTON_RIGHT  0x02
#define MOUSE_BUTTON_MIDDLE 0x04

typedef struct {
    int32_t x;
    int32_t y;
    uint8_t buttons;
} mouse_state_t;

int mouse_init(void);
void mouse_set_bounds(uint32_t width, uint32_t height);
void mouse_get_state(mouse_state_t *state);
int mouse_is_initialized(void);

/* Positive values mean scroll up. */
int mouse_get_wheel_delta(void);

#endif
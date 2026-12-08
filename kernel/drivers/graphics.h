#ifndef HALOROOT_GRAPHICS_H
#define HALOROOT_GRAPHICS_H

#include <stdint.h>

#define LIMINE_FRAMEBUFFER_RGB 1

struct limine_framebuffer {
    void *address;
    uint64_t width;
    uint64_t height;
    uint64_t pitch;
    uint16_t bpp;
    uint8_t memory_model;
    uint8_t red_mask_size;
    uint8_t red_mask_shift;
    uint8_t green_mask_size;
    uint8_t green_mask_shift;
    uint8_t blue_mask_size;
    uint8_t blue_mask_shift;
    uint8_t unused[7];
    uint64_t edid_size;
    void *edid;
    uint64_t mode_count;
    void **modes;
};

struct limine_framebuffer_response {
    uint64_t revision;
    uint64_t framebuffer_count;
    struct limine_framebuffer **framebuffers;
};

struct limine_framebuffer_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_framebuffer_response *response;
};

int graphics_init(const struct limine_framebuffer_response *response);
int graphics_is_initialized(void);

uint64_t graphics_width(void);
uint64_t graphics_height(void);

void graphics_clear(uint32_t rgb);
void graphics_put_pixel(uint64_t x, uint64_t y, uint32_t rgb);

void graphics_fill_rect(
    uint64_t x,
    uint64_t y,
    uint64_t width,
    uint64_t height,
    uint32_t rgb
);

void graphics_draw_text(
    uint64_t x,
    uint64_t y,
    const char *text,
    uint32_t foreground,
    uint32_t background
);

void graphics_console_init(void);
void graphics_console_putchar(char c);
void graphics_console_write(const char *text);
void graphics_console_scroll(int lines);
void graphics_console_update_cursor(uint64_t ticks);
void graphics_console_mouse_select(int32_t x, int32_t y, int pressed);
uint64_t graphics_console_selection_copy(char *out, uint64_t capacity);
void graphics_console_selection_clear(void);
int graphics_console_selection_active(void);
#endif
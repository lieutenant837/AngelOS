#include <stdint.h>

#include "mouse.h"
#include "../interrupts/interrupts.h"

#define MOUSE_DATA_PORT       0x60
#define MOUSE_STATUS_PORT     0x64
#define MOUSE_COMMAND_PORT    0x64

#define MOUSE_CMD_ENABLE_AUX   0xA8
#define MOUSE_CMD_READ_CONFIG  0x20
#define MOUSE_CMD_WRITE_CONFIG 0x60
#define MOUSE_CMD_WRITE_AUX    0xD4

#define MOUSE_CMD_DEFAULTS     0xF6
#define MOUSE_CMD_ENABLE       0xF4
#define MOUSE_CMD_SAMPLE_RATE  0xF3
#define MOUSE_CMD_GET_ID       0xF2

#define MOUSE_ACK              0xFA
#define MOUSE_RESEND           0xFE

#define MOUSE_STATUS_OUTPUT    0x01
#define MOUSE_STATUS_INPUT     0x02
#define MOUSE_STATUS_AUX       0x20

static volatile int32_t mouse_x;
static volatile int32_t mouse_y;

static volatile uint32_t mouse_width = 1;
static volatile uint32_t mouse_height = 1;

static volatile uint8_t mouse_buttons;
static volatile int32_t mouse_wheel_delta;

static uint8_t packet[4];
static uint8_t packet_index;
static uint8_t packet_size = 3;

static int initialized;

static inline uint8_t inb(uint16_t port)
{
    uint8_t value;

    __asm__ volatile (
        "inb %1, %0"
        : "=a"(value)
        : "Nd"(port)
    );

    return value;
}

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile (
        "outb %0, %1"
        :
        : "a"(value), "Nd"(port)
    );
}

static int mouse_wait_write(void)
{
    for (uint32_t i = 0; i < 100000; i++) {
        if (!(inb(MOUSE_STATUS_PORT) & MOUSE_STATUS_INPUT))
            return 1;
    }

    return 0;
}

static int mouse_wait_read(uint8_t *value, int auxiliary)
{
    if (!value)
        return 0;

    for (uint32_t i = 0; i < 100000; i++) {
        uint8_t status = inb(MOUSE_STATUS_PORT);

        if (!(status & MOUSE_STATUS_OUTPUT))
            continue;

        if (auxiliary && !(status & MOUSE_STATUS_AUX))
            continue;

        *value = inb(MOUSE_DATA_PORT);
        return 1;
    }

    return 0;
}

static int mouse_controller_command(uint8_t command)
{
    if (!mouse_wait_write())
        return 0;

    outb(MOUSE_COMMAND_PORT, command);

    return 1;
}

static int mouse_write_device(uint8_t value)
{
    if (!mouse_wait_write())
        return 0;

    outb(MOUSE_COMMAND_PORT, MOUSE_CMD_WRITE_AUX);

    if (!mouse_wait_write())
        return 0;

    outb(MOUSE_DATA_PORT, value);

    return 1;
}

static int mouse_send_command(uint8_t command)
{
    for (uint32_t attempt = 0; attempt < 3; attempt++) {
        if (!mouse_write_device(command))
            return 0;

        uint8_t response;

        if (!mouse_wait_read(&response, 1))
            return 0;

        if (response == MOUSE_ACK)
            return 1;

        if (response != MOUSE_RESEND)
            return 0;
    }

    return 0;
}

static int mouse_set_sample_rate(uint8_t rate)
{
    if (!mouse_send_command(MOUSE_CMD_SAMPLE_RATE))
        return 0;

    return mouse_send_command(rate);
}

static int mouse_detect_wheel(void)
{
    uint8_t device_id = 0;

    if (!mouse_set_sample_rate(200))
        return 0;

    if (!mouse_set_sample_rate(100))
        return 0;

    if (!mouse_set_sample_rate(80))
        return 0;

    if (!mouse_send_command(MOUSE_CMD_GET_ID))
        return 0;

    if (!mouse_wait_read(&device_id, 1))
        return 0;

    if (device_id == 3 || device_id == 4) {
        packet_size = 4;
        return 1;
    }

    packet_size = 3;
    return 0;
}

static void mouse_process_packet(void)
{
    uint8_t flags = packet[0];

    int16_t dx = packet[1];
    int16_t dy = packet[2];

    if (flags & 0x10)
        dx |= (int16_t)0xFF00;

    if (flags & 0x20)
        dy |= (int16_t)0xFF00;

    if (!(flags & 0xC0)) {
        int32_t new_x = mouse_x + dx;
        int32_t new_y = mouse_y - dy;

        if (new_x < 0)
            new_x = 0;

        if (new_y < 0)
            new_y = 0;

        if ((uint32_t)new_x >= mouse_width)
            new_x = (int32_t)mouse_width - 1;

        if ((uint32_t)new_y >= mouse_height)
            new_y = (int32_t)mouse_height - 1;

        mouse_x = new_x;
        mouse_y = new_y;
    }

    mouse_buttons = flags & 0x07;

    if (packet_size == 4) {
        int8_t wheel = packet[3] & 0x0F;

        if (wheel & 0x08)
            wheel |= (int8_t)0xF0;

        /*
         * PS/2 wheel-up is normally negative.
         * Our public API uses positive for scroll up.
         */
        mouse_wheel_delta -= wheel;

        if (mouse_wheel_delta > 120)
            mouse_wheel_delta = 120;

        if (mouse_wheel_delta < -120)
            mouse_wheel_delta = -120;
    }
}

static void mouse_interrupt_handler(
    struct interrupt_frame *frame
)
{
    (void)frame;

    uint8_t value = inb(MOUSE_DATA_PORT);

    if (packet_index == 0) {
        if (!(value & 0x08))
            return;
    }

    packet[packet_index++] = value;

    if (packet_index >= packet_size) {
        packet_index = 0;
        mouse_process_packet();
    }
}

int mouse_init(void)
{
    initialized = 0;
    packet_index = 0;
    packet_size = 3;

    mouse_x = 0;
    mouse_y = 0;
    mouse_buttons = 0;
    mouse_wheel_delta = 0;

    mouse_width = 1;
    mouse_height = 1;

    if (!irq_register_handler(12, mouse_interrupt_handler))
        return 0;

    if (!mouse_controller_command(MOUSE_CMD_ENABLE_AUX))
        return 0;

    if (!mouse_controller_command(MOUSE_CMD_READ_CONFIG))
        return 0;

    uint8_t config;

    if (!mouse_wait_read(&config, 0))
        return 0;

    config |= 0x02;
    config &= (uint8_t)~0x20;

    if (!mouse_controller_command(MOUSE_CMD_WRITE_CONFIG))
        return 0;

    if (!mouse_wait_write())
        return 0;

    outb(MOUSE_DATA_PORT, config);

    if (!mouse_send_command(MOUSE_CMD_DEFAULTS))
        return 0;

    /*
     * Try to activate IntelliMouse wheel mode.
     * A normal three-byte mouse can still work without it.
     */
    mouse_detect_wheel();

    if (!mouse_send_command(MOUSE_CMD_ENABLE))
        return 0;

    initialized = 1;

    return 1;
}

void mouse_set_bounds(uint32_t width, uint32_t height)
{
    if (!width)
        width = 1;

    if (!height)
        height = 1;

    uint64_t flags;

    __asm__ volatile (
        "pushfq\n"
        "popq %0\n"
        "cli"
        : "=r"(flags)
        :
        : "memory"
    );

    mouse_width = width;
    mouse_height = height;

    if (mouse_x >= (int32_t)width)
        mouse_x = (int32_t)width - 1;

    if (mouse_y >= (int32_t)height)
        mouse_y = (int32_t)height - 1;

    if (flags & (1ULL << 9))
        __asm__ volatile ("sti" ::: "memory");
}

void mouse_get_state(mouse_state_t *state)
{
    if (!state)
        return;

    uint64_t flags;

    __asm__ volatile (
        "pushfq\n"
        "popq %0\n"
        "cli"
        : "=r"(flags)
        :
        : "memory"
    );

    state->x = mouse_x;
    state->y = mouse_y;
    state->buttons = mouse_buttons;

    if (flags & (1ULL << 9))
        __asm__ volatile ("sti" ::: "memory");
}

int mouse_get_wheel_delta(void)
{
    uint64_t flags;
    int32_t delta;

    __asm__ volatile (
        "pushfq\n"
        "popq %0\n"
        "cli"
        : "=r"(flags)
        :
        : "memory"
    );

    delta = mouse_wheel_delta;
    mouse_wheel_delta = 0;

    if (flags & (1ULL << 9))
        __asm__ volatile ("sti" ::: "memory");

    return delta;
}

int mouse_is_initialized(void)
{
    return initialized;
}
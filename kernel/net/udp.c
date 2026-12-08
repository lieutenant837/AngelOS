
#include <stdint.h>

#include "udp.h"
#include "ipv4.h"

#define UDP_MAX_PAYLOAD 1472

struct udp_handler_entry {
    uint16_t port;
    udp_receive_handler_t handler;
    uint8_t active;
};

static struct udp_handler_entry udp_handlers[UDP_MAX_HANDLERS];

/* Legacy fallback handler. */
static udp_receive_handler_t udp_default_handler;

static uint32_t udp_tx_count;
static uint32_t udp_rx_count;

static void udp_write16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static uint16_t udp_read16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

static int udp_send_internal(
    uint32_t destination_ip,
    uint32_t source_ip,
    uint16_t source_port,
    uint16_t destination_port,
    const uint8_t *payload,
    uint16_t length,
    int broadcast
)
{
    if (source_port == 0 ||
        destination_port == 0 ||
        length > UDP_MAX_PAYLOAD ||
        (payload == 0 && length != 0)) {
        return 0;
    }

    uint8_t packet[UDP_HEADER_SIZE + UDP_MAX_PAYLOAD];

    udp_write16(packet, source_port);
    udp_write16(packet + 2, destination_port);
    udp_write16(packet + 4, UDP_HEADER_SIZE + length);

    /* Zero UDP checksum is valid for IPv4. */
    packet[6] = 0;
    packet[7] = 0;

    for (uint16_t i = 0; i < length; i++)
        packet[UDP_HEADER_SIZE + i] = payload[i];

    int result;

    if (broadcast) {
        result = ipv4_send_broadcast(
            source_ip,
            IPV4_PROTOCOL_UDP,
            packet,
            UDP_HEADER_SIZE + length
        );
    } else {
        result = ipv4_send(
            destination_ip,
            IPV4_PROTOCOL_UDP,
            packet,
            UDP_HEADER_SIZE + length
        );
    }

    if (result)
        udp_tx_count++;

    return result;
}

void udp_init(void)
{
    udp_default_handler = 0;

    for (uint32_t i = 0; i < UDP_MAX_HANDLERS; i++) {
        udp_handlers[i].port = 0;
        udp_handlers[i].handler = 0;
        udp_handlers[i].active = 0;
    }

    udp_tx_count = 0;
    udp_rx_count = 0;
}

void udp_set_receive_handler(udp_receive_handler_t handler)
{
    udp_default_handler = handler;
}

int udp_register_receive_handler(
    uint16_t destination_port,
    udp_receive_handler_t handler
)
{
    if (destination_port == 0 || handler == 0)
        return 0;

    int free_slot = -1;

    for (uint32_t i = 0; i < UDP_MAX_HANDLERS; i++) {
        if (udp_handlers[i].active &&
            udp_handlers[i].port == destination_port) {

            udp_handlers[i].handler = handler;
            return 1;
        }

        if (!udp_handlers[i].active && free_slot < 0)
            free_slot = (int)i;
    }

    if (free_slot < 0)
        return 0;

    udp_handlers[free_slot].port = destination_port;
    udp_handlers[free_slot].handler = handler;
    udp_handlers[free_slot].active = 1;

    return 1;
}

int udp_unregister_receive_handler(uint16_t destination_port)
{
    if (destination_port == 0)
        return 0;

    for (uint32_t i = 0; i < UDP_MAX_HANDLERS; i++) {
        if (udp_handlers[i].active &&
            udp_handlers[i].port == destination_port) {

            udp_handlers[i].active = 0;
            udp_handlers[i].port = 0;
            udp_handlers[i].handler = 0;

            return 1;
        }
    }

    return 0;
}

int udp_send(
    uint32_t destination_ip,
    uint16_t source_port,
    uint16_t destination_port,
    const uint8_t *payload,
    uint16_t length
)
{
    return udp_send_internal(
        destination_ip,
        0,
        source_port,
        destination_port,
        payload,
        length,
        0
    );
}

int udp_send_broadcast(
    uint32_t source_ip,
    uint16_t source_port,
    uint16_t destination_port,
    const uint8_t *payload,
    uint16_t length
)
{
    return udp_send_internal(
        0xFFFFFFFFU,
        source_ip,
        source_port,
        destination_port,
        payload,
        length,
        1
    );
}

void udp_receive(
    uint32_t source_ip,
    const uint8_t *packet,
    uint16_t length
)
{
    if (!packet || length < UDP_HEADER_SIZE)
        return;

    uint16_t source_port = udp_read16(packet);
    uint16_t destination_port = udp_read16(packet + 2);
    uint16_t udp_length = udp_read16(packet + 4);

    if (udp_length < UDP_HEADER_SIZE ||
        udp_length > length ||
        source_port == 0 ||
        destination_port == 0) {
        return;
    }

    udp_rx_count++;

    const uint8_t *payload = packet + UDP_HEADER_SIZE;
    uint16_t payload_length = udp_length - UDP_HEADER_SIZE;

    /* First dispatch to the matching port handler. */
    for (uint32_t i = 0; i < UDP_MAX_HANDLERS; i++) {
        if (udp_handlers[i].active &&
            udp_handlers[i].port == destination_port &&
            udp_handlers[i].handler != 0) {

            udp_handlers[i].handler(
                source_ip,
                source_port,
                destination_port,
                payload,
                payload_length
            );

            return;
        }
    }

    /* Fall back to the legacy handler if no port matches. */
    if (udp_default_handler) {
        udp_default_handler(
            source_ip,
            source_port,
            destination_port,
            payload,
            payload_length
        );
    }
}

uint32_t udp_get_tx_count(void)
{
    return udp_tx_count;
}

uint32_t udp_get_rx_count(void)
{
    return udp_rx_count;
}

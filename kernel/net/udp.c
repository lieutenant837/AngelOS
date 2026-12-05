#include <stdint.h>

#include "udp.h"
#include "ipv4.h"

#define UDP_MAX_PAYLOAD 1472

static udp_receive_handler_t udp_handler;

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

    /*
     * A zero UDP checksum is legal for IPv4.
     */
    packet[6] = 0;
    packet[7] = 0;

    for (uint16_t i = 0; i < length; i++) {
        packet[UDP_HEADER_SIZE + i] = payload[i];
    }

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

    if (result) {
        udp_tx_count++;
    }

    return result;
}

void udp_init(void)
{
    udp_handler = 0;
    udp_tx_count = 0;
    udp_rx_count = 0;
}

void udp_set_receive_handler(udp_receive_handler_t handler)
{
    udp_handler = handler;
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
    if (packet == 0 || length < UDP_HEADER_SIZE) {
        return;
    }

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

    if (udp_handler != 0) {
        udp_handler(
            source_ip,
            source_port,
            destination_port,
            packet + UDP_HEADER_SIZE,
            udp_length - UDP_HEADER_SIZE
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
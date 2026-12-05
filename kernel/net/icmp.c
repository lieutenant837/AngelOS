#include <stdint.h>

#include "icmp.h"
#include "ipv4.h"

#define ICMP_HEADER_SIZE 8
#define ICMP_MAX_PACKET  1472

#define ICMP_ECHO_REPLY   0
#define ICMP_ECHO_REQUEST 8

static uint32_t icmp_received_count;
static uint32_t icmp_sent_count;

static void icmp_write16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static uint16_t icmp_checksum(
    const uint8_t *data,
    uint16_t length
)
{
    uint32_t sum = 0;

    for (uint16_t i = 0; i + 1 < length; i += 2) {
        sum += ((uint16_t)data[i] << 8) | data[i + 1];
    }

    if (length & 1)
        sum += (uint16_t)data[length - 1] << 8;

    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);

    return (uint16_t)~sum;
}

static void icmp_copy(
    uint8_t *dst,
    const uint8_t *src,
    uint16_t length
)
{
    for (uint16_t i = 0; i < length; i++)
        dst[i] = src[i];
}

void icmp_init(void)
{
    icmp_received_count = 0;
    icmp_sent_count = 0;
}

int icmp_send_echo_request(
    uint32_t destination_ip,
    uint16_t identifier,
    uint16_t sequence
)
{
    uint8_t packet[ICMP_HEADER_SIZE + 16];

    for (uint32_t i = 0; i < sizeof(packet); i++)
        packet[i] = 0;

    packet[0] = ICMP_ECHO_REQUEST;
    packet[1] = 0;

    icmp_write16(packet + 4, identifier);
    icmp_write16(packet + 6, sequence);

    for (uint16_t i = 8; i < sizeof(packet); i++)
        packet[i] = (uint8_t)i;

    icmp_write16(
        packet + 2,
        icmp_checksum(packet, sizeof(packet))
    );

    if (!ipv4_send(
        destination_ip,
        IPV4_PROTOCOL_ICMP,
        packet,
        sizeof(packet)
    )) {
        return 0;
    }

    icmp_sent_count++;

    return 1;
}

void icmp_receive(
    uint32_t source_ip,
    const uint8_t *packet,
    uint16_t length
)
{
    if (packet == 0 || length < ICMP_HEADER_SIZE)
        return;

    if (icmp_checksum(packet, length) != 0)
        return;

    uint8_t type = packet[0];
    uint8_t code = packet[1];

    if (code != 0)
        return;

    if (type == ICMP_ECHO_REPLY) {
        icmp_received_count++;
        return;
    }

    if (type != ICMP_ECHO_REQUEST)
        return;

    uint8_t reply[ICMP_MAX_PACKET];

    if (length > sizeof(reply))
        return;

    icmp_copy(reply, packet, length);

    reply[0] = ICMP_ECHO_REPLY;
    reply[1] = 0;

    reply[2] = 0;
    reply[3] = 0;

    icmp_write16(
        reply + 2,
        icmp_checksum(reply, length)
    );

    ipv4_send(
        source_ip,
        IPV4_PROTOCOL_ICMP,
        reply,
        length
    );
}

uint32_t icmp_get_received_count(void)
{
    return icmp_received_count;
}

uint32_t icmp_get_sent_count(void)
{
    return icmp_sent_count;
}
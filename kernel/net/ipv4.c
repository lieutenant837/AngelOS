
#include <stdint.h>

#include "ipv4.h"
#include "ethernet.h"
#include "arp.h"
#include "icmp.h"
#include "udp.h"
#include "tcp.h"

#define IPV4_HEADER_SIZE 20
#define IPV4_MAX_PACKET  1500

#define IPV4_ETHERNET_TYPE 0x0800
#define IPV4_TTL 64

static uint32_t ipv4_local_ip;
static uint32_t ipv4_gateway_ip;
static uint32_t ipv4_subnet_mask = 0xFFFFFF00U;
static uint16_t ipv4_identification;

static void ipv4_copy(
    uint8_t *dst,
    const uint8_t *src,
    uint16_t length
)
{
    for (uint16_t i = 0; i < length; i++)
        dst[i] = src[i];
}

static void ipv4_zero(uint8_t *buffer, uint16_t length)
{
    for (uint16_t i = 0; i < length; i++)
        buffer[i] = 0;
}

static uint16_t ipv4_read16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

static uint32_t ipv4_read32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           p[3];
}

static void ipv4_write16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void ipv4_write32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static uint16_t ipv4_checksum(
    const uint8_t *data,
    uint16_t length
)
{
    uint32_t sum = 0;

    for (uint16_t i = 0; i + 1 < length; i += 2)
        sum += ((uint16_t)data[i] << 8) | data[i + 1];

    if (length & 1)
        sum += (uint16_t)data[length - 1] << 8;

    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);

    return (uint16_t)~sum;
}

static int ipv4_mask_is_valid(uint32_t mask)
{
    if (mask == 0)
        return 0;

    uint32_t inverse = ~mask;

    /* A valid mask has contiguous one bits followed by zero bits. */
    return (inverse & (inverse + 1U)) == 0;
}

void ipv4_init(uint32_t local_ip, uint32_t gateway_ip)
{
    ipv4_local_ip = local_ip;
    ipv4_gateway_ip = gateway_ip;

    /* Default configuration until DHCP supplies a subnet mask. */
    ipv4_subnet_mask = 0xFFFFFF00U;

    ipv4_identification = 1;
}

void ipv4_set_gateway(uint32_t gateway_ip)
{
    ipv4_gateway_ip = gateway_ip;
}

void ipv4_set_local_ip(uint32_t local_ip)
{
    ipv4_local_ip = local_ip;
}

void ipv4_set_subnet_mask(uint32_t subnet_mask)
{
    if (ipv4_mask_is_valid(subnet_mask))
        ipv4_subnet_mask = subnet_mask;
}

uint32_t ipv4_get_local_ip(void)
{
    return ipv4_local_ip;
}

uint32_t ipv4_get_gateway_ip(void)
{
    return ipv4_gateway_ip;
}

uint32_t ipv4_get_subnet_mask(void)
{
    return ipv4_subnet_mask;
}

int ipv4_send(
    uint32_t destination_ip,
    uint8_t protocol,
    const uint8_t *payload,
    uint16_t length
)
{
    if (ipv4_local_ip == 0 ||
        destination_ip == 0 ||
        destination_ip == 0xFFFFFFFFU ||
        (payload == 0 && length != 0) ||
        length > IPV4_MAX_PACKET - IPV4_HEADER_SIZE) {
        return 0;
    }

    uint32_t next_hop;

    if ((destination_ip & ipv4_subnet_mask) ==
        (ipv4_local_ip & ipv4_subnet_mask)) {
        next_hop = destination_ip;
    } else {
        next_hop = ipv4_gateway_ip;
    }

    if (next_hop == 0)
        return 0;

    uint8_t destination_mac[6];

    if (!arp_lookup(next_hop, destination_mac)) {
        arp_request(ipv4_local_ip, next_hop);
        return 0;
    }

    uint8_t packet[IPV4_MAX_PACKET];

    uint16_t total_length = IPV4_HEADER_SIZE + length;

    ipv4_zero(packet, IPV4_HEADER_SIZE);

    packet[0] = 0x45;
    packet[1] = 0;

    ipv4_write16(packet + 2, total_length);
    ipv4_write16(packet + 4, ipv4_identification++);
    ipv4_write16(packet + 6, 0x4000);

    packet[8] = IPV4_TTL;
    packet[9] = protocol;

    ipv4_write32(packet + 12, ipv4_local_ip);
    ipv4_write32(packet + 16, destination_ip);

    ipv4_write16(
        packet + 10,
        ipv4_checksum(packet, IPV4_HEADER_SIZE)
    );

    if (length != 0)
        ipv4_copy(packet + IPV4_HEADER_SIZE, payload, length);

    return ethernet_transmit(
        destination_mac,
        ETH_TYPE_IPV4,
        packet,
        total_length
    );
}

int ipv4_send_broadcast(
    uint32_t source_ip,
    uint8_t protocol,
    const uint8_t *payload,
    uint16_t length
)
{
    if ((payload == 0 && length != 0) ||
        length > IPV4_MAX_PACKET - IPV4_HEADER_SIZE) {
        return 0;
    }

    static const uint8_t broadcast_mac[6] = {
        0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF
    };

    uint8_t packet[IPV4_MAX_PACKET];

    uint16_t total_length = IPV4_HEADER_SIZE + length;

    ipv4_zero(packet, IPV4_HEADER_SIZE);

    packet[0] = 0x45;
    packet[1] = 0;

    ipv4_write16(packet + 2, total_length);
    ipv4_write16(packet + 4, ipv4_identification++);
    ipv4_write16(packet + 6, 0x0000);

    packet[8] = IPV4_TTL;
    packet[9] = protocol;

    ipv4_write32(packet + 12, source_ip);
    ipv4_write32(packet + 16, 0xFFFFFFFFU);

    ipv4_write16(
        packet + 10,
        ipv4_checksum(packet, IPV4_HEADER_SIZE)
    );

    if (length != 0)
        ipv4_copy(packet + IPV4_HEADER_SIZE, payload, length);

    return ethernet_transmit(
        broadcast_mac,
        IPV4_ETHERNET_TYPE,
        packet,
        total_length
    );
}


void ipv4_receive(
    const uint8_t *packet,
    uint16_t length
)
{
    if (packet == 0 || length < IPV4_HEADER_SIZE)
        return;

    uint8_t version = packet[0] >> 4;
    uint8_t header_length = (packet[0] & 0x0F) * 4;

    if (version != 4 ||
        header_length < IPV4_HEADER_SIZE ||
        header_length > length) {
        return;
    }

    uint16_t total_length = ipv4_read16(packet + 2);

    if (total_length < header_length ||
        total_length > length) {
        return;
    }

    if (ipv4_checksum(packet, header_length) != 0)
        return;

    uint16_t fragment = ipv4_read16(packet + 6);

    /* Fragmented packets are not supported yet. */
    if (fragment & 0x3FFF)
        return;

    uint8_t protocol = packet[9];

    uint32_t source_ip = ipv4_read32(packet + 12);
    uint32_t destination_ip = ipv4_read32(packet + 16);

    const uint8_t *payload = packet + header_length;
    uint16_t payload_length = total_length - header_length;

    int accepted_destination =
        destination_ip == ipv4_local_ip ||
        destination_ip == 0xFFFFFFFFU;

    /*
     * DHCP may receive a unicast response to yiaddr
     * before the client has configured its address.
     */
    if (!accepted_destination &&
        ipv4_local_ip == 0 &&
        protocol == IPV4_PROTOCOL_UDP &&
        payload_length >= 4) {

        uint16_t udp_destination_port =
            ipv4_read16(payload + 2);

        if (udp_destination_port == 68)
            accepted_destination = 1;
    }

    if (!accepted_destination)
        return;

    if (protocol == IPV4_PROTOCOL_ICMP) {
        icmp_receive(
            source_ip,
            payload,
            payload_length
        );
    }
    else if (protocol == IPV4_PROTOCOL_UDP) {
        udp_receive(
            source_ip,
            payload,
            payload_length
        );
    }
    else if (protocol == IPV4_PROTOCOL_TCP) {
        tcp_receive(
            source_ip,
            payload,
            payload_length
        );
    }
}

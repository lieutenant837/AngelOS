
#include <stdint.h>

#include "arp.h"
#include "ethernet.h"
#include "netdev.h"

#define ARP_PACKET_SIZE 28

#define ARP_HTYPE_ETHERNET 1
#define ARP_PTYPE_IPV4     0x0800

#define ARP_REQUEST 1
#define ARP_REPLY   2

struct arp_entry {
    uint32_t ip;
    uint8_t mac[6];
    uint8_t valid;
};

static struct arp_entry arp_cache[ARP_CACHE_SIZE];

static uint32_t arp_local_ip;
static uint32_t arp_entry_count;

static const uint8_t arp_broadcast_mac[6] = {
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF
};

static const uint8_t *arp_get_mac_address(void)
{
    struct net_device *device = netdev_get_default();

    if (!device ||
        !device->initialized ||
        !device->active ||
        device->status != NETDEV_STATUS_UP) {
        return 0;
    }

    return device->mac_address;
}

static uint16_t arp_read16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

static uint32_t arp_read32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           p[3];
}

static void arp_write16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void arp_write32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static void arp_copy(
    uint8_t *destination,
    const uint8_t *source,
    uint32_t length
)
{
    if (!destination || !source)
        return;

    for (uint32_t i = 0; i < length; i++)
        destination[i] = source[i];
}

static int arp_mac_is_valid(const uint8_t *mac)
{
    if (!mac)
        return 0;

    uint8_t all_zero = 1;

    for (uint32_t i = 0; i < 6; i++) {
        if (mac[i] != 0)
            all_zero = 0;
    }

    if (all_zero || (mac[0] & 1))
        return 0;

    return 1;
}

static void arp_cache_insert(
    uint32_t ip,
    const uint8_t *mac
)
{
    if (ip == 0 ||
        ip == 0xFFFFFFFFU ||
        ip == arp_local_ip ||
        !arp_mac_is_valid(mac)) {
        return;
    }

    int slot = -1;

    for (uint32_t i = 0; i < ARP_CACHE_SIZE; i++) {
        if (arp_cache[i].valid &&
            arp_cache[i].ip == ip) {
            slot = (int)i;
            break;
        }

        if (!arp_cache[i].valid && slot < 0)
            slot = (int)i;
    }

    if (slot < 0)
        slot = (int)(ip % ARP_CACHE_SIZE);

    if (!arp_cache[slot].valid)
        arp_entry_count++;

    arp_cache[slot].ip = ip;

    arp_copy(
        arp_cache[slot].mac,
        mac,
        6
    );

    arp_cache[slot].valid = 1;
}

void arp_clear_cache(void)
{
    for (uint32_t i = 0; i < ARP_CACHE_SIZE; i++) {
        arp_cache[i].valid = 0;
        arp_cache[i].ip = 0;
    }

    arp_entry_count = 0;
}

void arp_init(uint32_t local_ip)
{
    arp_clear_cache();
    arp_local_ip = local_ip;
}

void arp_set_local_ip(uint32_t local_ip)
{
    if (arp_local_ip == local_ip)
        return;

    arp_local_ip = local_ip;

    /* Old entries may belong to the previous network configuration. */
    arp_clear_cache();
}

uint32_t arp_get_local_ip(void)
{
    return arp_local_ip;
}

int arp_lookup(uint32_t ip, uint8_t *mac)
{
    if (!mac || ip == 0)
        return 0;

    for (uint32_t i = 0; i < ARP_CACHE_SIZE; i++) {
        if (arp_cache[i].valid &&
            arp_cache[i].ip == ip) {

            arp_copy(mac, arp_cache[i].mac, 6);
            return 1;
        }
    }

    return 0;
}

int arp_request(
    uint32_t sender_ip,
    uint32_t target_ip
)
{
    if (target_ip == 0 ||
        target_ip == 0xFFFFFFFFU) {
        return 0;
    }

    const uint8_t *mac = arp_get_mac_address();

    if (!mac || !arp_mac_is_valid(mac))
        return 0;

    uint8_t packet[ARP_PACKET_SIZE] = {0};

    arp_write16(packet + 0, ARP_HTYPE_ETHERNET);
    arp_write16(packet + 2, ARP_PTYPE_IPV4);

    packet[4] = 6;
    packet[5] = 4;

    arp_write16(packet + 6, ARP_REQUEST);

    arp_copy(packet + 8, mac, 6);
    arp_write32(packet + 14, sender_ip);

    arp_write32(packet + 24, target_ip);

    return ethernet_transmit(
        arp_broadcast_mac,
        ETH_TYPE_ARP,
        packet,
        sizeof(packet)
    );
}

static void arp_send_reply(
    const uint8_t *destination_mac,
    uint32_t destination_ip
)
{
    if (arp_local_ip == 0 ||
        !arp_mac_is_valid(destination_mac) ||
        destination_ip == 0) {
        return;
    }

    const uint8_t *mac = arp_get_mac_address();

    if (!mac || !arp_mac_is_valid(mac))
        return;

    uint8_t packet[ARP_PACKET_SIZE] = {0};

    arp_write16(packet + 0, ARP_HTYPE_ETHERNET);
    arp_write16(packet + 2, ARP_PTYPE_IPV4);

    packet[4] = 6;
    packet[5] = 4;

    arp_write16(packet + 6, ARP_REPLY);

    arp_copy(packet + 8, mac, 6);
    arp_write32(packet + 14, arp_local_ip);

    arp_copy(packet + 18, destination_mac, 6);
    arp_write32(packet + 24, destination_ip);

    ethernet_transmit(
        destination_mac,
        ETH_TYPE_ARP,
        packet,
        sizeof(packet)
    );
}

void arp_receive(
    const uint8_t *packet,
    uint16_t length,
    const uint8_t *ethernet_source
)
{
    if (!packet ||
        !ethernet_source ||
        length < ARP_PACKET_SIZE) {
        return;
    }

    if (arp_read16(packet + 0) != ARP_HTYPE_ETHERNET ||
        arp_read16(packet + 2) != ARP_PTYPE_IPV4 ||
        packet[4] != 6 ||
        packet[5] != 4) {
        return;
    }

    uint16_t operation = arp_read16(packet + 6);

    if (operation != ARP_REQUEST &&
        operation != ARP_REPLY) {
        return;
    }

    uint32_t sender_ip = arp_read32(packet + 14);
    uint32_t target_ip = arp_read32(packet + 24);

    const uint8_t *sender_mac = packet + 8;

    if (!arp_mac_is_valid(sender_mac) ||
        !arp_mac_is_valid(ethernet_source)) {
        return;
    }

    for (uint32_t i = 0; i < 6; i++) {
        if (sender_mac[i] != ethernet_source[i])
            return;
    }

    if (sender_ip == arp_local_ip && arp_local_ip != 0)
        return;

    arp_cache_insert(sender_ip, sender_mac);

    if (operation == ARP_REQUEST &&
        arp_local_ip != 0 &&
        target_ip == arp_local_ip) {

        arp_send_reply(sender_mac, sender_ip);
    }
}

uint32_t arp_get_entry_count(void)
{
    return arp_entry_count;
}

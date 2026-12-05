#include <stdint.h>

#include "net.h"
#include "ethernet.h"
#include "ipv4.h"
#include "icmp.h"
#include "arp.h"
#include "udp.h"
#include "dns.h"

/*
 * Initial QEMU user-mode networking configuration.
 * DHCP will replace these fixed values later.
 */

#define NET_LOCAL_IP   0x0A00020F
#define NET_GATEWAY_IP 0x0A000202

static uint8_t net_initialized;

int net_init(void)
{
    net_initialized = 0;

    if (!ethernet_init())
        return 0;

    arp_init(NET_LOCAL_IP);

    ipv4_init(NET_LOCAL_IP, NET_GATEWAY_IP);
    udp_init();
    dns_init();
    icmp_init();

    net_initialized = 1;

    return 1;
}

void net_poll(void)
{
    if (!net_initialized)
        return;

    ethernet_poll();
}

int net_is_initialized(void)
{
    return net_initialized;
}

int net_arp_gateway(void)
{
    if (!net_initialized)
        return 0;

    uint8_t mac[6];

    if (arp_lookup(NET_GATEWAY_IP, mac))
        return 1;

    return arp_request(
        NET_LOCAL_IP,
        NET_GATEWAY_IP
    );
}

uint32_t net_get_arp_count(void)
{
    return arp_get_entry_count();
}
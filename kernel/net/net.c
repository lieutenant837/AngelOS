
#include <stdint.h>

#include "net.h"
#include "ethernet.h"
#include "ipv4.h"
#include "icmp.h"
#include "arp.h"
#include "udp.h"
#include "tcp.h"
#include "dns.h"
#include "dhcp.h"

#define NET_ARP_RETRY_POLLS 1000
#define NET_ARP_MAX_ATTEMPTS 5

static uint8_t net_initialized;

static uint8_t gateway_attempts;
static uint8_t gateway_waiting;
static uint32_t gateway_poll_counter;

static void net_gateway_start(void)
{
    uint32_t gateway = ipv4_get_gateway_ip();
    uint32_t local = ipv4_get_local_ip();

    if (gateway == 0 || local == 0)
        return;

    uint8_t mac[6];

    if (arp_lookup(gateway, mac)) {
        gateway_waiting = 0;
        return;
    }

    if (arp_request(local, gateway)) {
        gateway_attempts++;
        gateway_waiting = 1;
        gateway_poll_counter = 0;
    }
}

int net_init(void)
{
    net_initialized = 0;

    gateway_attempts = 0;
    gateway_waiting = 0;
    gateway_poll_counter = 0;

    if (!ethernet_init())
        return 0;

    /* Start without a statically assigned address. */
    arp_init(0);

    ipv4_init(0, 0);
    ipv4_set_subnet_mask(0);

    udp_init();
    dns_init();
    icmp_init();
    tcp_init();

    /* Initialize DHCP after UDP and DNS. */
    dhcp_init();

    net_initialized = 1;

    /* Begin DHCP Discover/Offer/Request/ACK negotiation. */
    if (!dhcp_start()) {
        net_initialized = 0;
        return 0;
    }

    return 1;
}

void net_poll(void)
{
    if (!net_initialized)
        return;

    /* Receive Ethernet, IPv4, UDP and DHCP packets. */
    ethernet_poll();
    tcp_poll();

    /* Advance DHCP state machine. */
    dhcp_poll();

    uint32_t gateway = ipv4_get_gateway_ip();
    uint32_t local = ipv4_get_local_ip();

    /* Do not attempt ARP before DHCP assigns an address. */
    if (gateway == 0 || local == 0) {
        gateway_waiting = 0;
        gateway_attempts = 0;
        gateway_poll_counter = 0;
        return;
}

    uint8_t mac[6];

    if (arp_lookup(gateway, mac)) {
        gateway_waiting = 0;
        gateway_attempts = 0;
        gateway_poll_counter = 0;
        return;
    }

    if (gateway_attempts >= NET_ARP_MAX_ATTEMPTS)
        return;

    if (!gateway_waiting) {
        net_gateway_start();
        return;
    }

    gateway_poll_counter++;

    if (gateway_poll_counter >= NET_ARP_RETRY_POLLS) {
        gateway_waiting = 0;
        gateway_poll_counter = 0;
        net_gateway_start();
    }
}

int net_is_initialized(void)
{
    return net_initialized;
}

int net_arp_gateway(void)
{
    if (!net_initialized)
        return 0;

    uint32_t gateway = ipv4_get_gateway_ip();

    if (gateway == 0 || ipv4_get_local_ip() == 0)
        return 0;

    uint8_t mac[6];

    if (arp_lookup(gateway, mac))
        return 1;

    gateway_attempts = 0;
    gateway_waiting = 0;
    gateway_poll_counter = 0;

    net_gateway_start();

    return gateway_waiting;
}

uint32_t net_get_arp_count(void)
{
    return arp_get_entry_count();
}

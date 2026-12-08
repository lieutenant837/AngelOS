
#ifndef ANGEL_NET_ARP_H
#define ANGEL_NET_ARP_H

#include <stdint.h>

#define ARP_CACHE_SIZE 32

void arp_init(uint32_t local_ip);

void arp_set_local_ip(uint32_t local_ip);
uint32_t arp_get_local_ip(void);
void arp_clear_cache(void);

int arp_request(
    uint32_t sender_ip,
    uint32_t target_ip
);

void arp_receive(
    const uint8_t *packet,
    uint16_t length,
    const uint8_t *ethernet_source
);

uint32_t arp_get_entry_count(void);

int arp_lookup(
    uint32_t ip,
    uint8_t *mac
);

#endif

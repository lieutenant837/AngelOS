
#ifndef ANGEL_NET_IPV4_H
#define ANGEL_NET_IPV4_H

#include <stdint.h>

#define IPV4_PROTOCOL_ICMP 1
#define IPV4_PROTOCOL_TCP  6
#define IPV4_PROTOCOL_UDP  17

void ipv4_init(uint32_t local_ip, uint32_t gateway_ip);

void ipv4_set_gateway(uint32_t gateway_ip);
void ipv4_set_local_ip(uint32_t local_ip);
void ipv4_set_subnet_mask(uint32_t subnet_mask);

uint32_t ipv4_get_local_ip(void);
uint32_t ipv4_get_gateway_ip(void);
uint32_t ipv4_get_subnet_mask(void);

int ipv4_send(
    uint32_t destination_ip,
    uint8_t protocol,
    const uint8_t *payload,
    uint16_t length
);

int ipv4_send_broadcast(
    uint32_t source_ip,
    uint8_t protocol,
    const uint8_t *payload,
    uint16_t length
);

void ipv4_receive(
    const uint8_t *packet,
    uint16_t length
);

#endif

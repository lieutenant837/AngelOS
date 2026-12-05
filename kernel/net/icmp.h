#ifndef ANGEL_NET_ICMP_H
#define ANGEL_NET_ICMP_H

#include <stdint.h>

void icmp_init(void);

void icmp_receive(
    uint32_t source_ip,
    const uint8_t *packet,
    uint16_t length
);

int icmp_send_echo_request(
    uint32_t destination_ip,
    uint16_t identifier,
    uint16_t sequence
);

uint32_t icmp_get_received_count(void);
uint32_t icmp_get_sent_count(void);

#endif
#ifndef ANGEL_NET_ETHERNET_H
#define ANGEL_NET_ETHERNET_H

#include <stdint.h>

#define ETH_TYPE_IPV4 0x0800
#define ETH_TYPE_ARP  0x0806

int ethernet_init(void);
void ethernet_poll(void);

int ethernet_transmit(
    const uint8_t *destination,
    uint16_t type,
    const uint8_t *payload,
    uint16_t length
);

uint32_t ethernet_get_rx_count(void);
uint32_t ethernet_get_tx_count(void);

#endif
#ifndef ANGEL_NET_H
#define ANGEL_NET_H

#include <stdint.h>

int net_init(void);
void net_poll(void);

int net_is_initialized(void);

int net_arp_gateway(void);

uint32_t net_get_arp_count(void);

#endif
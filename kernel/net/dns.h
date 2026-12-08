
#ifndef ANGEL_NET_DNS_H
#define ANGEL_NET_DNS_H

#include <stdint.h>

void dns_init(void);

void dns_set_server(uint32_t server_ip);
uint32_t dns_get_server(void);

int dns_resolve(
    const char *hostname,
    uint32_t *ip_out
);

#endif

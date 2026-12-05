#ifndef ANGEL_NET_DNS_H
#define ANGEL_NET_DNS_H

#include <stdint.h>

void dns_init(void);

int dns_resolve(
    const char *hostname,
    uint32_t *ip_out
);

#endif
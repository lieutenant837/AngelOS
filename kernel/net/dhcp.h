
#ifndef ANGEL_NET_DHCP_H
#define ANGEL_NET_DHCP_H

#include <stdint.h>

#define DHCP_STATE_OFF       0
#define DHCP_STATE_DISCOVER  1
#define DHCP_STATE_REQUEST   2
#define DHCP_STATE_BOUND     3
#define DHCP_STATE_FAILED    4
#define DHCP_STATE_RENEWING  5
#define DHCP_STATE_REBINDING 6

void dhcp_init(void);
int dhcp_start(void);
void dhcp_poll(void);

uint8_t dhcp_get_state(void);
int dhcp_is_configured(void);

uint32_t dhcp_get_lease_time(void);
uint32_t dhcp_get_server_ip(void);
uint32_t dhcp_get_dns_server(void);
uint32_t dhcp_get_renewal_time(void);
uint32_t dhcp_get_rebinding_time(void);
uint32_t dhcp_get_remaining_lease_time(void);


#endif

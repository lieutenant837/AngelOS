
#ifndef ANGEL_NET_UDP_H
#define ANGEL_NET_UDP_H

#include <stdint.h>

#define UDP_HEADER_SIZE 8
#define UDP_MAX_HANDLERS 8

typedef void (*udp_receive_handler_t)(
    uint32_t source_ip,
    uint16_t source_port,
    uint16_t destination_port,
    const uint8_t *payload,
    uint16_t length
);

void udp_init(void);

void udp_set_receive_handler(udp_receive_handler_t handler);

int udp_register_receive_handler(
    uint16_t destination_port,
    udp_receive_handler_t handler
);

int udp_unregister_receive_handler(
    uint16_t destination_port
);

int udp_send(
    uint32_t destination_ip,
    uint16_t source_port,
    uint16_t destination_port,
    const uint8_t *payload,
    uint16_t length
);

int udp_send_broadcast(
    uint32_t source_ip,
    uint16_t source_port,
    uint16_t destination_port,
    const uint8_t *payload,
    uint16_t length
);

void udp_receive(
    uint32_t source_ip,
    const uint8_t *packet,
    uint16_t length
);

uint32_t udp_get_tx_count(void);
uint32_t udp_get_rx_count(void);

#endif

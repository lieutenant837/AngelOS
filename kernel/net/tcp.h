#ifndef ANGEL_NET_TCP_H
#define ANGEL_NET_TCP_H

#include <stdint.h>

#define TCP_PROTOCOL 6

#define TCP_MAX_CONNECTIONS 16
#define TCP_MAX_DATA 1024

#define TCP_STATE_CLOSED       0
#define TCP_STATE_SYN_SENT     1
#define TCP_STATE_SYN_RECEIVED 2
#define TCP_STATE_ESTABLISHED  3
#define TCP_STATE_FIN_WAIT     4
#define TCP_STATE_CLOSE_WAIT   5
#define TCP_STATE_LAST_ACK     6
#define TCP_STATE_TIME_WAIT    7

#define TCP_FLAG_FIN 0x01
#define TCP_FLAG_SYN 0x02
#define TCP_FLAG_RST 0x04
#define TCP_FLAG_PSH 0x08
#define TCP_FLAG_ACK 0x10
#define TCP_FLAG_URG 0x20

struct tcp_connection {
    uint32_t remote_ip;

    uint16_t local_port;
    uint16_t remote_port;

    uint32_t sequence_number;
    uint32_t acknowledgment_number;

    uint32_t remote_sequence;
    uint32_t remote_window;

    uint32_t tx_bytes;
    uint32_t rx_bytes;

    uint8_t state;
    uint8_t active;
};

void tcp_init(void);
void tcp_poll(void);

void tcp_receive(
    uint32_t source_ip,
    const uint8_t *packet,
    uint16_t length
);

int tcp_connect_ex(
    uint32_t destination_ip,
    uint16_t destination_port,
    uint16_t *local_port
);

int tcp_get_connection(
    uint32_t index,
    struct tcp_connection *connection
);

int tcp_connect(
    uint32_t destination_ip,
    uint16_t destination_port
);

int tcp_send(
    uint32_t remote_ip,
    uint16_t local_port,
    uint16_t remote_port,
    const uint8_t *data,
    uint16_t length
);

int tcp_close(
    uint32_t remote_ip,
    uint16_t local_port,
    uint16_t remote_port
);

int tcp_get_state(
    uint32_t remote_ip,
    uint16_t local_port,
    uint16_t remote_port
);

uint32_t tcp_get_tx_count(void);
uint32_t tcp_get_rx_count(void);
uint32_t tcp_get_connection_count(void);

uint32_t tcp_available(uint32_t remote_ip,
                       uint16_t local_port,
                       uint16_t remote_port);

int tcp_read(uint32_t remote_ip,
             uint16_t local_port,
             uint16_t remote_port,
             uint8_t *buffer,
             uint16_t max_length);

#endif

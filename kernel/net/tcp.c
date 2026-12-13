#include <stdint.h>

#include "tcp.h"
#include "ipv4.h"

#define TCP_HEADER_SIZE 20
#define TCP_MAX_PACKET  1200
#define TCP_DEFAULT_WINDOW 4096
#define TCP_RETRY_LIMIT 5

struct tcp_internal_connection {
    struct tcp_connection public;

    uint32_t initial_sequence;
    uint32_t last_activity;
    uint32_t retry_sequence;

    uint16_t retry_length;

    uint8_t retry_flags;
    uint8_t retries;

    uint8_t rx_buffer[TCP_MAX_DATA];
    uint16_t rx_head;
    uint16_t rx_tail;
    uint16_t rx_used;
};

static struct tcp_internal_connection
    tcp_connections[TCP_MAX_CONNECTIONS];

static uint32_t tcp_tx_count;
static uint32_t tcp_rx_count;
static uint32_t tcp_clock;
static uint32_t tcp_next_sequence;

static uint16_t tcp_buffer_free(
    const struct tcp_internal_connection *c
)
{
    return (uint16_t)(TCP_MAX_DATA - c->rx_used);
}

static void tcp_buffer_write(
    struct tcp_internal_connection *c,
    const uint8_t *data,
    uint16_t length
)
{
    for (uint16_t i = 0; i < length; i++) {
        c->rx_buffer[c->rx_head] = data[i];
        c->rx_head = (uint16_t)((c->rx_head + 1) % TCP_MAX_DATA);
    }

    c->rx_used = (uint16_t)(c->rx_used + length);
}

static void tcp_zero(uint8_t *p, uint16_t length)
{
    for (uint16_t i = 0; i < length; i++)
        p[i] = 0;
}

static void tcp_copy(
    uint8_t *dst,
    const uint8_t *src,
    uint16_t length
)
{
    for (uint16_t i = 0; i < length; i++)
        dst[i] = src[i];
}

static uint16_t tcp_read16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

static uint32_t tcp_read32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           p[3];
}

static void tcp_write16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void tcp_write32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static uint16_t tcp_checksum(
    uint32_t source_ip,
    uint32_t destination_ip,
    const uint8_t *segment,
    uint16_t length
)
{
    uint32_t sum = 0;

    sum += (source_ip >> 16) & 0xFFFF;
    sum += source_ip & 0xFFFF;
    sum += (destination_ip >> 16) & 0xFFFF;
    sum += destination_ip & 0xFFFF;
    sum += TCP_PROTOCOL;
    sum += length;

    for (uint16_t i = 0; i + 1 < length; i += 2)
        sum += ((uint16_t)segment[i] << 8) | segment[i + 1];

    if (length & 1)
        sum += (uint16_t)segment[length - 1] << 8;

    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);

    return (uint16_t)~sum;
}

static struct tcp_internal_connection *tcp_find(
    uint32_t remote_ip,
    uint16_t local_port,
    uint16_t remote_port
)
{
    for (uint32_t i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        struct tcp_internal_connection *c = &tcp_connections[i];

        if (c->public.active &&
            c->public.remote_ip == remote_ip &&
            c->public.local_port == local_port &&
            c->public.remote_port == remote_port)
            return c;
    }

    return 0;
}

static struct tcp_internal_connection *tcp_allocate(void)
{
    for (uint32_t i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        if (!tcp_connections[i].public.active)
            return &tcp_connections[i];
    }

    return 0;
}

static void tcp_release(struct tcp_internal_connection *c)
{
    tcp_zero(
        (uint8_t *)c,
        sizeof(struct tcp_internal_connection)
    );
}

static int tcp_transmit(
    struct tcp_internal_connection *c,
    uint8_t flags,
    const uint8_t *data,
    uint16_t length
)
{
    if (!c || length > TCP_MAX_PACKET - TCP_HEADER_SIZE)
        return 0;

    uint8_t packet[TCP_MAX_PACKET];

    uint16_t total_length = TCP_HEADER_SIZE + length;

    tcp_zero(packet, TCP_HEADER_SIZE);

    tcp_write16(packet, c->public.local_port);
    tcp_write16(packet + 2, c->public.remote_port);

    tcp_write32(packet + 4, c->public.sequence_number);
    tcp_write32(packet + 8, c->public.acknowledgment_number);

    packet[12] = 0x50;
    packet[13] = flags;

    uint16_t receive_window = c->public.active
        ? tcp_buffer_free(c)
        : TCP_MAX_DATA;

    tcp_write16(packet + 14, receive_window);

    if (length)
        tcp_copy(packet + TCP_HEADER_SIZE, data, length);

    tcp_write16(
        packet + 16,
        tcp_checksum(
            ipv4_get_local_ip(),
            c->public.remote_ip,
            packet,
            total_length
        )
    );

    if (!ipv4_send(
        c->public.remote_ip,
        IPV4_PROTOCOL_TCP,
        packet,
        total_length
    ))
        return 0;

    tcp_tx_count++;
    c->last_activity = tcp_clock;

    return 1;
}

void tcp_init(void)
{
    tcp_zero(
        (uint8_t *)tcp_connections,
        sizeof(tcp_connections)
    );

    tcp_tx_count = 0;
    tcp_rx_count = 0;
    tcp_clock = 0;
    tcp_next_sequence = 0xA05F1234;
}

int tcp_connect_ex(
    uint32_t destination_ip,
    uint16_t destination_port,
    uint16_t *local_port
)
{
    if (!destination_ip || !destination_port || !local_port)
        return 0;

    struct tcp_internal_connection *c = tcp_allocate();

    if (!c)
        return 0;

    tcp_zero(
        (uint8_t *)c,
        sizeof(struct tcp_internal_connection)
    );

    c->public.active = 1;
    c->public.remote_ip = destination_ip;
    c->public.remote_port = destination_port;

    c->public.local_port =
        (uint16_t)(49152 + (tcp_next_sequence & 0x3FFF));

    if (!c->public.local_port)
        c->public.local_port = 49152;

    c->public.sequence_number = tcp_next_sequence++;
    c->initial_sequence = c->public.sequence_number;
    c->public.acknowledgment_number = 0;
    c->public.state = TCP_STATE_SYN_SENT;

    if (!tcp_transmit(c, TCP_FLAG_SYN, 0, 0)) {
        tcp_release(c);
        return 0;
    }

    *local_port = c->public.local_port;
    return 1;
}

int tcp_connect(
    uint32_t destination_ip,
    uint16_t destination_port
)
{
    uint16_t local_port;
    return tcp_connect_ex(destination_ip, destination_port, &local_port);
}

void tcp_receive(
    uint32_t source_ip,
    const uint8_t *packet,
    uint16_t length
)
{
    if (!packet || length < TCP_HEADER_SIZE)
        return;

    uint16_t source_port = tcp_read16(packet);
    uint16_t destination_port = tcp_read16(packet + 2);

    uint32_t sequence = tcp_read32(packet + 4);
    uint32_t acknowledgment = tcp_read32(packet + 8);

    uint8_t header_length = (packet[12] >> 4) * 4;
    uint8_t flags = packet[13];

    uint16_t window = tcp_read16(packet + 14);

    if (source_port == 0 ||
        destination_port == 0 ||
        header_length < TCP_HEADER_SIZE ||
        header_length > length)
        return;

    if (tcp_checksum(
        source_ip,
        ipv4_get_local_ip(),
        packet,
        length
    ) != 0)
        return;

    struct tcp_internal_connection *c = tcp_find(
        source_ip,
        destination_port,
        source_port
    );

    if (!c) {
        if ((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK | TCP_FLAG_RST)) ==
            TCP_FLAG_SYN) {

            c = tcp_allocate();

            if (!c)
                return;

            tcp_zero(
                (uint8_t *)c,
                sizeof(struct tcp_internal_connection)
            );

            c->public.active = 1;
            c->public.remote_ip = source_ip;
            c->public.local_port = destination_port;
            c->public.remote_port = source_port;
            c->public.sequence_number = tcp_next_sequence++;
            c->public.acknowledgment_number = sequence + 1;
            c->public.remote_sequence = sequence;
            c->public.remote_window = window;
            c->public.state = TCP_STATE_SYN_RECEIVED;

            if (!tcp_transmit(
                c,
                TCP_FLAG_SYN | TCP_FLAG_ACK,
                0,
                0
            ))
                tcp_release(c);
        }

        return;
    }

    if (flags & TCP_FLAG_RST) {
        tcp_release(c);
        return;
    }

    c->public.remote_window = window;
    c->last_activity = tcp_clock;
    tcp_rx_count++;

    uint16_t payload_length = length - header_length;

    if (c->public.state == TCP_STATE_SYN_SENT) {
        if ((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK)) ==
                (TCP_FLAG_SYN | TCP_FLAG_ACK) &&
            acknowledgment == c->public.sequence_number + 1) {

            c->public.remote_sequence = sequence;
            c->public.acknowledgment_number =
                sequence + 1;

            c->public.sequence_number++;

            if (!tcp_transmit(c, TCP_FLAG_ACK, 0, 0))
                return;

            c->public.state = TCP_STATE_ESTABLISHED;
        }

        return;
    }

    if (c->public.state == TCP_STATE_SYN_RECEIVED) {
        if ((flags & TCP_FLAG_ACK) &&
            acknowledgment == c->public.sequence_number + 1) {

            c->public.sequence_number++;
            c->public.state = TCP_STATE_ESTABLISHED;
        }

        return;
    }

    if (c->public.state != TCP_STATE_ESTABLISHED &&
        c->public.state != TCP_STATE_FIN_WAIT &&
        c->public.state != TCP_STATE_CLOSE_WAIT)
        return;

    if (payload_length) {
        if (sequence != c->public.acknowledgment_number ||
            payload_length > tcp_buffer_free(c)) {
            tcp_transmit(c, TCP_FLAG_ACK, 0, 0);
            return;
        }

        tcp_buffer_write(
            c,
            packet + header_length,
            payload_length
        );

        c->public.acknowledgment_number += payload_length;
        c->public.rx_bytes += payload_length;

        tcp_transmit(c, TCP_FLAG_ACK, 0, 0);
    }

    if (flags & TCP_FLAG_FIN) {
        c->public.acknowledgment_number++;
        tcp_transmit(c, TCP_FLAG_ACK, 0, 0);

        c->public.state = TCP_STATE_CLOSE_WAIT;
    }

    if (flags & TCP_FLAG_ACK) {
        if (acknowledgment > c->public.sequence_number)
            c->public.sequence_number = acknowledgment;
    }
}

int tcp_send(
    uint32_t remote_ip,
    uint16_t local_port,
    uint16_t remote_port,
    const uint8_t *data,
    uint16_t length
)
{
    if (!data || !length)
        return 0;

    struct tcp_internal_connection *c = tcp_find(
        remote_ip,
        local_port,
        remote_port
    );

    if (!c || c->public.state != TCP_STATE_ESTABLISHED)
        return 0;

    if (length > TCP_MAX_PACKET - TCP_HEADER_SIZE)
        return 0;

    if (!tcp_transmit(
        c,
        TCP_FLAG_ACK | TCP_FLAG_PSH,
        data,
        length
    ))
        return 0;

    c->public.sequence_number += length;
    c->public.tx_bytes += length;

    return 1;
}

int tcp_close(
    uint32_t remote_ip,
    uint16_t local_port,
    uint16_t remote_port
)
{
    struct tcp_internal_connection *c = tcp_find(
        remote_ip,
        local_port,
        remote_port
    );

    if (!c || c->public.state != TCP_STATE_ESTABLISHED)
        return 0;

    if (!tcp_transmit(c, TCP_FLAG_FIN | TCP_FLAG_ACK, 0, 0))
        return 0;

    c->public.sequence_number++;
    c->public.state = TCP_STATE_FIN_WAIT;

    return 1;
}

int tcp_get_state(
    uint32_t remote_ip,
    uint16_t local_port,
    uint16_t remote_port
)
{
    struct tcp_internal_connection *c = tcp_find(
        remote_ip,
        local_port,
        remote_port
    );

    return c ? c->public.state : TCP_STATE_CLOSED;
}

void tcp_poll(void)
{
    tcp_clock++;
}

uint32_t tcp_get_tx_count(void)
{
    return tcp_tx_count;
}

uint32_t tcp_get_rx_count(void)
{
    return tcp_rx_count;
}

uint32_t tcp_get_connection_count(void)
{
    uint32_t count = 0;

    for (uint32_t i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        if (tcp_connections[i].public.active)
            count++;
    }

    return count;
}

uint32_t tcp_available(
    uint32_t remote_ip,
    uint16_t local_port,
    uint16_t remote_port
)
{
    struct tcp_internal_connection *c = tcp_find(
        remote_ip,
        local_port,
        remote_port
    );

    return c ? c->rx_used : 0;
}

int tcp_read(
    uint32_t remote_ip,
    uint16_t local_port,
    uint16_t remote_port,
    uint8_t *buffer,
    uint16_t max_length
)
{
    if (!buffer || !max_length)
        return 0;

    struct tcp_internal_connection *c = tcp_find(
        remote_ip,
        local_port,
        remote_port
    );

    if (!c || !c->rx_used)
        return 0;

    uint16_t count = c->rx_used;
    if (count > max_length)
        count = max_length;

    for (uint16_t i = 0; i < count; i++) {
        buffer[i] = c->rx_buffer[c->rx_tail];
        c->rx_tail = (uint16_t)((c->rx_tail + 1) % TCP_MAX_DATA);
    }

    c->rx_used = (uint16_t)(c->rx_used - count);

    /* Advertise the newly available receive-buffer space. */
    tcp_transmit(c, TCP_FLAG_ACK, 0, 0);

    return count;
}

int tcp_get_connection(
    uint32_t index,
    struct tcp_connection *connection
)
{
    if (!connection)
        return 0;

    uint32_t current = 0;

    for (uint32_t i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        if (!tcp_connections[i].public.active)
            continue;

        if (current == index) {
            *connection = tcp_connections[i].public;
            return 1;
        }

        current++;
    }

    return 0;
}

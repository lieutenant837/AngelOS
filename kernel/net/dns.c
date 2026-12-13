#include <stdint.h>

#include "dns.h"
#include "udp.h"
#include "net.h"
#include "../drivers/pit.h"

#define DNS_DEFAULT_SERVER_IP 0x0A000203U
static uint32_t dns_server_ip = DNS_DEFAULT_SERVER_IP;
#define DNS_SERVER_PORT     53
#define DNS_CLIENT_PORT     53000

#define DNS_MAX_PACKET      512
#define DNS_MAX_HOSTNAME    253
#define DNS_CACHE_SIZE      16
#define DNS_TICKS_PER_SECOND 100ULL

#define DNS_TIMEOUT_POLLS   5000000U
#define DNS_RETRY_POLLS     4096U

typedef struct {
    char hostname[DNS_MAX_HOSTNAME + 1];
    uint32_t ip;
    uint32_t ttl_seconds;
    uint64_t stored_at_tick;
    uint8_t valid;
} dns_cache_entry_t;

static dns_cache_entry_t dns_cache[DNS_CACHE_SIZE];

static uint16_t dns_transaction_id = 0xA051;

static volatile uint8_t dns_waiting;
static volatile uint8_t dns_finished;
static volatile uint8_t dns_success;

static uint16_t dns_active_id;
static uint32_t dns_result;
static uint32_t dns_result_ttl;

static char dns_active_hostname[DNS_MAX_HOSTNAME + 1];

static void dns_write16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static uint16_t dns_read16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

static uint32_t dns_read32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static char dns_lower(char c)
{
    if (c >= 'A' && c <= 'Z')
        return (char)(c + ('a' - 'A'));

    return c;
}

static int dns_string_equal(const char *a, const char *b)
{
    while (*a && *b) {
        if (dns_lower(*a) != dns_lower(*b))
            return 0;

        a++;
        b++;
    }

    return *a == 0 && *b == 0;
}

static int dns_normalize_hostname(
    const char *input,
    char *output
)
{
    if (input == 0 || output == 0)
        return 0;

    uint16_t length = 0;

    while (input[length]) {
        if (length >= DNS_MAX_HOSTNAME)
            return 0;

        output[length] = dns_lower(input[length]);
        length++;
    }

    if (length == 0)
        return 0;

    if (output[length - 1] == '.') {
        output[length - 1] = 0;
        length--;
    }

    if (length == 0)
        return 0;

    output[length] = 0;

    uint16_t label_length = 0;

    for (uint16_t i = 0; i <= length; i++) {
        char c = output[i];

        if (c == '.' || c == 0) {
            if (label_length == 0 || label_length > 63)
                return 0;

            label_length = 0;
            continue;
        }

        if (!((c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') ||
              c == '-')) {
            return 0;
        }

        label_length++;
    }
    return 1;
}

static int dns_cache_lookup(
    const char *hostname,
    uint32_t *ip_out
)
{
    uint64_t now = pit_get_ticks();

    for (uint32_t i = 0; i < DNS_CACHE_SIZE; i++) {
        if (!dns_cache[i].valid)
            continue;

        uint64_t lifetime =
            (uint64_t)dns_cache[i].ttl_seconds *
            DNS_TICKS_PER_SECOND;

        if ((now - dns_cache[i].stored_at_tick) >= lifetime) {
            dns_cache[i].valid = 0;
            continue;
        }

        if (dns_string_equal(
                dns_cache[i].hostname,
                hostname)) {
            *ip_out = dns_cache[i].ip;
            return 1;
        }
    }

    return 0;
}

static void dns_cache_store(
    const char *hostname,
    uint32_t ip,
    uint32_t ttl_seconds
)
{
    static uint32_t next_entry;

    /* A zero-TTL answer must not be cached. */
    if (ttl_seconds == 0)
        return;

    uint32_t index = next_entry++ % DNS_CACHE_SIZE;

    uint16_t i = 0;

    while (hostname[i] &&
           i < DNS_MAX_HOSTNAME) {
        dns_cache[index].hostname[i] = hostname[i];
        i++;
    }

    dns_cache[index].hostname[i] = 0;
    dns_cache[index].ip = ip;
    dns_cache[index].ttl_seconds = ttl_seconds;
    dns_cache[index].stored_at_tick = pit_get_ticks();
    dns_cache[index].valid = 1;
}

/*
 * Skip a DNS-encoded name.
 *
 * Handles both ordinary labels and compressed-name pointers.
 * Returns the offset after the encoded name, or -1 on failure.
 */
static int dns_skip_name(
    const uint8_t *packet,
    uint16_t length,
    uint16_t offset
)
{
    while (offset < length) {
        uint8_t label = packet[offset];

        if (label == 0)
            return offset + 1;

        /* Compressed DNS name pointer. */
        if ((label & 0xC0) == 0xC0) {
            if (offset + 1 >= length)
                return -1;

            return offset + 2;
        }

        /* Reserved label encodings are invalid. */
        if (label & 0xC0)
            return -1;

        if (label > 63)
            return -1;

        offset++;

        if ((uint32_t)offset + label > length)
            return -1;

        offset += label;
    }

    return -1;
}

static int dns_build_query(
    uint8_t *packet,
    uint16_t *length_out,
    const char *hostname
)
{
    for (uint16_t i = 0; i < DNS_MAX_PACKET; i++)
        packet[i] = 0;

    dns_active_id = ++dns_transaction_id;

    dns_write16(packet, dns_active_id);

    /* Standard query, recursion desired. */
    dns_write16(packet + 2, 0x0100);

    dns_write16(packet + 4, 1);

    /* No answer, authority, or additional records. */
    dns_write16(packet + 6, 0);
    dns_write16(packet + 8, 0);
    dns_write16(packet + 10, 0);

    uint16_t offset = 12;
    uint16_t label_start = 0;

    for (uint16_t i = 0;; i++) {
        char c = hostname[i];

        if (c == '.' || c == 0) {
            uint16_t label_length = i - label_start;

            if (label_length == 0 || label_length > 63)
                return 0;

            if (offset + label_length + 1 >= DNS_MAX_PACKET)
                return 0;

            packet[offset++] = (uint8_t)label_length;

            for (uint16_t j = label_start; j < i; j++)
                packet[offset++] = (uint8_t)hostname[j];

            if (c == 0)
                break;

            label_start = i + 1;
        }
    }

    packet[offset++] = 0;

    /* QTYPE: A (IPv4). */
    dns_write16(packet + offset, 1);
    offset += 2;

    /* QCLASS: IN (Internet). */
    dns_write16(packet + offset, 1);
    offset += 2;

    *length_out = offset;
    return 1;
}

static void dns_receive_handler(
    uint32_t source_ip,
    uint16_t source_port,
    uint16_t destination_port,
    const uint8_t *payload,
    uint16_t length
)
{
    if (!dns_waiting || payload == 0)
        return;

    if (source_ip != dns_server_ip ||
        source_port != DNS_SERVER_PORT ||
        destination_port != DNS_CLIENT_PORT) {
        return;
    }

    if (length < 12)
        return;

    if (dns_read16(payload) != dns_active_id)
        return;

    uint16_t flags = dns_read16(payload + 2);

    /* Must be a response to a standard query. */
    if (!(flags & 0x8000) ||
        (flags & 0x7800) ||
        (flags & 0x0200)) {
        return;
    }

    /* Nonzero response code means resolution failed. */
    if (flags & 0x000F) {
        dns_success = 0;
        dns_finished = 1;
        return;
    }

    uint16_t questions = dns_read16(payload + 4);
    uint16_t answers = dns_read16(payload + 6);

    if (questions != 1) {
        dns_success = 0;
        dns_finished = 1;
        return;
    }

    int offset = dns_skip_name(payload, length, 12);

    if (offset < 0 || offset + 4 > length)
        return;

    offset += 4;

    for (uint16_t i = 0; i < answers; i++) {
        offset = dns_skip_name(
            payload,
            length,
            (uint16_t)offset
        );

        if (offset < 0 || offset + 10 > length)
            return;

        uint16_t type = dns_read16(payload + offset);
        uint16_t class_code = dns_read16(payload + offset + 2);
        uint32_t ttl = dns_read32(payload + offset + 4);
        uint16_t data_length = dns_read16(payload + offset + 8);

        offset += 10;

        if ((uint32_t)offset + data_length > length)
            return;

        if (type == 1 &&
            class_code == 1 &&
            data_length == 4) {
            dns_result = dns_read32(payload + offset);
            dns_result_ttl = ttl;
            dns_success = 1;
            dns_finished = 1;
            return;
        }

        offset += data_length;
    }

    dns_success = 0;
    dns_finished = 1;
}

void dns_set_server(uint32_t server_ip)
{
    if (server_ip == 0)
        return;

    if (dns_server_ip != server_ip) {
        dns_server_ip = server_ip;

        /* Clear cached results after a network change. */
        for (uint32_t i = 0; i < DNS_CACHE_SIZE; i++)
            dns_cache[i].valid = 0;
    }
}

uint32_t dns_get_server(void)
{
    return dns_server_ip;
}

void dns_init(void)
{
    for (uint32_t i = 0; i < DNS_CACHE_SIZE; i++)
        dns_cache[i].valid = 0;

    dns_waiting = 0;
    dns_finished = 0;
    dns_success = 0;
    dns_result = 0;
    dns_result_ttl = 0;
    if (!udp_register_receive_handler(
        DNS_CLIENT_PORT,
        dns_receive_handler)) {
        return;
    }
}

int dns_resolve(
    const char *hostname,
    uint32_t *ip_out
)
{
    if (hostname == 0 || ip_out == 0)
        return 0;

    if (!net_is_initialized())
        return 0;

    char normalized[DNS_MAX_HOSTNAME + 1];

    if (!dns_normalize_hostname(hostname, normalized))
        return 0;

    if (dns_cache_lookup(normalized, ip_out))
        return 1;

    uint8_t packet[DNS_MAX_PACKET];
    uint16_t packet_length;

    if (!dns_build_query(
            packet,
            &packet_length,
            normalized)) {
        return 0;
    }

    uint16_t i = 0;

    while (normalized[i]) {
        dns_active_hostname[i] = normalized[i];
        i++;
    }

    dns_active_hostname[i] = 0;

    dns_waiting = 1;
    dns_finished = 0;
    dns_success = 0;
    dns_result = 0;
    dns_result_ttl = 0;

    uint8_t query_sent = 0;

    for (uint32_t poll = 0;
         poll < DNS_TIMEOUT_POLLS;
         poll++) {

        net_poll();

        /*
         * Retry until ARP has resolved the DNS server.
         * Also retry periodically if no response arrives.
         */
        if ((!query_sent &&
            poll % DNS_RETRY_POLLS == 0) ||
            (query_sent &&
                poll != 0 &&
                poll % 1000000U == 0)) {

            if (udp_send(
                    dns_server_ip,
                    DNS_CLIENT_PORT,
                    DNS_SERVER_PORT,
                    packet,
                    packet_length)) {
                query_sent = 1;
            }
        }

        if (dns_finished)
            break;

        __asm__ volatile ("pause");
    }

    dns_waiting = 0;

    if (!dns_finished || !dns_success)
        return 0;

    *ip_out = dns_result;

    dns_cache_store(
        dns_active_hostname,
        dns_result,
        dns_result_ttl
    );

    return 1;
}
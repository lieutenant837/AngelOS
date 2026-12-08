
#include <stdint.h>

#include "dhcp.h"
#include "udp.h"
#include "ipv4.h"
#include "arp.h"
#include "dns.h"
#include "netdev.h"
#include "../drivers/pit.h"

#define DHCP_CLIENT_PORT 68
#define DHCP_SERVER_PORT 67

#define DHCP_PACKET_SIZE 548
#define DHCP_FIXED_SIZE  240

#define DHCP_MAGIC_COOKIE 0x63825363U

#define DHCP_DISCOVER 1
#define DHCP_OFFER    2
#define DHCP_REQUEST  3
#define DHCP_ACK      5
#define DHCP_NAK      6

#define DHCP_OPTION_PAD       0
#define DHCP_OPTION_SUBNET    1
#define DHCP_OPTION_ROUTER    3
#define DHCP_OPTION_DNS       6
#define DHCP_OPTION_REQUESTED 50
#define DHCP_OPTION_LEASE     51
#define DHCP_OPTION_MESSAGE   53
#define DHCP_OPTION_SERVER    54
#define DHCP_OPTION_T1        58
#define DHCP_OPTION_T2        59
#define DHCP_OPTION_PARAMETER 55
#define DHCP_OPTION_END       255

#define DHCP_TICKS_PER_SECOND 100ULL
#define DHCP_RETRY_SECONDS   5ULL
#define DHCP_MAX_RETRIES     5

#define DHCP_MODE_INITIAL  0
#define DHCP_MODE_RENEW    1
#define DHCP_MODE_REBIND   2

struct dhcp_options {
    uint8_t message_type;

    uint32_t subnet_mask;
    uint32_t gateway;
    uint32_t dns_server;
    uint32_t server_id;

    uint32_t lease_time;
    uint32_t renewal_time;
    uint32_t rebinding_time;

    uint8_t has_subnet;
    uint8_t has_gateway;
    uint8_t has_dns;
    uint8_t has_server;
    uint8_t has_lease;
};

static uint8_t dhcp_state;

static uint32_t dhcp_transaction_id;
static uint32_t dhcp_offered_ip;
static uint32_t dhcp_server_ip;

static uint32_t dhcp_lease_time;
static uint32_t dhcp_renewal_time;
static uint32_t dhcp_rebinding_time;
static uint32_t dhcp_dns_server;

static uint64_t dhcp_lease_start_tick;
static uint64_t dhcp_last_action_tick;

static uint8_t dhcp_retry_count;
static uint8_t dhcp_mac[6];

static uint32_t dhcp_read32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void dhcp_write16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void dhcp_write32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static int dhcp_mac_matches(const uint8_t *mac)
{
    for (uint32_t i = 0; i < 6; i++) {
        if (mac[i] != dhcp_mac[i])
            return 0;
    }

    return 1;
}

static void dhcp_copy_mac(uint8_t *destination)
{
    for (uint32_t i = 0; i < 6; i++)
        destination[i] = dhcp_mac[i];
}

static void dhcp_generate_transaction_id(void)
{
    static uint32_t counter = 0xA0610000U;

    counter += 0x1021U;

    dhcp_transaction_id = counter;

    for (uint32_t i = 0; i < 6; i++) {
        dhcp_transaction_id =
            (dhcp_transaction_id * 33U) ^ dhcp_mac[i];
    }

    if (dhcp_transaction_id == 0)
        dhcp_transaction_id = 1;
}

static int dhcp_add_option(
    uint8_t *packet,
    uint16_t *offset,
    uint8_t option,
    const uint8_t *data,
    uint8_t length
)
{
    if ((uint32_t)*offset + length + 2 >= DHCP_PACKET_SIZE)
        return 0;

    packet[(*offset)++] = option;
    packet[(*offset)++] = length;

    for (uint8_t i = 0; i < length; i++)
        packet[(*offset)++] = data[i];

    return 1;
}

static int dhcp_add_u32_option(
    uint8_t *packet,
    uint16_t *offset,
    uint8_t option,
    uint32_t value
)
{
    uint8_t data[4];

    dhcp_write32(data, value);

    return dhcp_add_option(
        packet,
        offset,
        option,
        data,
        4
    );
}

static int dhcp_send_message(uint8_t message_type, uint8_t mode)
{
    struct net_device *device = netdev_get_default();

    if (!device ||
        !device->initialized ||
        device->status != NETDEV_STATUS_UP) {
        return 0;
    }

    uint8_t packet[DHCP_PACKET_SIZE];

    for (uint32_t i = 0; i < DHCP_PACKET_SIZE; i++)
        packet[i] = 0;

    packet[0] = 1;
    packet[1] = 1;
    packet[2] = 6;

    dhcp_write32(packet + 4, dhcp_transaction_id);

    if (mode == DHCP_MODE_INITIAL ||
        mode == DHCP_MODE_REBIND) {
        dhcp_write16(packet + 10, 0x8000);
    }

    /*
     * Renewal and rebinding requests use ciaddr.
     * Initial discovery/request leaves ciaddr zero.
     */
    if (mode != DHCP_MODE_INITIAL) {
        dhcp_write32(
            packet + 12,
            ipv4_get_local_ip()
        );
    }

    dhcp_copy_mac(packet + 28);

    dhcp_write32(packet + 236, DHCP_MAGIC_COOKIE);

    uint16_t offset = DHCP_FIXED_SIZE;

    uint8_t type = message_type;

    if (!dhcp_add_option(
            packet,
            &offset,
            DHCP_OPTION_MESSAGE,
            &type,
            1)) {
        return 0;
    }

    /*
     * Only the initial DHCPREQUEST uses requested-IP
     * and server-identifier options.
     */
    if (mode == DHCP_MODE_INITIAL &&
        message_type == DHCP_REQUEST) {

        if (dhcp_offered_ip == 0 ||
            dhcp_server_ip == 0) {
            return 0;
        }

        if (!dhcp_add_u32_option(
                packet,
                &offset,
                DHCP_OPTION_REQUESTED,
                dhcp_offered_ip)) {
            return 0;
        }

        if (!dhcp_add_u32_option(
                packet,
                &offset,
                DHCP_OPTION_SERVER,
                dhcp_server_ip)) {
            return 0;
        }
    }

    static const uint8_t requested_options[] = {
        DHCP_OPTION_SUBNET,
        DHCP_OPTION_ROUTER,
        DHCP_OPTION_DNS,
        DHCP_OPTION_LEASE,
        DHCP_OPTION_SERVER,
        DHCP_OPTION_T1,
        DHCP_OPTION_T2
    };

    if (!dhcp_add_option(
            packet,
            &offset,
            DHCP_OPTION_PARAMETER,
            requested_options,
            sizeof(requested_options))) {
        return 0;
    }

    packet[offset++] = DHCP_OPTION_END;

    if (mode == DHCP_MODE_RENEW) {
        if (dhcp_server_ip == 0)
            return 0;

        return udp_send(
            dhcp_server_ip,
            DHCP_CLIENT_PORT,
            DHCP_SERVER_PORT,
            packet,
            offset
        );
    }

    uint32_t source_ip = 0;

    if (mode == DHCP_MODE_REBIND)
        source_ip = ipv4_get_local_ip();

    return udp_send_broadcast(
        source_ip,
        DHCP_CLIENT_PORT,
        DHCP_SERVER_PORT,
        packet,
        offset
    );
}

static int dhcp_parse_options(
    const uint8_t *packet,
    uint16_t length,
    struct dhcp_options *options
)
{
    if (!packet || !options || length < DHCP_FIXED_SIZE)
        return 0;

    options->message_type = 0;

    options->subnet_mask = 0;
    options->gateway = 0;
    options->dns_server = 0;
    options->server_id = 0;

    options->lease_time = 0;
    options->renewal_time = 0;
    options->rebinding_time = 0;

    options->has_subnet = 0;
    options->has_gateway = 0;
    options->has_dns = 0;
    options->has_server = 0;
    options->has_lease = 0;

    uint16_t offset = DHCP_FIXED_SIZE;

    while (offset < length) {
        uint8_t option = packet[offset++];

        if (option == DHCP_OPTION_END)
            return 1;

        if (option == DHCP_OPTION_PAD)
            continue;

        if (offset >= length)
            return 0;

        uint8_t option_length = packet[offset++];

        if ((uint32_t)offset + option_length > length)
            return 0;

        const uint8_t *data = packet + offset;

        switch (option) {
            case DHCP_OPTION_MESSAGE:
                if (option_length == 1)
                    options->message_type = data[0];
                break;

            case DHCP_OPTION_SUBNET:
                if (option_length == 4) {
                    options->subnet_mask = dhcp_read32(data);
                    options->has_subnet = 1;
                }
                break;

            case DHCP_OPTION_ROUTER:
                if (option_length >= 4) {
                    options->gateway = dhcp_read32(data);
                    options->has_gateway = 1;
                }
                break;

            case DHCP_OPTION_DNS:
                if (option_length >= 4) {
                    options->dns_server = dhcp_read32(data);
                    options->has_dns = 1;
                }
                break;

            case DHCP_OPTION_SERVER:
                if (option_length == 4) {
                    options->server_id = dhcp_read32(data);
                    options->has_server = 1;
                }
                break;

            case DHCP_OPTION_LEASE:
                if (option_length == 4) {
                    options->lease_time = dhcp_read32(data);
                    options->has_lease = 1;
                }
                break;

            case DHCP_OPTION_T1:
                if (option_length == 4)
                    options->renewal_time = dhcp_read32(data);
                break;

            case DHCP_OPTION_T2:
                if (option_length == 4)
                    options->rebinding_time = dhcp_read32(data);
                break;
        }

        offset += option_length;
    }

    return 0;
}

static void dhcp_clear_configuration(void)
{
    ipv4_set_local_ip(0);
    ipv4_set_gateway(0);
    arp_set_local_ip(0);

    dhcp_dns_server = 0;
    dhcp_lease_time = 0;
    dhcp_renewal_time = 0;
    dhcp_rebinding_time = 0;

    dhcp_lease_start_tick = 0;
}

static void dhcp_apply_configuration(
    uint32_t address,
    const struct dhcp_options *options
)
{
    if (address == 0 || !options)
        return;

    /*
     * Preserve existing settings when a renewal ACK
     * does not include optional configuration fields.
     */
    if (options->has_subnet)
        ipv4_set_subnet_mask(options->subnet_mask);

    if (options->has_gateway)
        ipv4_set_gateway(options->gateway);

    if (options->has_dns) {
        dhcp_dns_server = options->dns_server;

        if (dhcp_dns_server != 0)
            dns_set_server(dhcp_dns_server);
    }

    ipv4_set_local_ip(address);
    arp_set_local_ip(address);

    if (options->has_server)
        dhcp_server_ip = options->server_id;

    if (options->has_lease)
        dhcp_lease_time = options->lease_time;

    if (dhcp_lease_time == 0)
        dhcp_lease_time = 3600;

    dhcp_renewal_time = options->renewal_time;
    dhcp_rebinding_time = options->rebinding_time;

    /*
     * Default T1 = 50% of lease.
     * Default T2 = 87.5% of lease.
     */
    if (dhcp_renewal_time == 0 ||
        dhcp_renewal_time >= dhcp_lease_time) {
        dhcp_renewal_time = dhcp_lease_time / 2;
    }

    if (dhcp_rebinding_time == 0 ||
        dhcp_rebinding_time >= dhcp_lease_time ||
        dhcp_rebinding_time <= dhcp_renewal_time) {
        dhcp_rebinding_time =
            (dhcp_lease_time / 8) * 7;
    }

    if (dhcp_rebinding_time <= dhcp_renewal_time)
        dhcp_rebinding_time = dhcp_lease_time - 1;

    dhcp_lease_start_tick = pit_get_ticks();
    dhcp_last_action_tick = dhcp_lease_start_tick;

    dhcp_state = DHCP_STATE_BOUND;
    dhcp_retry_count = 0;
}

static void dhcp_receive_handler(
    uint32_t source_ip,
    uint16_t source_port,
    uint16_t destination_port,
    const uint8_t *payload,
    uint16_t length
)
{
    (void)source_ip;

    if (source_port != DHCP_SERVER_PORT ||
        destination_port != DHCP_CLIENT_PORT ||
        payload == 0 ||
        length < DHCP_FIXED_SIZE) {
        return;
    }

    if (payload[0] != 2 ||
        payload[1] != 1 ||
        payload[2] != 6) {
        return;
    }

    if (dhcp_read32(payload + 4) != dhcp_transaction_id)
        return;

    if (!dhcp_mac_matches(payload + 28))
        return;

    if (dhcp_read32(payload + 236) != DHCP_MAGIC_COOKIE)
        return;

    struct dhcp_options options;

    if (!dhcp_parse_options(payload, length, &options))
        return;

    uint32_t offered_address = dhcp_read32(payload + 16);

    if (options.message_type == DHCP_OFFER &&
        dhcp_state == DHCP_STATE_DISCOVER) {

        if (offered_address == 0 ||
            !options.has_server ||
            options.server_id == 0) {
            return;
        }

        dhcp_offered_ip = offered_address;
        dhcp_server_ip = options.server_id;

        if (!dhcp_send_message(
                DHCP_REQUEST,
                DHCP_MODE_INITIAL)) {
            return;
        }

        dhcp_state = DHCP_STATE_REQUEST;
        dhcp_retry_count = 0;
        dhcp_last_action_tick = pit_get_ticks();

        return;
    }

    if (options.message_type == DHCP_ACK &&
        (dhcp_state == DHCP_STATE_REQUEST ||
         dhcp_state == DHCP_STATE_RENEWING ||
         dhcp_state == DHCP_STATE_REBINDING)) {

        uint32_t address = offered_address;

        if (address == 0)
            address = ipv4_get_local_ip();

        if (address == 0)
            address = dhcp_offered_ip;

        if (address == 0)
            return;

        dhcp_apply_configuration(address, &options);

        return;
    }

    if (options.message_type == DHCP_NAK &&
        (dhcp_state == DHCP_STATE_REQUEST ||
         dhcp_state == DHCP_STATE_RENEWING ||
         dhcp_state == DHCP_STATE_REBINDING)) {

        dhcp_clear_configuration();

        dhcp_offered_ip = 0;
        dhcp_server_ip = 0;

        dhcp_state = DHCP_STATE_FAILED;
        dhcp_retry_count = 0;
        dhcp_last_action_tick = pit_get_ticks();
    }
}

void dhcp_init(void)
{
    dhcp_state = DHCP_STATE_OFF;

    dhcp_transaction_id = 0;
    dhcp_offered_ip = 0;
    dhcp_server_ip = 0;

    dhcp_lease_time = 0;
    dhcp_renewal_time = 0;
    dhcp_rebinding_time = 0;
    dhcp_dns_server = 0;

    dhcp_lease_start_tick = 0;
    dhcp_last_action_tick = 0;

    dhcp_retry_count = 0;

    struct net_device *device = netdev_get_default();

    if (device) {
        for (uint32_t i = 0; i < 6; i++)
            dhcp_mac[i] = device->mac_address[i];
    } else {
        for (uint32_t i = 0; i < 6; i++)
            dhcp_mac[i] = 0;
    }

    udp_register_receive_handler(
        DHCP_CLIENT_PORT,
        dhcp_receive_handler
    );
}

int dhcp_start(void)
{
    struct net_device *device = netdev_get_default();

    if (!device ||
        !device->initialized ||
        device->status != NETDEV_STATUS_UP) {
        dhcp_state = DHCP_STATE_FAILED;
        dhcp_last_action_tick = pit_get_ticks();
        return 0;
    }

    for (uint32_t i = 0; i < 6; i++)
        dhcp_mac[i] = device->mac_address[i];

    dhcp_generate_transaction_id();

    dhcp_offered_ip = 0;
    dhcp_server_ip = 0;

    dhcp_lease_time = 0;
    dhcp_renewal_time = 0;
    dhcp_rebinding_time = 0;

    dhcp_retry_count = 0;

    dhcp_state = DHCP_STATE_DISCOVER;

    dhcp_last_action_tick = pit_get_ticks();

    if (!dhcp_send_message(
            DHCP_DISCOVER,
            DHCP_MODE_INITIAL)) {
        dhcp_state = DHCP_STATE_FAILED;
        return 0;
    }

    return 1;
}

void dhcp_poll(void)
{
    uint64_t now = pit_get_ticks();

    struct net_device *device = netdev_get_default();

    if (!device ||
        !device->initialized ||
        device->status != NETDEV_STATUS_UP) {

        if (dhcp_state == DHCP_STATE_BOUND ||
            dhcp_state == DHCP_STATE_RENEWING ||
            dhcp_state == DHCP_STATE_REBINDING) {
            dhcp_clear_configuration();
        }

        dhcp_state = DHCP_STATE_FAILED;
        dhcp_last_action_tick = now;

        return;
    }

    uint64_t retry_ticks =
        DHCP_RETRY_SECONDS * DHCP_TICKS_PER_SECOND;

    /*
     * Retry discovery after failure.
     */
    if (dhcp_state == DHCP_STATE_FAILED) {
        if (now - dhcp_last_action_tick >= retry_ticks)
            dhcp_start();

        return;
    }

    /*
     * Initial DHCP discovery/request retries.
     */
    if (dhcp_state == DHCP_STATE_DISCOVER ||
        dhcp_state == DHCP_STATE_REQUEST) {

        if (now - dhcp_last_action_tick < retry_ticks)
            return;

        dhcp_last_action_tick = now;

        if (dhcp_retry_count >= DHCP_MAX_RETRIES) {
            dhcp_state = DHCP_STATE_FAILED;
            dhcp_retry_count = 0;
            return;
        }

        dhcp_retry_count++;

        if (dhcp_state == DHCP_STATE_DISCOVER) {
            dhcp_send_message(
                DHCP_DISCOVER,
                DHCP_MODE_INITIAL
            );
        } else {
            dhcp_send_message(
                DHCP_REQUEST,
                DHCP_MODE_INITIAL
            );
        }

        return;
    }

    if (dhcp_state != DHCP_STATE_BOUND &&
        dhcp_state != DHCP_STATE_RENEWING &&
        dhcp_state != DHCP_STATE_REBINDING) {
        return;
    }

    uint64_t elapsed_ticks =
        now - dhcp_lease_start_tick;

    uint64_t elapsed_seconds =
        elapsed_ticks / DHCP_TICKS_PER_SECOND;

    /*
     * Lease expired: discard the old configuration
     * and begin automatic DHCP recovery.
     */
    if (elapsed_seconds >= dhcp_lease_time) {
        dhcp_clear_configuration();

        dhcp_offered_ip = 0;
        dhcp_server_ip = 0;

        dhcp_state = DHCP_STATE_FAILED;
        dhcp_retry_count = 0;
        dhcp_last_action_tick = now;

        return;
    }

    /*
     * T2: switch from unicast renewal to broadcast
     * rebinding when the original server has not replied.
     */
    if (dhcp_state != DHCP_STATE_REBINDING &&
        elapsed_seconds >= dhcp_rebinding_time) {

        dhcp_state = DHCP_STATE_REBINDING;
        dhcp_retry_count = 0;
        dhcp_last_action_tick = 0;
    }

    /*
     * T1: begin unicast renewal with the original server.
     */
    if (dhcp_state == DHCP_STATE_BOUND &&
        elapsed_seconds >= dhcp_renewal_time) {

        dhcp_generate_transaction_id();

        dhcp_state = DHCP_STATE_RENEWING;
        dhcp_retry_count = 0;
        dhcp_last_action_tick = 0;
    }

    /*
     * Send/retry renewal or rebinding requests.
     */
    if (dhcp_state == DHCP_STATE_RENEWING ||
        dhcp_state == DHCP_STATE_REBINDING) {

        if (dhcp_last_action_tick != 0 &&
            now - dhcp_last_action_tick < retry_ticks) {
            return;
        }

        dhcp_last_action_tick = now;

        if (dhcp_state == DHCP_STATE_RENEWING) {
            dhcp_send_message(
                DHCP_REQUEST,
                DHCP_MODE_RENEW
            );
        } else {
            dhcp_send_message(
                DHCP_REQUEST,
                DHCP_MODE_REBIND
            );
        }

        if (dhcp_retry_count < 255)
            dhcp_retry_count++;
    }
}

uint8_t dhcp_get_state(void)
{
    return dhcp_state;
}

int dhcp_is_configured(void)
{
    return dhcp_state == DHCP_STATE_BOUND ||
           dhcp_state == DHCP_STATE_RENEWING ||
           dhcp_state == DHCP_STATE_REBINDING;
}

uint32_t dhcp_get_lease_time(void)
{
    return dhcp_lease_time;
}

uint32_t dhcp_get_server_ip(void)
{
    return dhcp_server_ip;
}

uint32_t dhcp_get_dns_server(void)
{
    return dhcp_dns_server;
}

uint32_t dhcp_get_renewal_time(void)
{
    return dhcp_renewal_time;
}

uint32_t dhcp_get_rebinding_time(void)
{
    return dhcp_rebinding_time;
}
uint32_t dhcp_get_remaining_lease_time(void)
{
    if (!dhcp_is_configured() || dhcp_lease_time == 0)
        return 0;

    uint64_t now = pit_get_ticks();
    uint64_t elapsed =
        (now - dhcp_lease_start_tick) / DHCP_TICKS_PER_SECOND;

    if (elapsed >= dhcp_lease_time)
        return 0;

    return dhcp_lease_time - (uint32_t)elapsed;
}
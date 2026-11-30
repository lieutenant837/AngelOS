#include <stdint.h>

#include "ethernet.h"
#include "arp.h"

#include "../drivers/rtl8139.h"

#define ETH_HEADER_SIZE 14
#define ETH_MAX_FRAME   1518
#define ETH_POLL_LIMIT  16

static uint8_t ethernet_initialized;

static uint32_t ethernet_rx_count;
static uint32_t ethernet_tx_count;

static void ethernet_copy(
    uint8_t *destination,
    const uint8_t *source,
    uint32_t length
)
{
    for (uint32_t i = 0; i < length; i++)
        destination[i] = source[i];
}

int ethernet_init(void)
{
    if (!rtl8139_is_initialized())
        return 0;

    ethernet_initialized = 1;

    ethernet_rx_count = 0;
    ethernet_tx_count = 0;

    return 1;
}

int ethernet_transmit(
    const uint8_t *destination,
    uint16_t type,
    const uint8_t *payload,
    uint16_t length
)
{
    if (!ethernet_initialized ||
        destination == 0 ||
        (payload == 0 && length != 0)) {
        return 0;
    }

    if ((uint32_t)length + ETH_HEADER_SIZE > ETH_MAX_FRAME)
        return 0;

    uint8_t frame[ETH_MAX_FRAME];

    const uint8_t *mac = rtl8139_get_mac_address();

    ethernet_copy(frame, destination, 6);
    ethernet_copy(frame + 6, mac, 6);

    frame[12] = (uint8_t)(type >> 8);
    frame[13] = (uint8_t)(type & 0xFF);

    for (uint16_t i = 0; i < length; i++)
        frame[ETH_HEADER_SIZE + i] = payload[i];

    if (!rtl8139_transmit(
        frame,
        (uint16_t)(ETH_HEADER_SIZE + length)
    )) {
        return 0;
    }

    ethernet_tx_count++;

    return 1;
}

void ethernet_poll(void)
{
    if (!ethernet_initialized)
        return;

    uint8_t frame[ETH_MAX_FRAME];

    for (uint32_t packet = 0;
         packet < ETH_POLL_LIMIT;
         packet++) {

        int length = rtl8139_receive(
            frame,
            sizeof(frame)
        );

        if (length <= 0)
            break;

        if (length < ETH_HEADER_SIZE)
            continue;

        ethernet_rx_count++;

        uint16_t type =
            ((uint16_t)frame[12] << 8) |
            frame[13];

        const uint8_t *destination = frame;
        const uint8_t *source = frame + 6;
        const uint8_t *payload = frame + ETH_HEADER_SIZE;

        uint16_t payload_length =
            (uint16_t)(length - ETH_HEADER_SIZE);

        (void)destination;

        if (type == ETH_TYPE_ARP) {
            arp_receive(
                payload,
                payload_length,
                source
            );
        }
    }
}

uint32_t ethernet_get_rx_count(void)
{
    return ethernet_rx_count;
}

uint32_t ethernet_get_tx_count(void)
{
    return ethernet_tx_count;
}
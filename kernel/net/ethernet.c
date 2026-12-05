#include <stdint.h>

#include "ethernet.h"
#include "netdev.h"
#include "arp.h"
#include "ipv4.h"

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
    if (!netdev_init())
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
        !destination ||
        (!payload && length != 0)) {
        return 0;
    }

    if ((uint32_t)length + ETH_HEADER_SIZE > ETH_MAX_FRAME)
        return 0;

    struct net_device *device = netdev_get_default();

    if (!device ||
        device->status != NETDEV_STATUS_UP ||
        !device->transmit) {
        return 0;
    }

    uint8_t frame[ETH_MAX_FRAME];

    ethernet_copy(frame, destination, 6);

    ethernet_copy(
        frame + 6,
        device->mac_address,
        6
    );

    frame[12] = (uint8_t)(type >> 8);
    frame[13] = (uint8_t)(type & 0xFF);

    for (uint16_t i = 0; i < length; i++)
        frame[ETH_HEADER_SIZE + i] = payload[i];

    if (!device->transmit(
        device->context,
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

    uint32_t device_count = netdev_get_count();

    for (uint32_t device_index = 0;
         device_index < device_count;
         device_index++) {

        struct net_device *device =
            netdev_get_device(device_index);

        if (!device ||
            device->status != NETDEV_STATUS_UP ||
            !device->receive) {
            continue;
        }

        for (uint32_t packet = 0;
             packet < ETH_POLL_LIMIT;
             packet++) {

            int length = device->receive(
                device->context,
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

            const uint8_t *source = frame + 6;
            const uint8_t *payload = frame + ETH_HEADER_SIZE;

            uint16_t payload_length =
                (uint16_t)(length - ETH_HEADER_SIZE);

            if (type == ETH_TYPE_ARP) {
                arp_receive(
                    payload,
                    payload_length,
                    source
                );
            }
            else if (type == ETH_TYPE_IPV4) {
                ipv4_receive(
                    payload,
                    payload_length
                );
            }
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
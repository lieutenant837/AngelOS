#include "netdev.h"

#include <stddef.h>

#include "../drivers/rtl8139.h"
#include "../drivers/e1000.h"

static struct net_device devices[NETDEV_MAX_DEVICES];

static uint32_t device_count;
static int default_device = -1;
static int netdev_initialized;

static void copy_string(char *dst, const char *src, uint32_t capacity)
{
    if (!dst || !src || capacity == 0)
        return;

    uint32_t i = 0;

    while (i + 1 < capacity && src[i]) {
        dst[i] = src[i];
        i++;
    }

    dst[i] = '\0';
}

/* RTL8139 adapters */

static int rtl8139_transmit_adapter(
    void *context,
    const uint8_t *buffer,
    uint16_t length
)
{
    (void)context;
    return rtl8139_transmit(buffer, length);
}

static int rtl8139_receive_adapter(
    void *context,
    uint8_t *buffer,
    uint16_t capacity
)
{
    (void)context;
    return rtl8139_receive(buffer, capacity);
}

/* Intel E1000 adapters */

static int e1000_transmit_adapter(
    void *context,
    const uint8_t *buffer,
    uint16_t length
)
{
    (void)context;
    return e1000_transmit(buffer, length);
}

static int e1000_receive_adapter(
    void *context,
    uint8_t *buffer,
    uint16_t capacity
)
{
    (void)context;
    return e1000_receive(buffer, capacity);
}

int netdev_register(
    const char *name,
    const uint8_t *mac_address,
    void *context,
    netdev_transmit_fn transmit,
    netdev_receive_fn receive
)
{
    if (!name || !mac_address || !transmit || !receive)
        return -1;

    if (device_count >= NETDEV_MAX_DEVICES)
        return -1;

    struct net_device *device = &devices[device_count];

    copy_string(device->name, name, NETDEV_NAME_LENGTH);

    for (uint32_t i = 0; i < NETDEV_MAC_LENGTH; i++)
        device->mac_address[i] = mac_address[i];

    device->context = context;
    device->transmit = transmit;
    device->receive = receive;

    device->status = NETDEV_STATUS_UP;
    device->initialized = 1;
    device->active = 1;

    if (default_device < 0)
        default_device = (int)device_count;

    device_count++;

    return 0;
}

int netdev_init(void)
{
    if (netdev_initialized)
        return device_count > 0;

    netdev_initialized = 1;

    int initialized_count = 0;

    /* Register RTL8139 if available. */
    if (rtl8139_is_initialized()) {
        const uint8_t *mac = rtl8139_get_mac_address();

        if (mac &&
            netdev_register(
                "rtl8139",
                mac,
                NULL,
                rtl8139_transmit_adapter,
                rtl8139_receive_adapter
            ) == 0) {
            initialized_count++;
        }
    }

    /* Register Intel E1000 if available. */
    if (e1000_is_initialized()) {
        uint8_t mac[6];

        e1000_get_mac_address(mac);

        if (netdev_register(
                "e1000",
                mac,
                NULL,
                e1000_transmit_adapter,
                e1000_receive_adapter
            ) == 0) {
            initialized_count++;
        }
    }

    return initialized_count > 0;
}

uint32_t netdev_get_count(void)
{
    return device_count;
}

struct net_device *netdev_get_device(uint32_t index)
{
    if (index >= device_count)
        return NULL;

    return &devices[index];
}

struct net_device *netdev_get_default(void)
{
    if (default_device < 0 ||
        (uint32_t)default_device >= device_count)
        return NULL;

    return &devices[default_device];
}

int netdev_set_default(uint32_t index)
{
    if (index >= device_count)
        return -1;

    if (!devices[index].initialized ||
        !devices[index].active ||
        devices[index].status != NETDEV_STATUS_UP)
        return -1;

    default_device = (int)index;
    return 0;
}

int netdev_transmit(const uint8_t *buffer, uint16_t length)
{
    if (!buffer || length == 0)
        return -1;

    struct net_device *device = netdev_get_default();

    if (!device || !device->transmit ||
        device->status != NETDEV_STATUS_UP)
        return -1;

    return device->transmit(device->context, buffer, length);
}

int netdev_receive(uint8_t *buffer, uint16_t capacity)
{
    if (!buffer || capacity == 0)
        return -1;

    struct net_device *device = netdev_get_default();

    if (!device || !device->receive ||
        device->status != NETDEV_STATUS_UP)
        return -1;

    return device->receive(device->context, buffer, capacity);
}
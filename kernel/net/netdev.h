#ifndef ANGEL_NETDEV_H
#define ANGEL_NETDEV_H

#include <stdint.h>

#define NETDEV_MAX_DEVICES 8
#define NETDEV_NAME_LENGTH 32
#define NETDEV_MAC_LENGTH 6
#define NETDEV_MAX_PACKET_SIZE 1518

#define NETDEV_STATUS_DOWN 0
#define NETDEV_STATUS_UP   1

typedef int (*netdev_transmit_fn)(
    void *context,
    const uint8_t *buffer,
    uint16_t length
);

typedef int (*netdev_receive_fn)(
    void *context,
    uint8_t *buffer,
    uint16_t capacity
);

struct net_device {
    char name[NETDEV_NAME_LENGTH];
    uint8_t mac_address[NETDEV_MAC_LENGTH];

    uint8_t status;
    void *context;

    netdev_transmit_fn transmit;
    netdev_receive_fn receive;

    uint8_t initialized;
    uint8_t active;
};

int netdev_init(void);

int netdev_register(
    const char *name,
    const uint8_t *mac_address,
    void *context,
    netdev_transmit_fn transmit,
    netdev_receive_fn receive
);

uint32_t netdev_get_count(void);

struct net_device *netdev_get_device(uint32_t index);

struct net_device *netdev_get_default(void);

int netdev_set_default(uint32_t index);

int netdev_transmit(
    const uint8_t *buffer,
    uint16_t length
);

int netdev_receive(
    uint8_t *buffer,
    uint16_t capacity
);

#endif
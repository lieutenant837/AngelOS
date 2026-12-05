#ifndef ANGEL_NET_DRIVER_MANAGER_H
#define ANGEL_NET_DRIVER_MANAGER_H
#include <stdint.h>
#include "../drivers/pci.h"
#define NET_DRIVER_STATUS_DETECTED    0
#define NET_DRIVER_STATUS_SUPPORTED   1
#define NET_DRIVER_STATUS_INITIALIZED 2
#define NET_DRIVER_STATUS_FAILED      3
struct net_driver_device {
    const struct pci_device *pci;
    const char *driver_name;
    uint8_t status;
};
int net_driver_manager_init(void);
uint32_t net_driver_manager_get_device_count(void);
const struct net_driver_device *
net_driver_manager_get_device(uint32_t index);
const struct net_driver_device *
net_driver_manager_find(const struct pci_device *pci);
const char *net_driver_manager_status(uint8_t status);
uint32_t net_driver_manager_get_driver_count(void);
const char *net_driver_manager_get_driver_name(uint32_t index);
uint16_t net_driver_manager_get_driver_vendor_id(uint32_t index);
uint16_t net_driver_manager_get_driver_device_id(uint32_t index);
#endif
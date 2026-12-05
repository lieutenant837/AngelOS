#ifndef ANGEL_NET_DISCOVERY_H
#define ANGEL_NET_DISCOVERY_H

#include <stdint.h>

#include "../drivers/pci.h"

#define NET_DISCOVERY_MAX_DEVICES PCI_MAX_DEVICES

struct net_discovered_device {
    const struct pci_device *pci;

    const char *vendor_name;
    const char *device_name;
    const char *device_type;

    const char *driver_name;
    const char *driver_status;
};

uint32_t net_discovery_scan(void);

uint32_t net_discovery_get_count(void);

const struct net_discovered_device *
net_discovery_get_device(uint32_t index);

#endif
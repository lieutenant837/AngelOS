#include "driver_manager.h"

#include "../drivers/rtl8139.h"
#include "../drivers/e1000.h"

#define NET_DRIVER_MAX_DEVICES PCI_MAX_DEVICES

typedef int (*net_driver_init_fn)(const struct pci_device *);

struct net_driver_definition {
    const char *name;
    uint16_t vendor_id;
    uint16_t device_id;
    net_driver_init_fn initialize;
};

static int rtl8139_init_adapter(const struct pci_device *pci)
{
    (void)pci;
    return rtl8139_init();
}

static const struct net_driver_definition drivers[] = {
    {
        "rtl8139",
        0x10EC,
        0x8139,
        rtl8139_init_adapter
    },
    {
        "e1000",
        0x8086,
        0x100E,
        e1000_init
    }
};

#define NET_DRIVER_COUNT \
    (sizeof(drivers) / sizeof(drivers[0]))

static struct net_driver_device devices[NET_DRIVER_MAX_DEVICES];

static uint32_t device_count;
static uint32_t initialized_count;

static int driver_was_initialized[NET_DRIVER_COUNT];

int net_driver_manager_init(void)
{
    device_count = 0;
    initialized_count = 0;

    for (uint32_t i = 0; i < NET_DRIVER_COUNT; i++)
        driver_was_initialized[i] = 0;

    uint32_t pci_count = pci_get_device_count();

    for (uint32_t i = 0; i < pci_count; i++) {
        const struct pci_device *pci = pci_get_device(i);

        if (!pci || pci->class_code != 0x02)
            continue;

        if (device_count >= NET_DRIVER_MAX_DEVICES)
            break;

        struct net_driver_device *device =
            &devices[device_count++];

        device->pci = pci;
        device->driver_name = 0;
        device->status = NET_DRIVER_STATUS_DETECTED;

        for (uint32_t d = 0; d < NET_DRIVER_COUNT; d++) {
            const struct net_driver_definition *driver =
                &drivers[d];

            if (pci->vendor_id != driver->vendor_id ||
                pci->device_id != driver->device_id)
                continue;

            device->driver_name = driver->name;
            device->status = NET_DRIVER_STATUS_SUPPORTED;

            /*
             * The current RTL8139 implementation manages
             * one controller instance.
             */
            if (driver_was_initialized[d])
                break;

            if (driver->initialize(pci)) {
                device->status =
                    NET_DRIVER_STATUS_INITIALIZED;

                driver_was_initialized[d] = 1;
                initialized_count++;
            } else {
                device->status =
                    NET_DRIVER_STATUS_FAILED;
            }

            break;
        }
    }

    return (int)initialized_count;
}

uint32_t net_driver_manager_get_device_count(void)
{
    return device_count;
}

const struct net_driver_device *
net_driver_manager_get_device(uint32_t index)
{
    if (index >= device_count)
        return 0;

    return &devices[index];
}

const struct net_driver_device *
net_driver_manager_find(const struct pci_device *pci)
{
    if (!pci)
        return 0;

    for (uint32_t i = 0; i < device_count; i++) {
        if (devices[i].pci == pci)
            return &devices[i];
    }

    return 0;
}

const char *net_driver_manager_status(uint8_t status)
{
    switch (status) {
        case NET_DRIVER_STATUS_DETECTED:
            return "DETECTED";

        case NET_DRIVER_STATUS_SUPPORTED:
            return "SUPPORTED";

        case NET_DRIVER_STATUS_INITIALIZED:
            return "INITIALIZED";

        case NET_DRIVER_STATUS_FAILED:
            return "FAILED";

        default:
            return "UNKNOWN";
    }
}

uint32_t net_driver_manager_get_driver_count(void)
{
    return NET_DRIVER_COUNT;
}

const char *net_driver_manager_get_driver_name(uint32_t index)
{
    if (index >= NET_DRIVER_COUNT)
        return 0;

    return drivers[index].name;
}
uint16_t net_driver_manager_get_driver_vendor_id(uint32_t index)
{
    if (index >= NET_DRIVER_COUNT)
        return 0;

    return drivers[index].vendor_id;
}

uint16_t net_driver_manager_get_driver_device_id(uint32_t index)
{
    if (index >= NET_DRIVER_COUNT)
        return 0;

    return drivers[index].device_id;
}
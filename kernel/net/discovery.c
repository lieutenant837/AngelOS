
#include <stdint.h>

#include "discovery.h"
#include "driver_manager.h"

static struct net_discovered_device
discovered_devices[NET_DISCOVERY_MAX_DEVICES];

static uint32_t discovered_count = 0;

/* -------------------------------------------------- */
/* NETWORK VENDOR IDENTIFICATION                      */
/* -------------------------------------------------- */

static const char *net_vendor_name(uint16_t vendor)
{
    switch (vendor) {
        case 0x10EC:
            return "Realtek";

        case 0x8086:
            return "Intel";

        case 0x14E4:
            return "Broadcom";

        case 0x168C:
            return "Qualcomm Atheros";

        case 0x1969:
            return "Qualcomm";

        case 0x11AB:
            return "Marvell";

        case 0x1AF4:
            return "VirtIO";

        case 0x15AD:
            return "VMware";

        case 0x1B36:
            return "QEMU";

        default:
            return "Unknown Vendor";
    }
}

/* -------------------------------------------------- */
/* NETWORK DEVICE IDENTIFICATION                      */
/* -------------------------------------------------- */

static const char *net_device_name(
    uint16_t vendor,
    uint16_t device
)
{
    if (vendor == 0x10EC && device == 0x8139)
        return "RTL8139 Fast Ethernet";

    if (vendor == 0x8086 && device == 0x100E)
        return "Intel 82540EM Gigabit Ethernet";

    if (vendor == 0x8086 && device == 0x10D3)
        return "Intel 82574L Gigabit Ethernet";

    if (vendor == 0x1AF4)
        return "VirtIO Network Controller";

    return "Unknown Network Controller";
}

/* -------------------------------------------------- */
/* NETWORK DEVICE TYPE                                */
/* -------------------------------------------------- */

static const char *net_device_type(uint8_t subclass)
{
    switch (subclass) {
        case 0x00:
            return "Ethernet";

        case 0x01:
            return "Token Ring";

        case 0x02:
            return "FDDI";

        case 0x03:
            return "ATM";

        case 0x04:
            return "ISDN";

        case 0x05:
            return "WorldFIP";

        case 0x06:
            return "PICMG";

        case 0x80:
            return "Other Network Controller";

        default:
            return "Unknown Network Type";
    }
}

/* -------------------------------------------------- */
/* DRIVER IDENTIFICATION                              */
/* -------------------------------------------------- */

static void net_identify_driver(
    const struct pci_device *pci,
    struct net_discovered_device *result
)
{
    result->driver_name = 0;
    result->driver_status = "UNSUPPORTED";

    const struct net_driver_device *driver =
        net_driver_manager_find(pci);

    if (!driver)
        return;

    result->driver_name = driver->driver_name;

    if (!driver->driver_name)
        return;

    result->driver_status =
        net_driver_manager_status(driver->status);
}

/* -------------------------------------------------- */
/* NETWORK HARDWARE DISCOVERY                         */
/* -------------------------------------------------- */

uint32_t net_discovery_scan(void)
{
    discovered_count = 0;

    uint32_t pci_count = pci_get_device_count();

    for (uint32_t i = 0; i < pci_count; i++) {
        const struct pci_device *pci =
            pci_get_device(i);

        if (!pci)
            continue;

        /*
         * PCI class 0x02 identifies
         * network controllers.
         */
        if (pci->class_code != 0x02)
            continue;

        if (discovered_count >= NET_DISCOVERY_MAX_DEVICES)
            break;

        struct net_discovered_device *result =
            &discovered_devices[discovered_count];

        result->pci = pci;

        result->vendor_name =
            net_vendor_name(pci->vendor_id);

        result->device_name =
            net_device_name(
                pci->vendor_id,
                pci->device_id
            );

        result->device_type =
            net_device_type(pci->subclass);

        net_identify_driver(pci, result);

        discovered_count++;
    }

    return discovered_count;
}

/* -------------------------------------------------- */
/* DISCOVERY ACCESSORS                                */
/* -------------------------------------------------- */

uint32_t net_discovery_get_count(void)
{
    return discovered_count;
}

const struct net_discovered_device *
net_discovery_get_device(uint32_t index)
{
    if (index >= discovered_count)
        return 0;

    return &discovered_devices[index];
}

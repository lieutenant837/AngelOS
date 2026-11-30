#include <stdint.h>

#include "pci.h"

/*
 * AngelOS PCI Driver
 * HaloRoot
 *
 * PCI Configuration Mechanism #1
 *
 * Address port: 0xCF8
 * Data port:    0xCFC
 *
 * This driver currently enumerates PCI devices.
 * It does not modify device configuration registers,
 * enable bus mastering, or resize BARs.
 */

#define PCI_CONFIG_ADDRESS 0xCF8
#define PCI_CONFIG_DATA    0xCFC

#define PCI_VENDOR_INVALID 0xFFFF

static struct pci_device devices[PCI_MAX_DEVICES];

static uint32_t device_count = 0;


/* =========================================
   PORT I/O
   ========================================= */

static inline void pci_outl(uint16_t port, uint32_t value)
{
    __asm__ volatile (
        "outl %0, %1"
        :
        : "a"(value), "Nd"(port)
    );
}

static inline uint32_t pci_inl(uint16_t port)
{
    uint32_t value;

    __asm__ volatile (
        "inl %1, %0"
        : "=a"(value)
        : "Nd"(port)
    );

    return value;
}


/* =========================================
   PCI CONFIGURATION ACCESS
   ========================================= */

static uint32_t pci_config_read32(
    uint8_t bus,
    uint8_t device,
    uint8_t function,
    uint8_t offset
)
{
    uint32_t address =
        0x80000000U |
        ((uint32_t)bus << 16) |
        ((uint32_t)device << 11) |
        ((uint32_t)function << 8) |
        ((uint32_t)offset & 0xFCU);

    pci_outl(PCI_CONFIG_ADDRESS, address);

    return pci_inl(PCI_CONFIG_DATA);
}


static uint16_t pci_config_read16(
    uint8_t bus,
    uint8_t device,
    uint8_t function,
    uint8_t offset
)
{
    uint32_t value = pci_config_read32(
        bus,
        device,
        function,
        offset
    );

    return (uint16_t)(
        value >> ((offset & 2U) * 8U)
    );
}



static void pci_config_write32(
    uint8_t bus,
    uint8_t device,
    uint8_t function,
    uint8_t offset,
    uint32_t value
)
{
    uint32_t address =
        0x80000000U |
        ((uint32_t)bus << 16) |
        ((uint32_t)device << 11) |
        ((uint32_t)function << 8) |
        ((uint32_t)offset & 0xFCU);

    pci_outl(PCI_CONFIG_ADDRESS, address);
    pci_outl(PCI_CONFIG_DATA, value);
}

static void pci_config_write16(
    uint8_t bus,
    uint8_t device,
    uint8_t function,
    uint8_t offset,
    uint16_t value
)
{
    uint32_t old_value = pci_config_read32(
        bus, device, function, offset
    );

    uint32_t shift = (offset & 2U) * 8U;
    uint32_t mask = 0xFFFFU << shift;

    uint32_t new_value =
        (old_value & ~mask) |
        ((uint32_t)value << shift);

    pci_config_write32(
        bus, device, function, offset, new_value
    );
}


/* =========================================
   READ PCI DEVICE
   ========================================= */

static void pci_read_device(
    uint8_t bus,
    uint8_t device,
    uint8_t function,
    struct pci_device *result
)
{
    uint32_t identity = pci_config_read32(
        bus,
        device,
        function,
        0x00
    );

    result->bus = bus;
    result->device = device;
    result->function = function;

    result->vendor_id =
        (uint16_t)(identity & 0xFFFFU);

    result->device_id =
        (uint16_t)(identity >> 16);


    /* Class information */

    uint32_t class_register = pci_config_read32(
        bus,
        device,
        function,
        0x08
    );

    result->revision_id =
        (uint8_t)(class_register & 0xFFU);

    result->programming_interface =
        (uint8_t)((class_register >> 8) & 0xFFU);

    result->subclass =
        (uint8_t)((class_register >> 16) & 0xFFU);

    result->class_code =
        (uint8_t)((class_register >> 24) & 0xFFU);


    /* Header type */

    uint32_t header_register = pci_config_read32(
        bus,
        device,
        function,
        0x0C
    );

    result->header_type =
        (uint8_t)((header_register >> 16) & 0xFFU);


    /* Determine BAR count */

    uint32_t bar_count = 0;

    switch (result->header_type & 0x7FU) {

        case 0x00:
            bar_count = 6;
            break;

        case 0x01:
            bar_count = 2;
            break;

        case 0x02:
            bar_count = 1;
            break;

        default:
            bar_count = 0;
            break;
    }


    /* Read available BAR registers */

    for (uint32_t i = 0; i < bar_count; i++) {

        result->bars[i] = pci_config_read32(
            bus,
            device,
            function,
            (uint8_t)(0x10 + i * 4)
        );
    }

    /* Initialize unused BAR entries */

    for (uint32_t i = bar_count; i < 6; i++) {
        result->bars[i] = 0;
    }
}


/* =========================================
   PCI ENUMERATION
   ========================================= */

int pci_init(void)
{
    device_count = 0;

    for (uint32_t bus = 0; bus < 256; bus++) {

        for (uint32_t slot = 0; slot < 32; slot++) {

            uint16_t vendor = pci_config_read16(
                (uint8_t)bus,
                (uint8_t)slot,
                0,
                0x00
            );

            if (vendor == PCI_VENDOR_INVALID) {
                continue;
            }


            /* Check multifunction devices */

            uint8_t header_type = (uint8_t)(
                (pci_config_read32(
                    (uint8_t)bus,
                    (uint8_t)slot,
                    0,
                    0x0C
                ) >> 16) & 0xFFU
            );

            uint32_t function_count =
                (header_type & 0x80U) ? 8U : 1U;


            for (uint32_t function = 0;
                 function < function_count;
                 function++) {

                uint16_t function_vendor = pci_config_read16(
                    (uint8_t)bus,
                    (uint8_t)slot,
                    (uint8_t)function,
                    0x00
                );

                if (function_vendor == PCI_VENDOR_INVALID) {
                    continue;
                }


                if (device_count >= PCI_MAX_DEVICES) {
                    return (int)device_count;
                }


                pci_read_device(
                    (uint8_t)bus,
                    (uint8_t)slot,
                    (uint8_t)function,
                    &devices[device_count]
                );

                device_count++;
            }
        }
    }

    return (int)device_count;
}


/* =========================================
   PUBLIC API
   ========================================= */

uint32_t pci_get_device_count(void)
{
    return device_count;
}


const struct pci_device *pci_get_device(uint32_t index)
{
    if (index >= device_count) {
        return 0;
    }

    return &devices[index];
}


uint32_t pci_read_config32(
    const struct pci_device *device,
    uint8_t offset
)
{
    if (!device)
        return 0xFFFFFFFFU;

    return pci_config_read32(
        device->bus,
        device->device,
        device->function,
        offset
    );
}

uint16_t pci_read_config16(
    const struct pci_device *device,
    uint8_t offset
)
{
    if (!device)
        return 0xFFFFU;

    return pci_config_read16(
        device->bus,
        device->device,
        device->function,
        offset
    );
}

void pci_write_config32(
    const struct pci_device *device,
    uint8_t offset,
    uint32_t value
)
{
    if (!device)
        return;

    pci_config_write32(
        device->bus,
        device->device,
        device->function,
        offset,
        value
    );
}

void pci_write_config16(
    const struct pci_device *device,
    uint8_t offset,
    uint16_t value
)
{
    if (!device)
        return;

    pci_config_write16(
        device->bus,
        device->device,
        device->function,
        offset,
        value
    );
}

void pci_enable_command(
    const struct pci_device *device,
    uint16_t command_bits
)
{
    if (!device)
        return;

    uint16_t command = pci_read_config16(device, 0x04);

    command |= command_bits;

    pci_write_config16(device, 0x04, command);
}

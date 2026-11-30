
#ifndef HALOROOT_PCI_H
#define HALOROOT_PCI_H

#include <stdint.h>

#define PCI_MAX_DEVICES 256

#define PCI_COMMAND_IO_SPACE       0x0001
#define PCI_COMMAND_MEMORY_SPACE   0x0002
#define PCI_COMMAND_BUS_MASTER     0x0004

struct pci_device {
    uint8_t bus;
    uint8_t device;
    uint8_t function;

    uint16_t vendor_id;
    uint16_t device_id;

    uint8_t class_code;
    uint8_t subclass;
    uint8_t programming_interface;
    uint8_t revision_id;
    uint8_t header_type;

    uint32_t bars[6];
};

int pci_init(void);

uint32_t pci_get_device_count(void);

const struct pci_device *pci_get_device(uint32_t index);

uint32_t pci_read_config32(
    const struct pci_device *device,
    uint8_t offset
);

uint16_t pci_read_config16(
    const struct pci_device *device,
    uint8_t offset
);

void pci_write_config32(
    const struct pci_device *device,
    uint8_t offset,
    uint32_t value
);

void pci_write_config16(
    const struct pci_device *device,
    uint8_t offset,
    uint16_t value
);

void pci_enable_command(
    const struct pci_device *device,
    uint16_t command_bits
);

#endif

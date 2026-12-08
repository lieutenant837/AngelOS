#ifndef ANGEL_E1000_H
#define ANGEL_E1000_H

#include <stdint.h>
#include "pci.h"

#define E1000_VENDOR_ID 0x8086
#define E1000_DEVICE_ID 0x100E

#define E1000_NUM_RX_DESC 32
#define E1000_NUM_TX_DESC 32

#define E1000_RX_BUFFER_SIZE 2048
#define E1000_TX_BUFFER_SIZE 2048

int e1000_init(const struct pci_device *pci);

int e1000_is_initialized(void);

int e1000_transmit(const uint8_t *data, uint16_t length);

int e1000_receive(uint8_t *buffer, uint16_t capacity);

void e1000_get_mac_address(uint8_t mac[6]);

#endif
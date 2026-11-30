#ifndef HALOROOT_RTL8139_H
#define HALOROOT_RTL8139_H

#include <stdint.h>

int rtl8139_init(void);

int rtl8139_is_initialized(void);

const uint8_t *rtl8139_get_mac_address(void);

uint16_t rtl8139_get_io_base(void);

/*
 * Poll for one received Ethernet frame.
 *
 * Returns:
 *   > 0 : Number of frame bytes copied (without CRC)
 *     0 : No packet available
 *    -1 : Invalid packet or insufficient buffer
 */

 /*
 * Transmit one Ethernet frame.
 *
 * Returns:
 *   1 : Transmission completed successfully
 *   0 : Transmission failed or timed out
 */
int rtl8139_transmit(
    const uint8_t *buffer,
    uint16_t length
);

int rtl8139_receive(uint8_t *buffer, uint16_t capacity);

uint8_t rtl8139_debug_cr(void);
uint16_t rtl8139_debug_cbr(void);
uint16_t rtl8139_debug_capr(void);
uint16_t rtl8139_debug_isr(void);
uint32_t rtl8139_debug_rcr(void);
uint8_t rtl8139_debug_rx_byte(uint16_t offset);
uint16_t rtl8139_debug_rx_offset(void);
int rtl8139_debug_last_receive_result(void);

#endif
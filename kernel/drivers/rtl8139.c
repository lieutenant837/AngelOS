#include <stdint.h>

#include "rtl8139.h"
#include "pci.h"

#include "../memory/pmm.h"
#include "../memory/vmm.h"

#define RTL8139_VENDOR_ID       0x10EC
#define RTL8139_DEVICE_ID       0x8139

#define RTL8139_RX_BUFFER_SIZE  8192ULL
#define RTL8139_RX_EXTRA        16ULL

#define RTL8139_RX_PAGES        3
#define RTL8139_TX_PAGES        2

#define RTL8139_TX_BUFFER_SIZE  2048
#define RTL8139_TX_BUFFER_COUNT 4

#define RTL8139_MAX_PACKET_SIZE 1792

#define RTL8139_CR              0x37
#define RTL8139_CAPR            0x38
#define RTL8139_CBR             0x3A
#define RTL8139_IMR             0x3C
#define RTL8139_ISR             0x3E
#define RTL8139_TCR             0x40
#define RTL8139_RCR             0x44
#define RTL8139_CONFIG1         0x52

#define RTL8139_IDR0            0x00
#define RTL8139_RBSTART         0x30

#define RTL8139_TX_STATUS0      0x10
#define RTL8139_TX_ADDRESS0     0x20

#define RTL8139_TX_STATUS_OK       0x00008000U
#define RTL8139_TX_STATUS_UNDERRUN 0x00004000U
#define RTL8139_TX_STATUS_ABORT    0x40000000U

#define RTL8139_ETH_MIN_FRAME_SIZE 60
#define RTL8139_ETH_HEADER_SIZE    14

#define RTL8139_COMMAND_RESET   0x10
#define RTL8139_COMMAND_RX      0x08
#define RTL8139_COMMAND_TX      0x04
#define RTL8139_COMMAND_EMPTY   0x01

#define RTL8139_RX_STATUS_OK    0x0001

#define RTL8139_PAGE_OWNER      PMM_PAGE_OWNER_DRIVER

struct rtl8139_state {
    uint8_t initialized;
    uint16_t io_base;

    uint8_t mac_address[6];

    uint64_t rx_physical;
    uint64_t tx_physical;

    uint8_t *rx_buffer;
    uint8_t *tx_buffer;

    uint16_t rx_offset;
    uint8_t tx_index;
};

static struct rtl8139_state rtl8139;

/*
 * Receive diagnostic:
 *  0  = receive ring empty
 * -1  = invalid driver state or arguments
 * -2  = invalid packet length
 * -3  = bad packet status or insufficient capacity
 * >0  = successfully received frame length
 */
static int rtl8139_last_receive_result;

/* -------------------------------------------------- */
/* PORT I/O                                            */
/* -------------------------------------------------- */

static inline void rtl8139_outb(uint16_t port, uint8_t value)
{
    __asm__ volatile (
        "outb %0, %1"
        :
        : "a"(value), "Nd"(port)
    );
}

static inline void rtl8139_outw(uint16_t port, uint16_t value)
{
    __asm__ volatile (
        "outw %0, %1"
        :
        : "a"(value), "Nd"(port)
    );
}

static inline void rtl8139_outl(uint16_t port, uint32_t value)
{
    __asm__ volatile (
        "outl %0, %1"
        :
        : "a"(value), "Nd"(port)
    );
}

static inline uint8_t rtl8139_inb(uint16_t port)
{
    uint8_t value;

    __asm__ volatile (
        "inb %1, %0"
        : "=a"(value)
        : "Nd"(port)
    );

    return value;
}

static inline uint32_t rtl8139_inl(uint16_t port)
{
    uint32_t value;

    __asm__ volatile (
        "inl %1, %0"
        : "=a"(value)
        : "Nd"(port)
    );

    return value;
}

/* -------------------------------------------------- */
/* MEMORY HELPERS                                      */
/* -------------------------------------------------- */

static void rtl8139_memset(
    void *destination,
    uint8_t value,
    uint64_t length
)
{
    uint8_t *dest = (uint8_t *)destination;

    for (uint64_t i = 0; i < length; i++) {
        dest[i] = value;
    }
}

/* -------------------------------------------------- */
/* PCI DISCOVERY                                       */
/* -------------------------------------------------- */

static const struct pci_device *rtl8139_find_device(void)
{
    uint32_t count = pci_get_device_count();

    for (uint32_t i = 0; i < count; i++) {
        const struct pci_device *device =
            pci_get_device(i);

        if (device == 0) {
            continue;
        }

        if (device->vendor_id == RTL8139_VENDOR_ID &&
            device->device_id == RTL8139_DEVICE_ID) {
            return device;
        }
    }

    return 0;
}

/* -------------------------------------------------- */
/* DMA MEMORY                                          */
/* -------------------------------------------------- */

static int rtl8139_allocate_dma(void)
{
    rtl8139.rx_physical =
        pmm_alloc_contiguous_pages(
            RTL8139_RX_PAGES,
            RTL8139_PAGE_OWNER
        );

    if (rtl8139.rx_physical == 0) {
        return 0;
    }

    rtl8139.tx_physical =
        pmm_alloc_contiguous_pages(
            RTL8139_TX_PAGES,
            RTL8139_PAGE_OWNER
        );

    if (rtl8139.tx_physical == 0) {
        pmm_free_contiguous_pages(
            rtl8139.rx_physical,
            RTL8139_RX_PAGES,
            RTL8139_PAGE_OWNER
        );

        rtl8139.rx_physical = 0;
        return 0;
    }

    uint64_t rx_size =
        RTL8139_RX_PAGES * PMM_PAGE_SIZE;

    uint64_t tx_size =
        RTL8139_TX_PAGES * PMM_PAGE_SIZE;

    /*
     * RTL8139 uses 32-bit DMA addresses.
     */
    if (rtl8139.rx_physical > 0xFFFFFFFFULL ||
        rx_size - 1 >
            0xFFFFFFFFULL - rtl8139.rx_physical ||
        rtl8139.tx_physical > 0xFFFFFFFFULL ||
        tx_size - 1 >
            0xFFFFFFFFULL - rtl8139.tx_physical) {

        pmm_free_contiguous_pages(
            rtl8139.rx_physical,
            RTL8139_RX_PAGES,
            RTL8139_PAGE_OWNER
        );

        pmm_free_contiguous_pages(
            rtl8139.tx_physical,
            RTL8139_TX_PAGES,
            RTL8139_PAGE_OWNER
        );

        rtl8139.rx_physical = 0;
        rtl8139.tx_physical = 0;

        return 0;
    }

    rtl8139.rx_buffer =
        (uint8_t *)vmm_phys_to_virt(
            rtl8139.rx_physical
        );

    rtl8139.tx_buffer =
        (uint8_t *)vmm_phys_to_virt(
            rtl8139.tx_physical
        );

    if (rtl8139.rx_buffer == 0 ||
        rtl8139.tx_buffer == 0) {

        pmm_free_contiguous_pages(
            rtl8139.rx_physical,
            RTL8139_RX_PAGES,
            RTL8139_PAGE_OWNER
        );

        pmm_free_contiguous_pages(
            rtl8139.tx_physical,
            RTL8139_TX_PAGES,
            RTL8139_PAGE_OWNER
        );

        rtl8139.rx_physical = 0;
        rtl8139.tx_physical = 0;

        rtl8139.rx_buffer = 0;
        rtl8139.tx_buffer = 0;

        return 0;
    }

    rtl8139_memset(
        rtl8139.rx_buffer,
        0,
        rx_size
    );

    rtl8139_memset(
        rtl8139.tx_buffer,
        0,
        tx_size
    );

    return 1;
}

/* -------------------------------------------------- */
/* HARDWARE RESET                                      */
/* -------------------------------------------------- */

static int rtl8139_reset(void)
{
    uint16_t io = rtl8139.io_base;

    rtl8139_outb(
        io + RTL8139_CR,
        RTL8139_COMMAND_RESET
    );

    /*
     * Do not wait forever if the device fails.
     */
    for (uint32_t timeout = 0;
         timeout < 1000000;
         timeout++) {

        if (!(rtl8139_inb(io + RTL8139_CR) &
              RTL8139_COMMAND_RESET)) {
            return 1;
        }

        __asm__ volatile ("pause");
    }

    return 0;
}

/* -------------------------------------------------- */
/* MAC ADDRESS                                         */
/* -------------------------------------------------- */

static void rtl8139_read_mac(void)
{
    uint16_t io = rtl8139.io_base;

    for (uint8_t i = 0; i < 6; i++) {
        rtl8139.mac_address[i] =
            rtl8139_inb(io + RTL8139_IDR0 + i);
    }
}

/* -------------------------------------------------- */
/* RECEIVE INITIALIZATION                              */
/* -------------------------------------------------- */

static void rtl8139_initialize_receive(void)
{
    uint16_t io = rtl8139.io_base;

    rtl8139.rx_offset = 0;

    rtl8139_outl(
        io + RTL8139_RBSTART,
        (uint32_t)rtl8139.rx_physical
    );

    /*
     * Start with an empty receive ring.
     */
    rtl8139_outw(
        io + RTL8139_CAPR,
        0xFFF0
    );

    /*
     * Accept physical-addressed, multicast,
     * and broadcast packets.
     * Enable DMA burst and ring wrap.
     */
    rtl8139_outl(
        io + RTL8139_RCR,
        0x0000078E
    );
}

/* -------------------------------------------------- */
/* TRANSMIT INITIALIZATION                             */
/* -------------------------------------------------- */

static void rtl8139_initialize_transmit(void)
{
    uint16_t io = rtl8139.io_base;

    for (uint32_t i = 0;
         i < RTL8139_TX_BUFFER_COUNT;
         i++) {

        uint64_t physical =
            rtl8139.tx_physical +
            ((uint64_t)i * RTL8139_TX_BUFFER_SIZE);

        rtl8139_outl(
            io + RTL8139_TX_ADDRESS0 + (i * 4),
            (uint32_t)physical
        );
    }

    rtl8139_outl(
        io + RTL8139_TCR,
        0x03000700
    );
}

/* -------------------------------------------------- */
/* DRIVER INITIALIZATION                               */
/* -------------------------------------------------- */

int rtl8139_init(void)
{
    if (rtl8139.initialized) {
        return 1;
    }

    rtl8139_memset(
        &rtl8139,
        0,
        sizeof(rtl8139)
    );

    rtl8139_last_receive_result = 0;

    const struct pci_device *device =
        rtl8139_find_device();

    if (device == 0) {
        return 0;
    }

    /*
     * BAR0 must describe an I/O port region.
     */
    if (!(device->bars[0] & 1U)) {
        return 0;
    }

    uint32_t io_base = device->bars[0] & ~3U;

    if (io_base == 0 || io_base > 0xFFFCU) {
        return 0;
    }

    rtl8139.io_base = (uint16_t)io_base;

    /*
     * Enable PCI I/O space and bus mastering.
     */
    pci_enable_command(
        device,
        PCI_COMMAND_IO_SPACE |
        PCI_COMMAND_BUS_MASTER
    );

    if (!rtl8139_reset()) {
        rtl8139.io_base = 0;
        return 0;
    }

    /*
     * Enable the device's network interface.
     */
    rtl8139_outb(
        rtl8139.io_base + RTL8139_CONFIG1,
        0x00
    );

    rtl8139_read_mac();

    if (!rtl8139_allocate_dma()) {
        rtl8139.io_base = 0;
        return 0;
    }

    rtl8139_initialize_receive();
    rtl8139_initialize_transmit();

    /*
     * Polling is used initially.
     * Interrupts will be added later.
     */
    rtl8139_outw(
        rtl8139.io_base + RTL8139_IMR,
        0x0000
    );

    /*
     * Clear pending interrupt status.
     */
    rtl8139_outw(
        rtl8139.io_base + RTL8139_ISR,
        0xFFFF
    );

    /*
     * Enable receiver and transmitter.
     */
    rtl8139_outb(
        rtl8139.io_base + RTL8139_CR,
        RTL8139_COMMAND_RX |
        RTL8139_COMMAND_TX
    );

    rtl8139.initialized = 1;

    return 1;
}

/* -------------------------------------------------- */
/* TRANSMIT ETHERNET FRAME                             */
/* -------------------------------------------------- */

int rtl8139_transmit(
    const uint8_t *buffer,
    uint16_t length
)
{
    if (!rtl8139.initialized ||
        buffer == 0 ||
        length < RTL8139_ETH_HEADER_SIZE ||
        length > RTL8139_MAX_PACKET_SIZE) {
        return 0;
    }

    uint16_t io = rtl8139.io_base;

    /*
     * Select the next transmit descriptor.
     */
    uint8_t index = rtl8139.tx_index;

    uint8_t *tx_slot =
        rtl8139.tx_buffer +
        ((uint32_t)index * RTL8139_TX_BUFFER_SIZE);

    /*
     * Ethernet frames must be at least
     * 60 bytes, excluding the CRC.
     */
    uint16_t transmit_length = length;

    if (transmit_length < RTL8139_ETH_MIN_FRAME_SIZE) {
        transmit_length = RTL8139_ETH_MIN_FRAME_SIZE;
    }

    /*
     * Clear the transmit buffer.
     * This also initializes padding bytes.
     */
    rtl8139_memset(
        tx_slot,
        0,
        transmit_length
    );

    /*
     * Copy the Ethernet frame.
     */
    for (uint16_t i = 0; i < length; i++) {
        tx_slot[i] = buffer[i];
    }

    __asm__ volatile ("" ::: "memory");

    /*
     * Writing the packet length to TSD
     * starts hardware transmission.
     */
    rtl8139_outl(
        io + RTL8139_TX_STATUS0 + ((uint16_t)index * 4),
        transmit_length
    );

    /*
     * Wait for transmission completion.
     */
    uint16_t status_port =
        io + RTL8139_TX_STATUS0 + ((uint16_t)index * 4);

    int success = 0;

    for (uint32_t timeout = 0;
         timeout < 1000000;
         timeout++) {

        uint32_t status = rtl8139_inl(status_port);

        if (status & RTL8139_TX_STATUS_OK) {
            success = 1;
            break;
        }

        if (status & (
            RTL8139_TX_STATUS_UNDERRUN |
            RTL8139_TX_STATUS_ABORT
        )) {
            break;
        }

        __asm__ volatile ("pause");
    }

    /*
     * Rotate through the four transmit buffers.
     */
    rtl8139.tx_index =
        (uint8_t)((index + 1) % RTL8139_TX_BUFFER_COUNT);

    return success;
}

/* -------------------------------------------------- */
/* RECEIVE PACKET                                      */
/* -------------------------------------------------- */

int rtl8139_receive(
    uint8_t *buffer,
    uint16_t capacity
)
{
    if (!rtl8139.initialized ||
        buffer == 0 ||
        capacity == 0) {

        rtl8139_last_receive_result = -1;
        return -1;
    }

    uint16_t io = rtl8139.io_base;

    /*
     * CR bit 0 means the receive buffer is empty.
     */
    if (rtl8139_inb(io + RTL8139_CR) &
        RTL8139_COMMAND_EMPTY) {

        rtl8139_last_receive_result = 0;
        return 0;
    }

    __asm__ volatile ("" ::: "memory");

    uint16_t offset = rtl8139.rx_offset;

    /*
     * Read the four-byte packet header.
     */
    uint16_t status =
        (uint16_t)rtl8139.rx_buffer[offset] |
        ((uint16_t)rtl8139.rx_buffer[
            (offset + 1) % RTL8139_RX_BUFFER_SIZE
        ] << 8);

    uint16_t packet_length =
        (uint16_t)rtl8139.rx_buffer[
            (offset + 2) % RTL8139_RX_BUFFER_SIZE
        ] |
        ((uint16_t)rtl8139.rx_buffer[
            (offset + 3) % RTL8139_RX_BUFFER_SIZE
        ] << 8);

    /*
     * RTL8139 packet length includes the four-byte CRC.
     */
    if (packet_length < 4 ||
        packet_length > RTL8139_MAX_PACKET_SIZE) {

        rtl8139.rx_offset = 0;

        rtl8139_outw(
            io + RTL8139_CAPR,
            0xFFF0
        );

        rtl8139_last_receive_result = -2;
        return -1;
    }

    uint16_t frame_length = packet_length - 4;

    /*
     * Advance the ring even when the packet is bad
     * or the caller's buffer is too small.
     */
    uint16_t next_offset =
        (uint16_t)(
            (offset + 4 + packet_length + 3) &
            ~3U
        );

    next_offset %= RTL8139_RX_BUFFER_SIZE;

    if (!(status & RTL8139_RX_STATUS_OK) ||
        frame_length > capacity) {

        rtl8139.rx_offset = next_offset;

        rtl8139_outw(
            io + RTL8139_CAPR,
            (uint16_t)(next_offset - 16)
        );

        rtl8139_last_receive_result = -3;
        return -1;
    }

    /*
     * Copy the Ethernet frame, handling ring wraparound.
     */
    for (uint16_t i = 0; i < frame_length; i++) {
        uint16_t position =
            (uint16_t)(
                (offset + 4 + i) %
                RTL8139_RX_BUFFER_SIZE
            );

        buffer[i] = rtl8139.rx_buffer[position];
    }

    rtl8139.rx_offset = next_offset;

    /*
     * CAPR is written as the current read pointer - 16.
     */
    rtl8139_outw(
        io + RTL8139_CAPR,
        (uint16_t)(next_offset - 16)
    );

    rtl8139_last_receive_result = (int)frame_length;

    return (int)frame_length;
}

/* -------------------------------------------------- */
/* PUBLIC STATUS                                       */
/* -------------------------------------------------- */

int rtl8139_is_initialized(void)
{
    return rtl8139.initialized != 0;
}

const uint8_t *rtl8139_get_mac_address(void)
{
    if (!rtl8139.initialized) {
        return 0;
    }

    return rtl8139.mac_address;
}

uint16_t rtl8139_get_io_base(void)
{
    return rtl8139.io_base;
}

/* -------------------------------------------------- */
/* HARDWARE DEBUGGING                                  */
/* -------------------------------------------------- */

uint8_t rtl8139_debug_cr(void)
{
    if (!rtl8139.initialized)
        return 0;

    return rtl8139_inb(
        rtl8139.io_base + RTL8139_CR
    );
}

uint16_t rtl8139_debug_cbr(void)
{
    if (!rtl8139.initialized)
        return 0;

    uint16_t io = rtl8139.io_base + RTL8139_CBR;

    return (uint16_t)(
        rtl8139_inb(io) |
        ((uint16_t)rtl8139_inb(io + 1) << 8)
    );
}

uint16_t rtl8139_debug_capr(void)
{
    if (!rtl8139.initialized)
        return 0;

    uint16_t io = rtl8139.io_base + RTL8139_CAPR;

    return (uint16_t)(
        rtl8139_inb(io) |
        ((uint16_t)rtl8139_inb(io + 1) << 8)
    );
}

uint16_t rtl8139_debug_isr(void)
{
    if (!rtl8139.initialized)
        return 0;

    uint16_t io = rtl8139.io_base + RTL8139_ISR;

    return (uint16_t)(
        rtl8139_inb(io) |
        ((uint16_t)rtl8139_inb(io + 1) << 8)
    );
}

uint32_t rtl8139_debug_rcr(void)
{
    if (!rtl8139.initialized)
        return 0;

    return rtl8139_inl(
        rtl8139.io_base + RTL8139_RCR
    );
}

uint8_t rtl8139_debug_rx_byte(uint16_t offset)
{
    if (!rtl8139.initialized || rtl8139.rx_buffer == 0)
        return 0;

    return rtl8139.rx_buffer[
        offset % RTL8139_RX_BUFFER_SIZE
    ];
}

uint16_t rtl8139_debug_rx_offset(void)
{
    return rtl8139.rx_offset;
}

int rtl8139_debug_last_receive_result(void)
{
    return rtl8139_last_receive_result;
}
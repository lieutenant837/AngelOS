#include <stdint.h>

#include "e1000.h"
#include "pci.h"

#include "../memory/pmm.h"
#include "../memory/vmm.h"

#define E1000_REG_CTRL       0x0000
#define E1000_REG_STATUS     0x0008
#define E1000_REG_RCTL       0x0100
#define E1000_REG_TCTL       0x0400
#define E1000_REG_TIPG       0x0410

#define E1000_REG_RDBAL      0x2800
#define E1000_REG_RDBAH      0x2804
#define E1000_REG_RDLEN      0x2808
#define E1000_REG_RDH        0x2810
#define E1000_REG_RDT        0x2818

#define E1000_REG_TDBAL      0x3800
#define E1000_REG_TDBAH      0x3804
#define E1000_REG_TDLEN      0x3808
#define E1000_REG_TDH        0x3810
#define E1000_REG_TDT        0x3818

#define E1000_REG_RAL        0x5400
#define E1000_REG_RAH        0x5404

#define E1000_CTRL_RST       (1U << 26)

#define E1000_RCTL_EN        (1U << 1)
#define E1000_RCTL_BAM       (1U << 15)
#define E1000_RCTL_SECRC     (1U << 26)

#define E1000_TCTL_EN        (1U << 1)
#define E1000_TCTL_PSP       (1U << 3)

#define E1000_TX_CMD_EOP     (1U << 0)
#define E1000_TX_CMD_IFCS    (1U << 1)
#define E1000_TX_CMD_RS      (1U << 3)

#define E1000_TX_STATUS_DD   (1U << 0)

#define E1000_RX_STATUS_DD   (1U << 0)
#define E1000_RX_STATUS_EOP  (1U << 1)

#define E1000_MMIO_SIZE      0x6000

#define E1000_PAGE_SIZE      4096
#define E1000_TIMEOUT        1000000

struct e1000_rx_descriptor {
    uint64_t address;
    uint16_t length;
    uint16_t checksum;
    uint8_t status;
    uint8_t errors;
    uint16_t special;
} __attribute__((packed));

struct e1000_tx_descriptor {
    uint64_t address;
    uint16_t length;
    uint8_t checksum_offset;
    uint8_t command;
    uint8_t status;
    uint8_t checksum_start;
    uint16_t special;
} __attribute__((packed));

static volatile uint32_t *e1000_mmio;

static struct e1000_rx_descriptor *rx_descriptors;
static struct e1000_tx_descriptor *tx_descriptors;

static uint8_t *rx_buffers;
static uint8_t *tx_buffers;

static uint64_t rx_descriptors_physical;
static uint64_t tx_descriptors_physical;

static uint64_t rx_buffers_physical;
static uint64_t tx_buffers_physical;

static uint8_t e1000_mac[6];

static uint32_t rx_current;
static uint32_t tx_current;

static int e1000_initialized;

static uint32_t e1000_read(uint32_t reg)
{
    if (!e1000_mmio) {
        return 0xFFFFFFFF;
    }

    return e1000_mmio[reg / 4];
}

static void e1000_write(uint32_t reg, uint32_t value)
{
    if (!e1000_mmio) {
        return;
    }

    e1000_mmio[reg / 4] = value;

    (void)e1000_mmio[reg / 4];
}

static void e1000_memory_zero(void *memory, uint64_t size)
{
    uint8_t *p = (uint8_t *)memory;

    for (uint64_t i = 0; i < size; i++) {
        p[i] = 0;
    }
}

static int e1000_map_dma_region(
    uint64_t physical,
    uint64_t size
)
{
    uint64_t start =
        physical & ~(uint64_t)(E1000_PAGE_SIZE - 1);

    uint64_t end =
        (physical + size + E1000_PAGE_SIZE - 1) &
        ~(uint64_t)(E1000_PAGE_SIZE - 1);

    for (uint64_t page = start; page < end;
         page += E1000_PAGE_SIZE) {

        if (!vmm_map_hhdm_page(page)) {
            return 0;
        }
    }

    return 1;
}

static void *e1000_physical_to_virtual(uint64_t physical)
{
    return (void *)vmm_phys_to_virt(physical);
}

static int e1000_allocate_dma(
    uint64_t pages,
    uint64_t *physical,
    void **virtual_address
)
{
    uint64_t address = pmm_alloc_contiguous_pages(
        pages,
        PMM_PAGE_OWNER_DRIVER
    );

    if (!address || address >= 0x100000000ULL) {
        return 0;
    }

    if (pages * E1000_PAGE_SIZE >
        0x100000000ULL - address) {
        return 0;
    }

    if (!e1000_map_dma_region(
            address,
            pages * E1000_PAGE_SIZE)) {
        return 0;
    }

    void *mapped = e1000_physical_to_virtual(address);

    if (!mapped) {
        return 0;
    }

    e1000_memory_zero(
        mapped,
        pages * E1000_PAGE_SIZE
    );

    *physical = address;
    *virtual_address = mapped;

    return 1;
}

static int e1000_map_mmio(uint64_t physical)
{
    uint64_t start =
        physical & ~(uint64_t)(E1000_PAGE_SIZE - 1);

    uint64_t end =
        (physical + E1000_MMIO_SIZE +
         E1000_PAGE_SIZE - 1) &
        ~(uint64_t)(E1000_PAGE_SIZE - 1);

    for (uint64_t page = start; page < end;
         page += E1000_PAGE_SIZE) {

        if (!vmm_map_hhdm_page_uncached(page)) {
            return 0;
        }
    }

    e1000_mmio = (volatile uint32_t *)
        vmm_phys_to_virt(physical);

    return e1000_mmio != 0;
}

static int e1000_detect_mac(void)
{
    uint32_t low = e1000_read(E1000_REG_RAL);
    uint32_t high = e1000_read(E1000_REG_RAH);

    if (!(high & (1U << 31))) {
        return 0;
    }

    e1000_mac[0] = low & 0xFF;
    e1000_mac[1] = (low >> 8) & 0xFF;
    e1000_mac[2] = (low >> 16) & 0xFF;
    e1000_mac[3] = (low >> 24) & 0xFF;

    e1000_mac[4] = high & 0xFF;
    e1000_mac[5] = (high >> 8) & 0xFF;

    if ((e1000_mac[0] & 1) ||
        (e1000_mac[0] == 0 &&
         e1000_mac[1] == 0 &&
         e1000_mac[2] == 0 &&
         e1000_mac[3] == 0 &&
         e1000_mac[4] == 0 &&
         e1000_mac[5] == 0)) {
        return 0;
    }

    return 1;
}

static int e1000_initialize_rx(void)
{
    void *memory = 0;

    if (!e1000_allocate_dma(
            1,
            &rx_descriptors_physical,
            &memory)) {
        return 0;
    }

    rx_descriptors =
        (struct e1000_rx_descriptor *)memory;

    if (!e1000_allocate_dma(
            16,
            &rx_buffers_physical,
            (void **)&rx_buffers)) {
        return 0;
    }

    for (uint32_t i = 0; i < E1000_NUM_RX_DESC; i++) {
        rx_descriptors[i].address =
            rx_buffers_physical +
            (uint64_t)i * E1000_RX_BUFFER_SIZE;

        rx_descriptors[i].status = 0;
    }

    e1000_write(
        E1000_REG_RDBAL,
        (uint32_t)rx_descriptors_physical
    );

    e1000_write(E1000_REG_RDBAH, 0);

    e1000_write(
        E1000_REG_RDLEN,
        E1000_NUM_RX_DESC *
        sizeof(struct e1000_rx_descriptor)
    );

    e1000_write(E1000_REG_RDH, 0);
    e1000_write(E1000_REG_RDT, E1000_NUM_RX_DESC - 1);

    e1000_write(
        E1000_REG_RCTL,
        E1000_RCTL_EN |
        E1000_RCTL_BAM |
        E1000_RCTL_SECRC
    );

    rx_current = 0;

    return 1;
}

static int e1000_initialize_tx(void)
{
    void *memory = 0;

    if (!e1000_allocate_dma(
            1,
            &tx_descriptors_physical,
            &memory)) {
        return 0;
    }

    tx_descriptors =
        (struct e1000_tx_descriptor *)memory;

    if (!e1000_allocate_dma(
            16,
            &tx_buffers_physical,
            (void **)&tx_buffers)) {
        return 0;
    }

    for (uint32_t i = 0; i < E1000_NUM_TX_DESC; i++) {
        tx_descriptors[i].address =
            tx_buffers_physical +
            (uint64_t)i * E1000_TX_BUFFER_SIZE;

        tx_descriptors[i].status = E1000_TX_STATUS_DD;
    }

    e1000_write(
        E1000_REG_TDBAL,
        (uint32_t)tx_descriptors_physical
    );

    e1000_write(E1000_REG_TDBAH, 0);

    e1000_write(
        E1000_REG_TDLEN,
        E1000_NUM_TX_DESC *
        sizeof(struct e1000_tx_descriptor)
    );

    e1000_write(E1000_REG_TDH, 0);
    e1000_write(E1000_REG_TDT, 0);

    e1000_write(
        E1000_REG_TCTL,
        E1000_TCTL_EN |
        E1000_TCTL_PSP |
        (0x10U << 4) |
        (0x40U << 12)
    );

    e1000_write(E1000_REG_TIPG, 0x0060200A);

    tx_current = 0;

    return 1;
}

int e1000_init(const struct pci_device *pci)
{
    if (e1000_initialized) {
        return 1;
    }

    if (!pci ||
        pci->vendor_id != E1000_VENDOR_ID ||
        pci->device_id != E1000_DEVICE_ID) {
        return 0;
    }

    uint32_t bar0 = pci_read_config32(pci, 0x10);

    if (bar0 & 1) {
        return 0;
    }

    uint64_t mmio_physical = bar0 & ~0xFULL;

    if ((bar0 & 0x6) == 0x4) {
        uint32_t bar1 = pci_read_config32(pci, 0x14);

        mmio_physical |= (uint64_t)bar1 << 32;
    }

    if (!mmio_physical) {
        return 0;
    }

    pci_enable_command(
        pci,
        PCI_COMMAND_MEMORY_SPACE |
        PCI_COMMAND_BUS_MASTER
    );

    if (!e1000_map_mmio(mmio_physical)) {
        return 0;
    }

    /* Reset the controller. */
    e1000_write(E1000_REG_CTRL, E1000_CTRL_RST);

    for (uint32_t i = 0; i < E1000_TIMEOUT; i++) {
        if (!(e1000_read(E1000_REG_CTRL) &
              E1000_CTRL_RST)) {
            break;
        }
    }

    /* Disable receive and transmit during setup. */
    e1000_write(E1000_REG_RCTL, 0);
    e1000_write(E1000_REG_TCTL, 0);

    if (!e1000_detect_mac()) {
        return 0;
    }

    if (!e1000_initialize_rx()) {
        return 0;
    }

    if (!e1000_initialize_tx()) {
        return 0;
    }

    e1000_initialized = 1;

    return 1;
}

int e1000_is_initialized(void)
{
    return e1000_initialized;
}

int e1000_transmit(
    const uint8_t *data,
    uint16_t length
)
{
    if (!e1000_initialized ||
        !data ||
        length == 0 ||
        length > E1000_TX_BUFFER_SIZE) {
        return 0;
    }

    uint32_t index = tx_current;

    struct e1000_tx_descriptor *descriptor =
        &tx_descriptors[index];

    uint32_t timeout = E1000_TIMEOUT;

    while (!(descriptor->status & E1000_TX_STATUS_DD)) {
        if (--timeout == 0) {
            return 0;
        }
    }

    uint8_t *buffer =
        tx_buffers +
        index * E1000_TX_BUFFER_SIZE;

    for (uint16_t i = 0; i < length; i++) {
        buffer[i] = data[i];
    }

    descriptor->length = length;

    descriptor->checksum_offset = 0;
    descriptor->checksum_start = 0;
    descriptor->special = 0;

    descriptor->command =
        E1000_TX_CMD_EOP |
        E1000_TX_CMD_IFCS |
        E1000_TX_CMD_RS;

    descriptor->status = 0;

    __asm__ volatile ("" ::: "memory");

    tx_current =
        (tx_current + 1) % E1000_NUM_TX_DESC;

    e1000_write(E1000_REG_TDT, tx_current);

    return 1;
}

int e1000_receive(
    uint8_t *buffer,
    uint16_t capacity
)
{
    if (!e1000_initialized ||
        !buffer ||
        capacity == 0) {
        return 0;
    }

    uint32_t index = rx_current;

    struct e1000_rx_descriptor *descriptor =
        &rx_descriptors[index];

    if (!(descriptor->status & E1000_RX_STATUS_DD)) {
        return 0;
    }

    if (!(descriptor->status & E1000_RX_STATUS_EOP) ||
        descriptor->errors ||
        descriptor->length == 0 ||
        descriptor->length > capacity) {

        descriptor->status = 0;

        e1000_write(E1000_REG_RDT, index);

        rx_current =
            (rx_current + 1) % E1000_NUM_RX_DESC;

        return 0;
    }

    uint16_t length = descriptor->length;

    uint8_t *source =
        rx_buffers +
        index * E1000_RX_BUFFER_SIZE;

    for (uint16_t i = 0; i < length; i++) {
        buffer[i] = source[i];
    }

    descriptor->length = 0;
    descriptor->status = 0;

    __asm__ volatile ("" ::: "memory");

    e1000_write(E1000_REG_RDT, index);

    rx_current =
        (rx_current + 1) % E1000_NUM_RX_DESC;

    return length;
}

void e1000_get_mac_address(uint8_t mac[6])
{
    if (!mac) {
        return;
    }

    for (uint32_t i = 0; i < 6; i++) {
        mac[i] = e1000_mac[i];
    }
}
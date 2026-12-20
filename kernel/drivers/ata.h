#ifndef HALOROOT_ATA_H
#define HALOROOT_ATA_H

#include <stdint.h>

struct ata_device_info {
    uint8_t channel;
    uint8_t drive;
    uint8_t supports_lba48;
    uint8_t reserved;
    uint64_t sectors;
    char model[41];
};

uint32_t ata_init(void);
uint32_t ata_get_device_count(void);
const struct ata_device_info *ata_get_device(uint32_t index);

int ata_is_available(void);
uint32_t ata_get_sector_count(void);
uint64_t ata_get_sector_count64(void);

/* 64-bit LBA API. A sector is 512 bytes. */
int ata_read_sector64(uint64_t lba, uint8_t *buffer);
int ata_write_sector64(uint64_t lba, const uint8_t *buffer);

int ata_read_sector_device64(
    uint8_t device_index,
    uint64_t lba,
    uint16_t *buffer
);

int ata_write_sector_device64(
    uint8_t device_index,
    uint64_t lba,
    const uint16_t *buffer
);

/* Original 32-bit API retained for filesystem compatibility. */
int ata_read_sector(uint32_t lba, uint8_t *buffer);
int ata_write_sector(uint32_t lba, const uint8_t *buffer);

int ata_read_sector_device(
    uint8_t device_index,
    uint32_t lba,
    uint16_t *buffer
);

int ata_write_sector_device(
    uint8_t device_index,
    uint32_t lba,
    const uint16_t *buffer
);

int ata_flush_cache_device(uint8_t device_index);

#endif

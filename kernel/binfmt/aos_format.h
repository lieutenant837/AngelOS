
#ifndef AOS_FORMAT_H
#define AOS_FORMAT_H

#include <stdint.h>
#include <stddef.h>

#define AOS_FORMAT_VERSION 1

#define AOS_MAGIC "AOSBIN1"

#define AOS_TYPE_AEF 1
#define AOS_TYPE_HLE 2

#define AOS_FLAG_NONE             0
#define AOS_FLAG_POSITION_INDEPENDENT (1u << 0)

#define AOS_AEF_EXTENSION ".aef"
#define AOS_HLE_EXTENSION ".hle"

#define AOS_MAX_IMAGE_SIZE (16ULL * 1024ULL * 1024ULL)

struct aos_executable_header {
    char magic[8];
    uint16_t version;
    uint16_t header_size;
    uint16_t image_type;
    uint16_t flags;
    uint64_t payload_size;
    uint64_t entry_offset;
    uint64_t checksum;
    uint8_t reserved[24];
} __attribute__((packed));

struct aos_executable_info {
    uint16_t image_type;
    uint16_t flags;
    uint64_t payload_size;
    uint64_t entry_offset;
};

uint64_t aos_checksum(const void *data, uint64_t size);

int aos_validate_image(
    const void *image,
    uint64_t image_size,
    uint16_t expected_type,
    struct aos_executable_info *info
);

#endif

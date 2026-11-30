
#include "aos_format.h"

static int bytes_equal(
    const uint8_t *a,
    const uint8_t *b,
    uint64_t length
) {
    for (uint64_t i = 0; i < length; i++) {
        if (a[i] != b[i])
            return 0;
    }

    return 1;
}

uint64_t aos_checksum(const void *data, uint64_t size)
{
    const uint8_t *bytes = (const uint8_t *)data;

    uint64_t hash = 14695981039346656037ULL;

    for (uint64_t i = 0; i < size; i++) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }

    return hash;
}


int aos_validate_image(
    const void *image,
    uint64_t image_size,
    uint16_t expected_type,
    struct aos_executable_info *info
) {
    if (!image)
        return 0;

    if (image_size < sizeof(struct aos_executable_header))
        return 0;

    const struct aos_executable_header *header =
        (const struct aos_executable_header *)image;

    static const uint8_t expected_magic[8] = {
        'A', 'O', 'S', 'B', 'I', 'N', '1', '\0'
    };

    if (!bytes_equal(
        (const uint8_t *)header->magic,
        expected_magic,
        sizeof(expected_magic)
    ))
        return 0;

    if (header->version != AOS_FORMAT_VERSION)
        return 0;

    if (header->header_size != sizeof(*header))
        return 0;

    if (header->image_type != AOS_TYPE_AEF &&
        header->image_type != AOS_TYPE_HLE)
        return 0;

    if (expected_type != 0 &&
        header->image_type != expected_type)
        return 0;

    /* Reject flags not defined by this format version. */
    if (header->flags & ~AOS_FLAG_POSITION_INDEPENDENT)
        return 0;

    /* Reserved bytes must remain zero. */
    for (uint64_t i = 0; i < sizeof(header->reserved); i++) {
        if (header->reserved[i] != 0)
            return 0;
    }

    if (header->payload_size == 0 ||
        header->payload_size > AOS_MAX_IMAGE_SIZE)
        return 0;

    if (header->payload_size !=
        image_size - header->header_size)
        return 0;

    if (header->entry_offset >= header->payload_size)
        return 0;

    const uint8_t *payload =
        (const uint8_t *)image + header->header_size;

    if (aos_checksum(payload, header->payload_size) !=
        header->checksum)
        return 0;

    if (info) {
        info->image_type = header->image_type;
        info->flags = header->flags;
        info->payload_size = header->payload_size;
        info->entry_offset = header->entry_offset;
    }

    return 1;
}

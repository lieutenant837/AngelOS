
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../kernel/binfmt/aos_format.h"

static int read_file(
    const char *path,
    uint8_t **data,
    uint64_t *size
) {
    FILE *file = fopen(path, "rb");

    if (!file)
        return 0;

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return 0;
    }

    long length = ftell(file);

    if (length <= 0 ||
        (uint64_t)length > AOS_MAX_IMAGE_SIZE) {
        fclose(file);
        return 0;
    }

    rewind(file);

    uint8_t *buffer = malloc((size_t)length);

    if (!buffer) {
        fclose(file);
        return 0;
    }

    if (fread(buffer, 1, (size_t)length, file) !=
        (size_t)length) {
        free(buffer);
        fclose(file);
        return 0;
    }

    fclose(file);

    *data = buffer;
    *size = (uint64_t)length;

    return 1;
}

static int write_image(
    const char *path,
    uint16_t type,
    uint16_t flags,
    uint64_t entry,
    const uint8_t *payload,
    uint64_t payload_size
) {
    struct aos_executable_header header = {0};

    memcpy(header.magic, AOS_MAGIC, 7);

    header.version = AOS_FORMAT_VERSION;
    header.header_size = sizeof(header);
    header.image_type = type;
    header.flags = flags;
    header.payload_size = payload_size;
    header.entry_offset = entry;
    header.checksum = aos_checksum(payload, payload_size);

    FILE *file = fopen(path, "wb");

    if (!file)
        return 0;

    int success =
        fwrite(&header, 1, sizeof(header), file) == sizeof(header) &&
        fwrite(payload, 1, (size_t)payload_size, file) ==
            (size_t)payload_size;

    if (fclose(file) != 0)
        success = 0;

    return success;
}

static int parse_number(const char *text, uint64_t *value)
{
    char *end = NULL;

    unsigned long long parsed = strtoull(text, &end, 0);

    if (!text[0] || !end || *end != '\0')
        return 0;

    *value = (uint64_t)parsed;
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 4 || argc > 5) {
        fprintf(stderr,
            "Usage: aos-pack <aef|hle> <input> <output> [entry-offset]\n");
        return 1;
    }

    uint16_t type;

    if (strcmp(argv[1], "aef") == 0)
        type = AOS_TYPE_AEF;
    else if (strcmp(argv[1], "hle") == 0)
        type = AOS_TYPE_HLE;
    else {
        fprintf(stderr, "Unknown image type.\n");
        return 1;
    }

    uint64_t entry = 0;

    if (argc == 5 && !parse_number(argv[4], &entry)) {
        fprintf(stderr, "Invalid entry offset.\n");
        return 1;
    }

    uint8_t *payload = NULL;
    uint64_t payload_size = 0;

    if (!read_file(argv[2], &payload, &payload_size)) {
        fprintf(stderr, "Could not read input file.\n");
        return 1;
    }

    if (entry >= payload_size) {
        fprintf(stderr, "Entry offset is outside the payload.\n");
        free(payload);
        return 1;
    }

    int success = write_image(
        argv[3],
        type,
        AOS_FLAG_NONE,
        entry,
        payload,
        payload_size
    );

    free(payload);

    if (!success) {
        fprintf(stderr, "Could not write output image.\n");
        return 1;
    }

    printf("AngelOS executable created successfully.\n");
    printf("Type: %s\n", type == AOS_TYPE_AEF ? "AEF" : "HLE");
    printf("Output: %s\n", argv[3]);

    return 0;
}

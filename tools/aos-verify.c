
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

#include "../kernel/binfmt/aos_format.h"

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "Usage: aos-verify <image>\n");
        return 1;
    }

    FILE *file = fopen(argv[1], "rb");

    if (!file) {
        perror("Could not open image");
        return 1;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return 1;
    }

    long length = ftell(file);

    if (length <= 0 ||
        (uint64_t)length >
        AOS_MAX_IMAGE_SIZE + sizeof(struct aos_executable_header)) {
        fclose(file);
        fprintf(stderr, "Invalid image size.\n");
        return 1;
    }

    rewind(file);

    uint8_t *image = malloc((size_t)length);

    if (!image) {
        fclose(file);
        return 1;
    }

    if (fread(image, 1, (size_t)length, file) !=
        (size_t)length) {
        free(image);
        fclose(file);
        return 1;
    }

    fclose(file);

    struct aos_executable_info info;

    int valid = aos_validate_image(
        image,
        (uint64_t)length,
        0,
        &info
    );

    if (!valid) {
        printf("[INVALID] Executable validation failed.\n");
        free(image);
        return 1;
    }

    printf("[VALID] AngelOS executable recognized.\n");
    printf("Type: %s\n",
        info.image_type == AOS_TYPE_AEF ? "AEF" : "HLE");
    printf("Version: %u\n", AOS_FORMAT_VERSION);
    printf("Payload size: %llu bytes\n",
        (unsigned long long)info.payload_size);
    printf("Entry offset: %llu\n",
        (unsigned long long)info.entry_offset);

    free(image);
    return 0;
}

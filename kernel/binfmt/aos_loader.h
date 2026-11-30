#ifndef AOS_LOADER_H
#define AOS_LOADER_H

#include <stdint.h>

struct aos_loaded_image {
    void *memory;
    uint64_t payload_size;
    uint64_t entry_offset;
    uint16_t image_type;
    uint16_t flags;
};

/* Load and validate an AEF file from HALORFS. */
int aos_loader_load(
    const char *path,
    struct aos_loaded_image *loaded
);

/* Release the loaded application's memory. */
void aos_loader_unload(struct aos_loaded_image *loaded);

/* Get the address of the application's entry point. */
void *aos_loader_entry(const struct aos_loaded_image *loaded);

#endif
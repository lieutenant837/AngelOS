#include <stdint.h>
#include <stddef.h>

#include "aos_loader.h"
#include "aos_format.h"

#include "../memory/heap.h"
#include "../fs/fs.h"

int aos_loader_load(
    const char *path,
    struct aos_loaded_image *loaded
)
{
    if (!path || !loaded)
        return 0;

    if (loaded->memory)
        return 0;

    loaded->memory = NULL;
    loaded->payload_size = 0;
    loaded->entry_offset = 0;
    loaded->image_type = 0;
    loaded->flags = 0;

    uint32_t image_size = 0;

    if (!fs_get_file_size(path, &image_size))
        return 0;

    if (image_size < sizeof(struct aos_executable_header))
        return 0;

    /*
     * HALORFS currently supports a maximum of
     * FS_CONTENT_MAX bytes per file.
     */
    if (image_size > FS_CONTENT_MAX)
        return 0;

    uint8_t image[FS_CONTENT_MAX];

    uint32_t bytes_read = 0;

    if (!fs_read_binary(
            path,
            image,
            sizeof(image),
            &bytes_read)) {
        return 0;
    }

    if (bytes_read != image_size)
        return 0;

    struct aos_executable_info info;

    if (!aos_validate_image(
            image,
            image_size,
            AOS_TYPE_AEF,
            &info)) {
        return 0;
    }

    if (info.payload_size == 0 ||
        info.payload_size > SIZE_MAX) {
        return 0;
    }

    void *memory = kmalloc((size_t)info.payload_size);

    if (!memory)
        return 0;

    const uint8_t *payload =
        image + sizeof(struct aos_executable_header);

    uint8_t *destination = (uint8_t *)memory;

    for (uint64_t i = 0; i < info.payload_size; i++)
        destination[i] = payload[i];

    loaded->memory = memory;
    loaded->payload_size = info.payload_size;
    loaded->entry_offset = info.entry_offset;
    loaded->image_type = info.image_type;
    loaded->flags = info.flags;

    return 1;
}

void aos_loader_unload(struct aos_loaded_image *loaded)
{
    if (!loaded)
        return;

    if (loaded->memory)
        kfree(loaded->memory);

    loaded->memory = NULL;
    loaded->payload_size = 0;
    loaded->entry_offset = 0;
    loaded->image_type = 0;
    loaded->flags = 0;
}

void *aos_loader_entry(const struct aos_loaded_image *loaded)
{
    if (!loaded || !loaded->memory)
        return NULL;

    if (loaded->entry_offset >= loaded->payload_size)
        return NULL;

    return (uint8_t *)loaded->memory + loaded->entry_offset;
}
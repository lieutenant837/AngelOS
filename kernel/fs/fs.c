
#include <stdint.h>

#include "fs.h"
#include "../drivers/ata.h"

#define FS_MAX_NODES 128

#define FS_DISK_MAGIC "HALORFS1"
#define FS_DISK_VERSION 1
#define FS_DISK_SECTORS (1 + FS_MAX_NODES * 2)

#define FS_HEADER_LBA 0
#define FS_NODE_LBA(i) (1 + ((uint32_t)(i) * 2))

struct fs_node {
    char name[FS_NAME_MAX];
    char contents[FS_CONTENT_MAX];

    uint32_t content_size;

    int parent;
    int used;
    int is_directory;
};

static struct fs_node nodes[FS_MAX_NODES];

static int current_directory = 0;

static uint8_t disk_sector[512];

/* ============================================================
   BASIC STRING UTILITIES
   ============================================================ */

static unsigned int fs_strlen(const char *s)
{
    unsigned int n = 0;

    if (!s)
        return 0;

    while (s[n])
        n++;

    return n;
}

static int fs_equals(const char *a, const char *b)
{
    if (!a || !b)
        return 0;

    while (*a && *b) {
        if (*a != *b)
            return 0;

        a++;
        b++;
    }

    return *a == *b;
}

static void fs_copy(
    char *dest,
    const char *src,
    unsigned int max
) {
    if (!dest || !src || max == 0)
        return;

    unsigned int i = 0;

    while (src[i] && i < max - 1) {
        dest[i] = src[i];
        i++;
    }

    dest[i] = '\0';
}

static void fs_zero_memory(void *memory, uint32_t size)
{
    uint8_t *bytes = (uint8_t *)memory;

    for (uint32_t i = 0; i < size; i++)
        bytes[i] = 0;
}

/* ============================================================
   NODE INITIALIZATION
   ============================================================ */

__attribute__((unused))
static void fs_zero_nodes(void)
{
    for (int i = 0; i < FS_MAX_NODES; i++) {
        nodes[i].used = 0;
        nodes[i].is_directory = 0;
        nodes[i].parent = 0;

        nodes[i].name[0] = '\0';
        nodes[i].content_size = 0;

        fs_zero_memory(
            nodes[i].contents,
            FS_CONTENT_MAX
        );
    }

    nodes[0].used = 1;
    nodes[0].is_directory = 1;
    nodes[0].parent = 0;

    fs_copy(nodes[0].name, "/", FS_NAME_MAX);

    current_directory = 0;
}

/* ============================================================
   DISK INTEGER UTILITIES
   ============================================================ */

static void fs_put_u32(uint8_t *buffer, uint32_t value)
{
    buffer[0] = (uint8_t)value;
    buffer[1] = (uint8_t)(value >> 8);
    buffer[2] = (uint8_t)(value >> 16);
    buffer[3] = (uint8_t)(value >> 24);
}

static uint32_t fs_get_u32(const uint8_t *buffer)
{
    return (uint32_t)buffer[0] |
           ((uint32_t)buffer[1] << 8) |
           ((uint32_t)buffer[2] << 16) |
           ((uint32_t)buffer[3] << 24);
}

static void fs_clear_sector(void)
{
    fs_zero_memory(disk_sector, 512);
}

/* ============================================================
   FILESYSTEM SAVE
   ============================================================ */

static int fs_save(void)
{
    if (!ata_is_available())
        return 0;

    for (int i = 0; i < FS_MAX_NODES; i++) {
        uint32_t lba = FS_NODE_LBA(i);

        /*
         * FIRST SECTOR
         *
         * 0-63:   filename
         * 64-511: contents[0..447]
         */

        fs_clear_sector();

        for (int j = 0; j < FS_NAME_MAX; j++) {
            disk_sector[j] =
                (uint8_t)nodes[i].name[j];
        }

        for (int j = 0; j < 448; j++) {
            disk_sector[64 + j] =
                (uint8_t)nodes[i].contents[j];
        }

        if (!ata_write_sector(lba, disk_sector))
            return 0;

        /*
         * SECOND SECTOR
         *
         * 0-63:   contents[448..511]
         * 64-67:  parent
         * 68:     used
         * 69:     is_directory
         * 70-73:  content_size
         */

        fs_clear_sector();

        for (int j = 0; j < 64; j++) {
            disk_sector[j] =
                (uint8_t)nodes[i].contents[448 + j];
        }

        fs_put_u32(
            &disk_sector[64],
            (uint32_t)nodes[i].parent
        );

        disk_sector[68] = (uint8_t)nodes[i].used;
        disk_sector[69] = (uint8_t)nodes[i].is_directory;

        fs_put_u32(
            &disk_sector[70],
            nodes[i].content_size
        );

        if (!ata_write_sector(lba + 1, disk_sector))
            return 0;
    }

    /*
     * Write filesystem header last.
     */

    fs_clear_sector();

    for (int i = 0; i < 8; i++) {
        disk_sector[i] = (uint8_t)FS_DISK_MAGIC[i];
    }

    fs_put_u32(
        &disk_sector[8],
        FS_DISK_VERSION
    );

    fs_put_u32(
        &disk_sector[12],
        FS_MAX_NODES
    );

    if (!ata_write_sector(FS_HEADER_LBA, disk_sector))
        return 0;

    return 1;
}

/* ============================================================
   FILESYSTEM LOAD
   ============================================================ */

static int fs_load(void)
{
    if (!ata_read_sector(FS_HEADER_LBA, disk_sector))
        return 0;

    for (int i = 0; i < 8; i++) {
        if (disk_sector[i] !=
            (uint8_t)FS_DISK_MAGIC[i])
            return 0;
    }

    if (fs_get_u32(&disk_sector[8]) != FS_DISK_VERSION)
        return 0;

    if (fs_get_u32(&disk_sector[12]) != FS_MAX_NODES)
        return 0;

    for (int i = 0; i < FS_MAX_NODES; i++) {
        uint32_t lba = FS_NODE_LBA(i);

        if (!ata_read_sector(lba, disk_sector))
            return 0;

        for (int j = 0; j < FS_NAME_MAX; j++) {
            nodes[i].name[j] =
                (char)disk_sector[j];
        }

        for (int j = 0; j < 448; j++) {
            nodes[i].contents[j] =
                (char)disk_sector[64 + j];
        }

        if (!ata_read_sector(lba + 1, disk_sector))
            return 0;

        for (int j = 0; j < 64; j++) {
            nodes[i].contents[448 + j] =
                (char)disk_sector[j];
        }

        nodes[i].parent =
            (int)fs_get_u32(&disk_sector[64]);

        nodes[i].used = disk_sector[68];
        nodes[i].is_directory = disk_sector[69];

        nodes[i].content_size =
            fs_get_u32(&disk_sector[70]);

        if (nodes[i].used > 1 ||
            nodes[i].is_directory > 1)
            return 0;

        if (nodes[i].parent < 0 ||
            nodes[i].parent >= FS_MAX_NODES)
            return 0;
    }

    /* Validate root directory. */

    if (!nodes[0].used ||
        !nodes[0].is_directory ||
        nodes[0].parent != 0)
        return 0;

    /* Validate used nodes. */

    for (int i = 1; i < FS_MAX_NODES; i++) {
        if (!nodes[i].used)
            continue;

        if (nodes[i].parent == i)
            return 0;

        if (!nodes[nodes[i].parent].used ||
            !nodes[nodes[i].parent].is_directory)
            return 0;

        int terminated = 0;

        for (int j = 0; j < FS_NAME_MAX; j++) {
            if (nodes[i].name[j] == '\0') {
                terminated = 1;
                break;
            }
        }

        if (!terminated || nodes[i].name[0] == '\0')
            return 0;

        if (nodes[i].is_directory) {
            nodes[i].content_size = 0;
            continue;
        }

        /*
         * Backwards compatibility:
         * Older HALORFS files have no recorded size.
         * Their size is recovered from the null terminator.
         */

        if (nodes[i].content_size == 0) {
            uint32_t length = 0;

            while (length < FS_CONTENT_MAX &&
                   nodes[i].contents[length] != '\0') {
                length++;
            }

            nodes[i].content_size = length;
        }

        if (nodes[i].content_size > FS_CONTENT_MAX)
            return 0;
    }

    current_directory = 0;

    return 1;
}

/* ============================================================
   PATH RESOLUTION
   ============================================================ */

static int fs_find_child(int parent, const char *name)
{
    for (int i = 1; i < FS_MAX_NODES; i++) {
        if (nodes[i].used &&
            nodes[i].parent == parent &&
            fs_equals(nodes[i].name, name))
            return i;
    }

    return -1;
}

static int fs_allocate_node(void)
{
    for (int i = 1; i < FS_MAX_NODES; i++) {
        if (!nodes[i].used)
            return i;
    }

    return -1;
}

static int fs_resolve(const char *path)
{
    if (!path || !path[0])
        return -1;

    int directory =
        path[0] == '/' ? 0 : current_directory;

    unsigned int position = 0;

    while (path[position] == '/')
        position++;

    while (path[position]) {
        char component[FS_NAME_MAX];

        unsigned int length = 0;

        while (path[position] &&
               path[position] != '/') {
            if (length >= FS_NAME_MAX - 1)
                return -1;

            component[length++] = path[position++];
        }

        component[length] = '\0';

        while (path[position] == '/')
            position++;

        if (length == 0)
            continue;

        if (fs_equals(component, "."))
            continue;

        if (fs_equals(component, "..")) {
            if (directory != 0)
                directory = nodes[directory].parent;

            continue;
        }

        int next = fs_find_child(directory, component);

        if (next < 0)
            return -1;

        if (!nodes[next].is_directory && path[position])
            return -1;

        directory = next;
    }

    return directory;
}

/* ============================================================
   NAME VALIDATION
   ============================================================ */

static int fs_valid_name(const char *name)
{
    if (!name || !name[0])
        return 0;

    unsigned int length = fs_strlen(name);

    if (length >= FS_NAME_MAX)
        return 0;

    if (fs_equals(name, ".") ||
        fs_equals(name, ".."))
        return 0;

    for (unsigned int i = 0; i < length; i++) {
        if (name[i] == '/' ||
            name[i] == '\\')
            return 0;
    }

    return 1;
}

/* ============================================================
   NODE CREATION
   ============================================================ */

static int fs_create_node(
    const char *path,
    int is_directory
) {
    if (!path || !path[0])
        return 0;

    char parent_path[FS_CONTENT_MAX];
    char name[FS_NAME_MAX];

    unsigned int length = fs_strlen(path);

    if (length >= FS_CONTENT_MAX)
        return 0;

    int parent = current_directory;
    int last_slash = -1;

    for (unsigned int i = 0; i < length; i++) {
        if (path[i] == '/')
            last_slash = (int)i;
    }

    if (last_slash >= 0) {
        unsigned int name_start =
            (unsigned int)last_slash + 1;

        unsigned int name_length =
            length - name_start;

        if (name_length == 0 ||
            name_length >= FS_NAME_MAX)
            return 0;

        for (unsigned int i = 0; i < name_length; i++) {
            name[i] = path[name_start + i];
        }

        name[name_length] = '\0';

        if (last_slash == 0) {
            fs_copy(
                parent_path,
                "/",
                sizeof(parent_path)
            );
        } else {
            for (int i = 0; i < last_slash; i++) {
                parent_path[i] = path[i];
            }

            parent_path[last_slash] = '\0';
        }

        parent = fs_resolve(parent_path);

        if (parent < 0)
            return 0;
    } else {
        if (length >= FS_NAME_MAX)
            return 0;

        fs_copy(name, path, sizeof(name));
    }

    if (!fs_valid_name(name) ||
        parent < 0 ||
        !nodes[parent].used ||
        !nodes[parent].is_directory)
        return 0;

    if (fs_find_child(parent, name) >= 0)
        return 0;

    int index = fs_allocate_node();

    if (index < 0)
        return 0;

    struct fs_node old_node = nodes[index];

    nodes[index].used = 1;
    nodes[index].is_directory = is_directory;
    nodes[index].parent = parent;

    fs_copy(
        nodes[index].name,
        name,
        FS_NAME_MAX
    );

    nodes[index].content_size = 0;

    fs_zero_memory(
        nodes[index].contents,
        FS_CONTENT_MAX
    );

    if (!fs_save()) {
        nodes[index] = old_node;
        return 0;
    }

    return 1;
}

/* ============================================================
   FILESYSTEM INITIALIZATION
   ============================================================ */

extern void serial_write(const char *text);

int fs_init(void)
{
    serial_write("[FS] Initializing ATA driver...\n");

    uint32_t count = ata_init();

    if (count == 0) {
        serial_write("[FS ERROR] No ATA devices detected.\n");
        return 0;
    }

    serial_write("[FS] ATA device detected.\n");

    if (!ata_is_available()) {
        serial_write("[FS ERROR] ATA unavailable.\n");
        return 0;
    }

    uint32_t sectors = ata_get_sector_count();

    if (sectors < FS_DISK_SECTORS) {
        serial_write("[FS ERROR] Disk is too small.\n");
        return 0;
    }

    serial_write("[FS] Disk capacity check passed.\n");
    serial_write("[FS] Loading HALORFS...\n");

    if (fs_load()) {
        serial_write("[FS] Filesystem loaded successfully.\n");
        return 1;
    }

    serial_write("[FS ERROR] Filesystem header or contents invalid.\n");
    serial_write("[FS] Automatic formatting disabled for diagnostics.\n");

    return 0;
}

/* ============================================================
   PUBLIC DIRECTORY OPERATIONS
   ============================================================ */

int fs_create_dir(const char *name)
{
    return fs_create_node(name, 1);
}

int fs_create_file(const char *name)
{
    return fs_create_node(name, 0);
}

int fs_change_dir(const char *path)
{
    int target = fs_resolve(path);

    if (target < 0 ||
        !nodes[target].is_directory)
        return 0;

    current_directory = target;

    return 1;
}

void fs_list(fs_output_fn output)
{
    if (!output)
        return;

    int found = 0;

    output("\n");

    for (int i = 1; i < FS_MAX_NODES; i++) {
        if (!nodes[i].used ||
            nodes[i].parent != current_directory)
            continue;

        found = 1;

        if (nodes[i].is_directory) {
            output("[DIR]  ");
            output(nodes[i].name);
            output("/\n");
        } else {
            output("[FILE] ");
            output(nodes[i].name);
            output("\n");
        }
    }

    if (!found)
        output("(This directory is empty.)\n");

    output("\n");
}

/* ============================================================
   FILESYSTEM TREE
   ============================================================ */

static void fs_tree_walk(
    int directory,
    unsigned int depth,
    fs_output_fn output
) {
    if (!output || depth >= FS_MAX_NODES)
        return;

    for (int i = 1; i < FS_MAX_NODES; i++) {
        if (!nodes[i].used ||
            nodes[i].parent != directory)
            continue;

        /* Draw indentation. */

        for (unsigned int j = 0; j < depth; j++)
            output("    ");

        if (nodes[i].is_directory) {
            output("[DIR]  ");
            output(nodes[i].name);
            output("/\n");

            fs_tree_walk(
                i,
                depth + 1,
                output
            );
        } else {
            output("[FILE] ");
            output(nodes[i].name);
            output("\n");
        }
    }
}

int fs_tree(const char *path, fs_output_fn output)
{
    if (!output)
        return 0;

    int directory;

    if (!path || !path[0])
        directory = current_directory;
    else
        directory = fs_resolve(path);

    if (directory < 0 ||
        directory >= FS_MAX_NODES ||
        !nodes[directory].used ||
        !nodes[directory].is_directory)
        return 0;

    output("\n");

    if (directory == 0) {
        output("/\n");
    } else {
        output(nodes[directory].name);
        output("/\n");
    }

    fs_tree_walk(directory, 0, output);

    output("\n");

    return 1;
}

/* ============================================================
   CURRENT WORKING DIRECTORY
   ============================================================ */

int fs_getcwd(char *buffer, uint32_t size)
{
    if (!buffer || size < 2 ||
        current_directory < 0 ||
        current_directory >= FS_MAX_NODES)
        return 0;

    int stack[FS_MAX_NODES];

    int count = 0;
    int directory = current_directory;

    while (directory != 0 &&
           count < FS_MAX_NODES) {
        if (!nodes[directory].used ||
            !nodes[directory].is_directory)
            return 0;

        stack[count++] = directory;

        directory = nodes[directory].parent;
    }

    if (directory != 0)
        return 0;

    uint32_t position = 0;

    buffer[position++] = '/';

    while (count > 0) {
        const char *name =
            nodes[stack[--count]].name;

        unsigned int length = fs_strlen(name);

        if (position + length +
            (count ? 1U : 0U) >= size)
            return 0;

        for (unsigned int i = 0; i < length; i++) {
            buffer[position++] = name[i];
        }

        if (count > 0)
            buffer[position++] = '/';
    }

    buffer[position] = '\0';

    return 1;
}

void fs_pwd(fs_output_fn output)
{
    if (!output)
        return;

    char path[FS_CONTENT_MAX];

    if (!fs_getcwd(path, sizeof(path))) {
        output("[path unavailable]\n");
        return;
    }

    output(path);
    output("\n");
}

/* ============================================================
   FILE REMOVAL
   ============================================================ */

int fs_remove(const char *name)
{
    int index = fs_resolve(name);

    if (index <= 0)
        return 0;

    if (nodes[index].is_directory) {
        for (int i = 1; i < FS_MAX_NODES; i++) {
            if (nodes[i].used &&
                nodes[i].parent == index)
                return 0;
        }
    }

    struct fs_node old_node = nodes[index];

    nodes[index].used = 0;
    nodes[index].is_directory = 0;
    nodes[index].parent = 0;

    nodes[index].name[0] = '\0';
    nodes[index].content_size = 0;

    fs_zero_memory(
        nodes[index].contents,
        FS_CONTENT_MAX
    );

    if (!fs_save()) {
        nodes[index] = old_node;
        return 0;
    }

    return 1;
}

/* ============================================================
   BINARY FILE WRITING
   ============================================================ */

int fs_write_binary(
    const char *path,
    const void *data,
    uint32_t size
) {
    if (!path || size > FS_CONTENT_MAX)
        return 0;

    if (size > 0 && !data)
        return 0;

    int index = fs_resolve(path);

    if (index < 0 ||
        nodes[index].is_directory)
        return 0;

    char old_contents[FS_CONTENT_MAX];

    uint32_t old_size =
        nodes[index].content_size;

    for (uint32_t i = 0; i < FS_CONTENT_MAX; i++) {
        old_contents[i] = nodes[index].contents[i];
    }

    fs_zero_memory(
        nodes[index].contents,
        FS_CONTENT_MAX
    );

    const uint8_t *source =
        (const uint8_t *)data;

    for (uint32_t i = 0; i < size; i++) {
        nodes[index].contents[i] =
            (char)source[i];
    }

    nodes[index].content_size = size;

    if (!fs_save()) {
        for (uint32_t i = 0; i < FS_CONTENT_MAX; i++) {
            nodes[index].contents[i] =
                old_contents[i];
        }

        nodes[index].content_size = old_size;

        return 0;
    }

    return 1;
}

/* ============================================================
   BINARY FILE READING
   ============================================================ */

int fs_read_binary(
    const char *path,
    void *buffer,
    uint32_t capacity,
    uint32_t *size
) {
    if (!path || !size)
        return 0;

    int index = fs_resolve(path);

    if (index < 0 ||
        nodes[index].is_directory)
        return 0;

    uint32_t file_size =
        nodes[index].content_size;

    *size = file_size;

    if (capacity < file_size)
        return 0;

    if (file_size > 0 && !buffer)
        return 0;

    uint8_t *destination =
        (uint8_t *)buffer;

    for (uint32_t i = 0; i < file_size; i++) {
        destination[i] =
            (uint8_t)nodes[index].contents[i];
    }

    return 1;
}


/* ============================================================
   FILE COPYING
   ============================================================ */

int fs_copy_file(
    const char *source,
    const char *destination
) {
    if (!source || !destination ||
        !source[0] || !destination[0])
        return 0;

    uint8_t buffer[FS_CONTENT_MAX];
    uint32_t size = 0;

    /* Read source file. */

    if (!fs_read_binary(
        source,
        buffer,
        sizeof(buffer),
        &size
    ))
        return 0;

    /* Check whether destination already exists. */

    int destination_index = fs_resolve(destination);
    int created_destination = 0;

    if (destination_index >= 0) {
        if (nodes[destination_index].is_directory)
            return 0;
    } else {
        /* Create destination file if necessary. */

        if (!fs_create_file(destination))
            return 0;

        created_destination = 1;
    }

    /* Write exact binary contents. */

    if (!fs_write_binary(destination, buffer, size)) {
        if (created_destination)
            fs_remove(destination);

        return 0;
    }

    return 1;
}


/* ============================================================
   FILE MOVING
   ============================================================ */

int fs_move_file(
    const char *source,
    const char *destination
) {
    if (!source || !destination ||
        !source[0] || !destination[0])
        return 0;

    int source_index = fs_resolve(source);

    if (source_index <= 0 ||
        nodes[source_index].is_directory)
        return 0;

    int destination_index = fs_resolve(destination);

    /* Moving a file onto itself is a successful no-op. */

    if (destination_index == source_index)
        return 1;

    /* Copy first so the source remains safe if copying fails. */

    if (!fs_copy_file(source, destination))
        return 0;

    /* Remove the original only after copying succeeds. */

    if (!fs_remove(source))
        return 0;

    return 1;
}


/* ============================================================
   FILE SIZE
   ============================================================ */

int fs_get_file_size(
    const char *path,
    uint32_t *size
) {
    if (!path || !size)
        return 0;

    int index = fs_resolve(path);

    if (index < 0 ||
        nodes[index].is_directory)
        return 0;

    *size = nodes[index].content_size;

    return 1;
}

/* ============================================================
   STRING FILE WRITING
   ============================================================ */

int fs_write(const char *name, const char *contents)
{
    if (!name || !contents)
        return 0;

    uint32_t length = fs_strlen(contents);

    /*
     * Leave room for the string terminator.
     */

    if (length >= FS_CONTENT_MAX)
        return 0;

    return fs_write_binary(
        name,
        contents,
        length
    );
}

/* ============================================================
   STRING FILE READING
   ============================================================ */

const char *fs_read(const char *name)
{
    if (!name)
        return 0;

    int index = fs_resolve(name);

    if (index < 0 ||
        nodes[index].is_directory)
        return 0;

    /*
     * A full 512-byte binary file has no guaranteed
     * null terminator. Do not expose it as a string.
     */

    if (nodes[index].content_size >= FS_CONTENT_MAX)
        return 0;

    nodes[index].contents[
        nodes[index].content_size
    ] = '\0';

    return nodes[index].contents;
}

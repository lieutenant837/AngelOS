#include <stdint.h>

#include "memory/pmm.h"
#include "memory/vmm.h"
#include "memory/heap.h"
#include "interrupts/interrupts.h"
#include "interrupts/pic.h"
#include "interrupts/gdt.h"
#include "drivers/pit.h"
#include "drivers/keyboard.h"
#include "drivers/rtc.h"
#include "drivers/ata.h"
#include "drivers/mouse.h"
#include "drivers/pci.h"
#include "drivers/graphics.h"
#include "drivers/rtl8139.h"
#include "fs/fs.h"
#include "binfmt/aos_format.h"
#include "binfmt/aos_loader.h"
#include "import_blob.h"
#include "process/process.h"
#include "process/scheduler.h"
#include "net/net.h"
#include "net/ethernet.h"
#include "net/ipv4.h"
#include "net/icmp.h"
#include "net/dns.h"
#include "net/tcp.h"
#include "net/netdev.h"
#include "net/discovery.h"
#include "net/driver_manager.h"
#include "net/dhcp.h"
#include "crypto/sha256.h"
#include "crypto/sha512.h"
#include "crypto/x25519.h"
#include "crypto/ed25519.h"
#include "crypto/cert.h"
#include "crypto/hmac.h"
#include "crypto/rng.h"
#include "crypto/hkdf.h"
#include "crypto/chacha20.h"
#include "crypto/poly1305.h"
#include "crypto/aead.h"

extern char __kernel_start[];
extern char __kernel_end[];

#define COM1 0x3F8
static int graphical_console_active;


#define SHELL_INPUT_SIZE 128
static void shell_redraw_line(const char *line, uint64_t length, uint64_t cursor);
/* ANGEL_SELECTION_PATCH */
#define ANGEL_CLIPBOARD_SIZE 4096
static char angel_clipboard[ANGEL_CLIPBOARD_SIZE];
static uint64_t shell_sel_anchor, shell_sel_end;
static int shell_sel_active;
static uint8_t angel_mouse_left_was_down;

static void shell_selection_clear(void)
{
    shell_sel_active = 0;
    shell_sel_anchor = shell_sel_end = 0;
}

static void shell_selection_normalize(uint64_t *a, uint64_t *b)
{
    *a = shell_sel_anchor;
    *b = shell_sel_end;
    if (*a > *b) { uint64_t t = *a; *a = *b; *b = t; }
}

static void shell_selection_copy(const char *line)
{
    uint64_t a, b;
    if (!shell_sel_active) return;
    shell_selection_normalize(&a, &b);
    if (b > SHELL_INPUT_SIZE - 1) b = SHELL_INPUT_SIZE - 1;
    uint64_t n = b - a;
    if (n >= sizeof(angel_clipboard)) n = sizeof(angel_clipboard) - 1;
    for (uint64_t i = 0; i < n; i++) angel_clipboard[i] = line[a + i];
    angel_clipboard[n] = '\0';
}

static void shell_selection_delete(char *line, uint64_t *length, uint64_t *cursor)
{
    uint64_t a, b;
    if (!shell_sel_active) return;
    shell_selection_normalize(&a, &b);
    if (b > *length) b = *length;
    for (uint64_t i = b; i < *length; i++) line[a + i - b] = line[i];
    *length -= b - a;
    *cursor = a;
    line[*length] = '\0';
    shell_selection_clear();
}

static void shell_selection_paste(char *line, uint64_t *length, uint64_t *cursor)
{
    if (shell_sel_active) shell_selection_delete(line, length, cursor);
    for (uint64_t i = 0; angel_clipboard[i] && *length < SHELL_INPUT_SIZE - 1; i++) {
        if (angel_clipboard[i] < 32 || angel_clipboard[i] > 126) continue;
        for (uint64_t j = *length; j > *cursor; j--) line[j] = line[j - 1];
        line[*cursor] = angel_clipboard[i];
        (*length)++;
        (*cursor)++;
    }
    line[*length] = '\0';
}

static uint64_t shell_word_left(const char *line, uint64_t cursor)
{
    while (cursor && line[cursor - 1] == ' ') cursor--;
    while (cursor && line[cursor - 1] != ' ') cursor--;
    return cursor;
}

static uint64_t shell_word_right(const char *line, uint64_t length, uint64_t cursor)
{
    while (cursor < length && line[cursor] == ' ') cursor++;
    while (cursor < length && line[cursor] != ' ') cursor++;
    return cursor;
}

static void shell_selection_redraw(char *line, uint64_t length, uint64_t cursor)
{
    shell_redraw_line(line, length, cursor);
}

#define SHELL_HISTORY_SIZE 16
#define SHELL_ALIAS_COUNT 8
#define SHELL_ALIAS_NAME_SIZE 32
#define SHELL_MAX_ARGUMENTS 16
static int shell_last_status = 0;
#define SHELL_STATUS_SUCCESS 0
#define SHELL_STATUS_FAILURE 1

static void shell_fs_list_output(const char *text);
static void shell_fs_pwd_output(const char *text);

/* =========================================
   SERIAL DRIVER
   ========================================= */

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outw(uint16_t port, uint16_t value)
{
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint16_t inw(uint16_t port)
{
    uint16_t value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static struct aos_loaded_image aos_current_image = {0};

static void serial_init(void)
{
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x03);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
}


void serial_write_char(char c)
{
    while ((inb(COM1 + 5) & 0x20) == 0)
        __asm__ volatile ("pause");

    outb(COM1, (uint8_t)c);

    if (graphical_console_active && graphics_is_initialized())
        graphics_console_putchar(c);
}

void serial_write(const char *text)
{
    if (text == 0)
        return;

    while (*text)
    {
        serial_write_char(*text);
        text++;
    }
}


void serial_write_hex(uint64_t value)
{
    static const char digits[] = "0123456789ABCDEF";

    serial_write("0x");

    for (int i = 60; i >= 0; i -= 4)
        serial_write_char(digits[(value >> i) & 0xF]);
}


static void serial_write_number(uint64_t value)
{
    char buffer[21];
    uint32_t position = 0;

    if (value == 0) {
        serial_write("0");
        return;
    }

    while (value > 0 && position < sizeof(buffer)) {
        buffer[position++] = '0' + (value % 10);
        value /= 10;
    }

    while (position > 0) {
        char character[2] = { buffer[--position], '\0' };
        serial_write(character);
    }
}


static void kernel_halt(void)
{
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

/* =========================================
   LIMINE REQUESTS
   ========================================= */

struct limine_rsdp_response {
    uint64_t revision;
    uint64_t address;
};

__attribute__((used, section(".limine_requests"), aligned(8)))
static volatile struct limine_framebuffer_request framebuffer_request = {
    .id = {
        0xc7b1dd30df4c8b88,
        0x0a82e883a194f07b,
        0x9d5827dcd881dd75,
        0xa3148604f6fab11b
    },
    .revision = 0,
    .response = 0
};

struct limine_rsdp_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_rsdp_response *response;
};

__attribute__((used, section(".limine_requests_start"), aligned(8)))
static volatile uint64_t limine_start_marker[] = {
    0xf6b8f4b39de7d1ae,
    0xfab91a6940fcb9cf,
    0x785c6ed015d3e316,
    0x181e920a7852b9d9
};

__attribute__((used, section(".limine_requests"), aligned(8)))
static volatile uint64_t limine_base_revision[] = {
    0xf9562b2d5c95a6c8,
    0x6a7b384944536bdc,
    3
};

__attribute__((used, section(".limine_requests"), aligned(8)))
static volatile struct limine_memmap_request memmap_request = {
    .id = {
        0xc7b1dd30df4c8b88,
        0x0a82e883a194f07b,
        0x67cf3d9d378a806f,
        0xe304acdfc50c3c62
    },
    .revision = 0,
    .response = 0
};

__attribute__((used, section(".limine_requests"), aligned(8)))
static volatile struct limine_kernel_address_request kernel_address_request = {
    .id = {
        0xc7b1dd30df4c8b88,
        0x0a82e883a194f07b,
        0x71ba76863cc55f63,
        0xb2644a48c516a487
    },
    .revision = 0,
    .response = 0
};

__attribute__((used, section(".limine_requests"), aligned(8)))
static volatile struct limine_hhdm_request hhdm_request = {
    .id = {
        0xc7b1dd30df4c8b88,
        0x0a82e883a194f07b,
        0x48dcf1cb8ad2b852,
        0x63984e959a98244b
    },
    .revision = 0,
    .response = 0
};

__attribute__((used, section(".limine_requests"), aligned(8)))
static volatile struct limine_rsdp_request rsdp_request = {
    .id = {
        0xc7b1dd30df4c8b88,
        0x0a82e883a194f07b,
        0xc5e77b6b397e7b43,
        0x27637845accdcf3c
    },
    .revision = 0,
    .response = 0
};

__attribute__((used, section(".limine_requests_end"), aligned(8)))
static volatile uint64_t limine_end_marker[] = {
    0xadc0e0531bb10d03,
    0x9572709f31764c62
};

/* =========================================
   SHELL STRING UTILITIES
   ========================================= */

static int shell_equals(const char *a, const char *b)
{
    while (*a && *b) {
        if (*a != *b)
            return 0;
        a++;
        b++;
    }

    return *a == '\0' && *b == '\0';
}

static int shell_starts_with(const char *text, const char *prefix)
{
    while (*prefix) {
        if (*text != *prefix)
            return 0;
        text++;
        prefix++;
    }

    return 1;
}

static uint64_t shell_string_length(const char *text)
{
    uint64_t length = 0;

    while (text[length])
        length++;

    return length;
}

static void shell_string_copy(char *destination, const char *source)
{
    uint64_t i = 0;

    while (source[i] && i < SHELL_INPUT_SIZE - 1) {
        destination[i] = source[i];
        i++;
    }

    destination[i] = '\0';
}

static int shell_string_equals(const char *a, const char *b)
{
    if (a == 0 || b == 0)
        return 0;

    while (*a && *b) {
        if (*a != *b)
            return 0;

        a++;
        b++;
    }

    return *a == *b;
}

static void shell_print_prompt(void)
{
    char cwd[FS_CONTENT_MAX];

    serial_write("\033[36muser@aos\033[0m:");
    serial_write("\033[34m");

    if (fs_getcwd(cwd, sizeof(cwd))) {
        serial_write(cwd);
    } else {
        serial_write("/");
    }

    serial_write("\033[0m > ");
}

/* =========================================
   COMMAND HISTORY
   ========================================= */

static char command_history[SHELL_HISTORY_SIZE][SHELL_INPUT_SIZE];
static uint32_t history_count = 0;
static uint32_t history_position = 0;
static char history_draft[SHELL_INPUT_SIZE];

static void shell_history_save(const char *command)
{
    if (!command[0])
        return;

    if (history_count > 0 &&
        shell_equals(command_history[history_count - 1], command))
        return;

    if (history_count == SHELL_HISTORY_SIZE) {
        for (uint32_t i = 1; i < SHELL_HISTORY_SIZE; i++)
            shell_string_copy(command_history[i - 1], command_history[i]);

        history_count--;
    }

    shell_string_copy(command_history[history_count], command);
    history_count++;
}

static void shell_history_up(char *line)
{
    if (history_count == 0 || history_position == 0)
        return;

    if (history_position == history_count)
        shell_string_copy(history_draft, line);

    history_position--;
    shell_string_copy(line, command_history[history_position]);
}

static void shell_history_down(char *line)
{
    if (history_position >= history_count)
        return;

    history_position++;

    if (history_position == history_count)
        shell_string_copy(line, history_draft);
    else
        shell_string_copy(line, command_history[history_position]);
}

/* =========================================
   TERMINAL LINE EDITOR
   ========================================= */

static void shell_print_cursor_left(uint64_t count)
{
    if (count == 0)
        return;

    serial_write("\033[");
    serial_write_number(count);
    serial_write("D");
}



static void shell_redraw_line(
    const char *line,
    uint64_t length,
    uint64_t cursor
)
{
    serial_write("\r");
    shell_print_prompt();

    for (uint64_t i = 0; i < length; i++)
    {
        char character[2] = { line[i], '\0' };
        serial_write(character);
    }

    serial_write("\033[K");
    shell_print_cursor_left(length - cursor);

}



static void shell_insert_character(
    char *line,
    uint64_t *length,
    uint64_t *cursor,
    char character
)
{
    if (*length >= SHELL_INPUT_SIZE - 1)
        return;

    for (uint64_t i = *length; i > *cursor; i--)
        line[i] = line[i - 1];

    line[*cursor] = character;
    (*length)++;
    (*cursor)++;
    line[*length] = '\0';

    shell_redraw_line(line, *length, *cursor);
}

static void shell_backspace(
    char *line,
    uint64_t *length,
    uint64_t *cursor
)
{
    if (*cursor == 0)
        return;

    for (uint64_t i = *cursor; i < *length; i++)
        line[i - 1] = line[i];

    (*cursor)--;
    (*length)--;
    line[*length] = '\0';

    shell_redraw_line(line, *length, *cursor);
}

static void shell_delete(
    char *line,
    uint64_t *length,
    uint64_t cursor
)
{
    if (cursor >= *length)
        return;

    for (uint64_t i = cursor; i < *length; i++)
        line[i] = line[i + 1];

    (*length)--;

    shell_redraw_line(line, *length, cursor);
}

/* =========================================
   TAB COMPLETION
   ========================================= */

static const char *shell_commands[] = {
    "help", "clear", "info", "version", "uptime",
    "date", "time", "memory", "echo", "alias",
    "unalias", "reboot", "shutdown",
    "crdir", "list", "sdir", "crf", "src",
    "write", "rm", "pwd", "disk", "diskread", "diskwrite",
    "diskinfo", "diskverify", "diskflush", "diskbench",
    "partitions",
    "aosinfo", "aoscheck",
    "aostest", "aosload","aosunload", "aosloaded", "tree", "copy", "move", "net", "callurl", "rng", "crypto"
};

#define SHELL_COMMAND_COUNT \
    (sizeof(shell_commands) / sizeof(shell_commands[0]))

static void shell_tab_complete(
    char *line,
    uint64_t *length,
    uint64_t *cursor
)
{
    for (uint64_t i = 0; i < *cursor; i++) {
        if (line[i] == ' ' || line[i] == '\t')
            return;
    }

    const char *match = 0;
    uint32_t matches = 0;

    for (uint32_t i = 0; i < SHELL_COMMAND_COUNT; i++) {
        if (shell_starts_with(shell_commands[i], line)) {
            match = shell_commands[i];
            matches++;
        }
    }

    if (matches == 0)
        return;

    if (matches == 1) {
        uint64_t command_length = shell_string_length(match);

        if (command_length >= SHELL_INPUT_SIZE - 1)
            return;

        for (uint64_t i = 0; i < command_length; i++)
            line[i] = match[i];

        *length = command_length;
        *cursor = command_length;

        if (*length < SHELL_INPUT_SIZE - 1) {
            line[*length] = ' ';
            (*length)++;
            (*cursor)++;
        }

        line[*length] = '\0';
        shell_redraw_line(line, *length, *cursor);
        return;
    }

    serial_write("\r\n");

    for (uint32_t i = 0; i < SHELL_COMMAND_COUNT; i++) {
        if (shell_starts_with(shell_commands[i], line)) {
            serial_write(shell_commands[i]);
            serial_write("    ");
        }
    }

    serial_write("\r\n");
    shell_redraw_line(line, *length, *cursor);
}

/* =========================================
   SHELL COMMANDS
   ========================================= */

static void shell_fs_commands_help(void);

static void shell_help(void)
{
    serial_write("\n");
    serial_write("========== AngelOS Shell 1.6 ==========\n\n");
    serial_write("help       - Show available commands\n");
    serial_write("clear      - Clear terminal\n");
    serial_write("info       - System information\n");
    serial_write("crypto test - Run cryptographic self-tests\\n");
    serial_write("crypto sha512-test - Run SHA-512 known-answer tests\\n");
    serial_write("crypto x25519-test - Run RFC 7748 key exchange tests\\n");
    serial_write("crypto cert-test - Run AngelOS certificate tests\\n");
    serial_write("crypto hmac-test - Run HMAC-SHA256 self-tests\n");
    serial_write("crypto poly1305-test - Run Poly1305 RFC self-tests\n");
    serial_write("crypto aead-test - Run ChaCha20-Poly1305 AEAD tests\n");
    serial_write("rng status - Show secure RNG status\n");
    serial_write("rng test   - Run HMAC-DRBG known-answer tests\n");
    serial_write("rng bytes N - Generate 1-64 secure random bytes\n");
    serial_write("version    - Show version\n");
    serial_write("uptime     - Show system uptime\n");
    serial_write("date       - Show hardware date\n");
    serial_write("time       - Show hardware time\n");
    serial_write("memory     - Show memory statistics\n");
    serial_write("echo       - Print text\n");
    serial_write("alias      - Create/list aliases\n");
    serial_write("unalias    - Remove an alias\n");
    serial_write("reboot     - Restart AngelOS\n");
    serial_write("shutdown   - Shut down using ACPI\n");
    serial_write("pci           - List detected PCI devices\n");
    serial_write("aosinfo <file>  - Display AEF/HLE information\n");
    serial_write("aoscheck <file> - Validate an AEF/HLE executable\n");
    serial_write("aostest         - Run executable format self-tests\n");
    serial_write("import <file>   - Import embedded AEF/HLE file\n");
    serial_write("tree            - Display directory hierarchy");

    shell_fs_commands_help();
    serial_write("\nDisk commands:\n");
    serial_write("disk                 - List detected ATA disks\n");
    serial_write("diskread <dev> <lba> - Read one sector\n");
serial_write("diskinfo <dev> - Show disk information\n");
serial_write("diskverify <dev> <lba> <count> - Test sector reads\n");
serial_write("diskflush <dev> - Flush disk cache\n");
serial_write("diskbench <dev> <lba> <count> - Read benchmark\n");
    serial_write("partitions <dev> - List GPT partitions\n");

    serial_write("\nNetwork commands:\n");
    serial_write("callurl <host> [/path] - Fetch a webpage over HTTP\n");
    serial_write("net          - Network management\n");
    serial_write("net stats    - Display network statistics\n");
    serial_write("net arp      - Resolve the default gateway MAC\n");
    serial_write("net hw       - Show RTL8139 hardware registers\n");
    serial_write("net ping <ip> / <hostname> -  Ping a designated IP or hostname\n");
    serial_write("net info - Display network information\n");
    serial_write("net dns <hostname> - Resolve a hostname to an IP address\n");
    serial_write("net devices - List registered network devices\n");
    serial_write("net adapters - List network adapters\n");
    serial_write("net status - Display network status\n");
    serial_write("net use <index> - Select the default adapter\n");
    serial_write("net scan     - Discover PCI network controllers\n");
    serial_write("net hardware - Show detailed network hardware information\n");
    serial_write("  net drivers - List registered network drivers\n");
    serial_write("  net probe   - Probe network hardware\n");

    serial_write("\nKeyboard shortcuts:\n");
    serial_write("UP/DOWN    - Command history\n");
    serial_write("LEFT/RIGHT - Move cursor\n");
    serial_write("HOME/END   - Move to line beginning/end\n");
    serial_write("DELETE     - Delete character\n");
    serial_write("TAB        - Complete command\n");
    serial_write("\n========================================\n\n");
}

static void shell_info(void)
{
    serial_write("\n");
    serial_write("====================================\n");
    serial_write("             AngelOS                \n");
    serial_write("====================================\n");
    serial_write("Operating System: AngelOS\n");
    serial_write("Kernel: HaloRoot\n");
    serial_write("Version: 1.6\n");
    serial_write("Architecture: x86-64\n");
    serial_write("Bootloader: Limine\n");
    serial_write("Terminal: AngelOS Shell\n");
    serial_write("Filesystem: ATA disk-backed filesystem\n");
    serial_write("Disk driver: ATA PIO\n");
    serial_write("====================================\n\n");

}

static void shell_version(void)
{
    serial_write("\nAngelOS 1.6\n");
    serial_write("HaloRoot Kernel 1.6\n\n");
}

static void shell_uptime(void)
{
    uint64_t ticks = pit_get_ticks();

    serial_write("\nSystem uptime: ");
    serial_write_number(ticks / 100);
    serial_write(" seconds\n\n");
}

static void shell_date(void)
{
    struct rtc_datetime dt;

    if (!rtc_get_datetime(&dt)) {
        serial_write("\n[RTC] Unable to read hardware date.\n\n");
        return;
    }

    serial_write("\nDate: ");
    serial_write_number(dt.year);
    serial_write_char('-');

    if (dt.month < 10)
        serial_write_char('0');

    serial_write_number(dt.month);
    serial_write_char('-');

    if (dt.day < 10)
        serial_write_char('0');

    serial_write_number(dt.day);
    serial_write("\n\n");
}

static void shell_time(void)
{
    struct rtc_datetime dt;

    if (!rtc_get_datetime(&dt)) {
        serial_write("\n[RTC] Unable to read hardware time.\n\n");
        return;
    }

    serial_write("\nTime: ");

    if (dt.hour < 10)
        serial_write_char('0');

    serial_write_number(dt.hour);
    serial_write_char(':');

    if (dt.minute < 10)
        serial_write_char('0');

    serial_write_number(dt.minute);
    serial_write_char(':');

    if (dt.second < 10)
        serial_write_char('0');

    serial_write_number(dt.second);
    serial_write("\n\n");
}

static void shell_memory(void)
{
    serial_write("\n========== PHYSICAL MEMORY ==========\n");

    serial_write("Total managed pages: ");
    serial_write_hex(pmm_get_total_pages());
    serial_write("\n");

    serial_write("Used pages:          ");
    serial_write_hex(pmm_get_used_pages());
    serial_write("\n");

    serial_write("Free pages:          ");
    serial_write_hex(pmm_get_free_pages());
    serial_write("\n");

    serial_write("Allocations:         ");
    serial_write_hex(pmm_get_allocation_count());
    serial_write("\n");

    serial_write("Releases:            ");
    serial_write_hex(pmm_get_release_count());
    serial_write("\n");

    serial_write("\n============= KERNEL HEAP ===========\n");

    serial_write("Heap pages:          ");
    serial_write_hex(heap_get_page_count());
    serial_write("\n");

    serial_write("Free blocks:         ");
    serial_write_hex(heap_get_free_block_count());
    serial_write("\n");

    serial_write("=====================================\n\n");
}

static void shell_clear(void)
{
    serial_write("\033[2J\033[H");
}

/* =========================================
   ALIASES
   ========================================= */

struct shell_alias {
    char name[SHELL_ALIAS_NAME_SIZE];
    char command[SHELL_INPUT_SIZE];
};

static struct shell_alias aliases[SHELL_ALIAS_COUNT];
static uint32_t alias_count = 0;

static int shell_find_alias(const char *name)
{
    for (uint32_t i = 0; i < alias_count; i++) {
        if (shell_equals(aliases[i].name, name))
            return (int)i;
    }

    return -1;
}

static void shell_list_aliases(void)
{
    serial_write("\n========== ALIASES ==========\n");

    if (alias_count == 0)
        serial_write("No aliases defined.\n");

    for (uint32_t i = 0; i < alias_count; i++) {
        serial_write(aliases[i].name);
        serial_write(" = ");
        serial_write(aliases[i].command);
        serial_write("\n");
    }

    serial_write("=============================\n\n");
}

static void shell_create_alias(const char *name, const char *command)
{
    if (!name || !*name || !command || !*command) {
        serial_write("\nUsage: alias name=command\n\n");
        return;
    }

    uint32_t name_length = 0;

    while (name[name_length]) {
        char c = name[name_length];

        if (!((c >= 'a' && c <= 'z') ||
              (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') ||
              c == '_' || c == '-')) {
            serial_write("\nInvalid alias name.\n\n");
            return;
        }

        name_length++;

        if (name_length >= SHELL_ALIAS_NAME_SIZE) {
            serial_write("\nAlias name too long.\n\n");
            return;
        }
    }

    int index = shell_find_alias(name);

    if (index < 0) {
        if (alias_count >= SHELL_ALIAS_COUNT) {
            serial_write("\nMaximum aliases reached.\n\n");
            return;
        }

        index = (int)alias_count++;
    }

    for (uint32_t i = 0; i <= name_length; i++)
        aliases[index].name[i] = name[i];

    shell_string_copy(aliases[index].command, command);

    serial_write("\nAlias created: ");
    serial_write(name);
    serial_write(" = ");
    serial_write(aliases[index].command);
    serial_write("\n\n");
}

static void shell_remove_alias(const char *name)
{
    int index = shell_find_alias(name);

    if (index < 0) {
        serial_write("\nAlias not found.\n\n");
        return;
    }

    for (uint32_t i = (uint32_t)index; i + 1 < alias_count; i++)
        aliases[i] = aliases[i + 1];

    alias_count--;

    serial_write("\nAlias removed.\n\n");
}

/* =========================================
   ARGUMENT PARSER
   ========================================= */

static int shell_parse_arguments(
    char *text,
    char *argv[],
    int capacity
)
{
    if (!text || !argv || capacity <= 0)
        return 0;

    int argc = 0;
    char *read = text;
    char *write = text;

    while (*read && argc < capacity)
    {
        /* Skip whitespace */
        while (*read == ' ' || *read == '\t')
            read++;

        if (!*read)
            break;

        /* Start a new argument */
        argv[argc++] = write;

        char quote = 0;

        while (*read)
        {
            char c = *read;

            /* Handle quoted arguments */
            if (quote)
            {
                read++;

                if (c == quote)
                {
                    quote = 0;
                }
                else if (c == '\\' && *read == quote)
                {
                    *write++ = *read++;
                }
                else
                {
                    *write++ = c;
                }
            }
            /* Start quoted section */
            else if (c == '"' || c == '\'')
            {
                quote = c;
                read++;
            }
            /* End of argument */
            else if (c == ' ' || c == '\t')
            {
                read++;
                break;
            }
            /* Normal character */
            else
            {
                *write++ = c;
                read++;
            }
        }

        /* Null-terminate argument */
        *write++ = '\0';
    }

    return argc;
}


/* =========================================
   FILESYSTEM COMMANDS
   ========================================= */

static void shell_fs_commands_help(void)
{
    serial_write("crdir <name>        - Create a directory\n");
    serial_write("list                - List current directory\n");
    serial_write("sdir <path>         - Change directory\n");
    serial_write("crf <name>          - Create a file\n");
    serial_write("src <name>          - Display file contents\n");
    serial_write("write <name> <text> - Write text to a file\n");
    serial_write("rm <name>           - Remove file or empty directory\n");
    serial_write("pwd                 - Show current directory\n");
    serial_write("copy <source> <destination> - Copies a file to another destination\n");
    serial_write("move <source> <destination> - Moves a file to a different destination");
}


static int shell_fs_create_dir(const char *name)
{
    if (!name || !name[0]) {
        serial_write("\nUsage: crdir <name>\n\n");
        return 0;
    }

    if (fs_create_dir(name)) {
        serial_write("\n[FS] Directory created: ");
        serial_write(name);
        serial_write("\n\n");
        return 1;
    }

    serial_write("\n[FS] Could not create directory.\n");
    serial_write("[FS] It may already exist or the filesystem may be full.\n\n");
    return 0;
}

static int shell_fs_create_file(const char *name)
{
    if (!name || !name[0]) {
        serial_write("\nUsage: crf <name>\n\n");
        return 0;
    }

    if (fs_create_file(name)) {
        serial_write("\n[FS] File created: ");
        serial_write(name);
        serial_write("\n\n");
        return 1;
    }

    serial_write("\n[FS] Could not create file.\n");
    serial_write("[FS] It may already exist or the filesystem may be full.\n\n");
    return 0;
}

static int shell_fs_change_dir(const char *path)
{
    if (!path || !path[0]) {
        serial_write("\nUsage: sdir <path>\n\n");
        return 0;
    }

    if (fs_change_dir(path)) {
        serial_write("\n[FS] Current directory changed.\n\n");
        return 1;
    }

    serial_write("\n[FS] Directory not found.\n\n");
    return 0;
}

static int shell_fs_read(const char *name)
{
    if (!name || !name[0]) {
        serial_write("\nUsage: src <filename>\n\n");
        return 0;
    }

    const char *contents = fs_read(name);

    if (!contents) {
        serial_write("\n[FS] File not found.\n\n");
        return 0;
    }

    serial_write("\n");

    if (!contents[0]) {
        serial_write("[Empty file]\n");
    } else {
        serial_write(contents);

        if (contents[shell_string_length(contents) - 1] != '\n')
            serial_write("\n");
    }

    serial_write("\n");
    return 1;
}

static int shell_fs_write(const char *name, const char *contents)
{
    if (!name || !name[0] || !contents) {
        serial_write("\nUsage: write <filename> <text>\n\n");
        return 0;
    }

    if (fs_write(name, contents)) {
        serial_write("\n[FS] File written successfully.\n\n");
        return 1;
    }

    serial_write("\n[FS] Could not write to file.\n");
    serial_write("[FS] Check that the file exists and the content fits.\n\n");
    return 0;
}

static int shell_fs_remove(const char *name)
{
    if (!name || !name[0]) {
        serial_write("\nUsage: rm <name>\n\n");
        return 0;
    }

    if (fs_remove(name)) {
        serial_write("\n[FS] Removed: ");
        serial_write(name);
        serial_write("\n\n");
        return 1;
    }

    serial_write("\n[FS] Could not remove item.\n");
    serial_write("[FS] It may not exist, or the directory may not be empty.\n\n");
    return 0;
}


/* =========================================
   ATA DISK SHELL COMMANDS
   ========================================= */

static int shell_parse_u32(const char *text, uint32_t *value)
{
    if (!text || !text[0] || !value)
        return 0;

    uint32_t result = 0;

    for (uint32_t i = 0; text[i]; i++) {
        if (text[i] < '0' || text[i] > '9')
            return 0;

        uint32_t digit = (uint32_t)(text[i] - '0');

        if (result > (UINT32_MAX - digit) / 10)
            return 0;

        result = result * 10 + digit;
    }

    *value = result;
    return 1;
}

static void serial_write_hex_byte(uint8_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    serial_write_char(digits[(value >> 4) & 0x0F]);
    serial_write_char(digits[value & 0x0F]);
}

static void shell_disk_list(void)
{
    uint32_t count = ata_get_device_count();

    serial_write("\n========== ATA DISKS ==========\n");

    if (count == 0) {
        serial_write("No supported ATA disks detected.\n");
        serial_write("This driver requires a legacy IDE-compatible controller.\n");
        serial_write("===============================\n\n");
        return;
    }

    for (uint32_t i = 0; i < count; i++) {
        const struct ata_device_info *device = ata_get_device(i);

        if (!device)
            continue;

        serial_write("Device ");
        serial_write_number(i);
        serial_write(": ");

        if (device->channel == 0)
            serial_write("Primary ");
        else
            serial_write("Secondary ");

        serial_write(device->drive == 0 ? "Master\n" : "Slave\n");
        serial_write("  Model: ");
        serial_write(device->model);
        serial_write("\n  Sectors (LBA28): ");
        serial_write_number(device->sectors);
        serial_write("\n  Capacity: ");
        serial_write_number(device->sectors / 2048);
        serial_write(" MiB\n");
    }

    serial_write("===============================\n\n");
}


static int shell_parse_u64(const char *str, uint64_t *value)
{
    if (!str || !*str || !value)
        return 0;

    uint64_t result = 0;

    for (const char *p = str; *p; p++) {
        if (*p < '0' || *p > '9')
            return 0;

        uint64_t digit = (uint64_t)(*p - '0');

        if (result > (UINT64_MAX - digit) / 10)
            return 0;

        result = result * 10 + digit;
    }

    *value = result;
    return 1;
}

static void serial_write_u64(uint64_t value)
{
    char buffer[21];
    int i = 0;

    if (value == 0) {
        serial_write_char('0');
        return;
    }

    while (value > 0) {
        buffer[i++] = (char)('0' + (value % 10));
        value /= 10;
    }

    while (i > 0)
        serial_write_char(buffer[--i]);
}


static void shell_disk_write(uint32_t device_index, uint64_t lba,
                             uint8_t value)
{
    const struct ata_device_info *device =
        ata_get_device(device_index);

    if (!device) {
        serial_write("[DISKWRITE] Invalid device.\n");
        return;
    }

    if (lba >= device->sectors) {
        serial_write("[DISKWRITE] LBA is outside the device capacity.\n");
        return;
    }

    if (lba >= 0x10000000ULL && !device->supports_lba48) {
        serial_write("[DISKWRITE] Device does not support LBA48.\n");
        return;
    }

    uint16_t expected[256];
    uint16_t actual[256];

    uint16_t pattern = (uint16_t)value |
                       ((uint16_t)value << 8);

    for (int i = 0; i < 256; i++) {
        expected[i] = pattern;
        actual[i] = 0;
    }

    serial_write("[DISKWRITE] Writing device ");
    serial_write_u64((uint64_t)device_index);
    serial_write(", LBA ");
    serial_write_u64(lba);
    serial_write("...\n");

    if (!ata_write_sector_device64(
            (uint8_t)device_index, lba, expected)) {
        serial_write("[DISKWRITE] Write failed.\n");
        return;
    }

    serial_write("[DISKWRITE] Reading sector back...\n");

    if (!ata_read_sector_device64(
            (uint8_t)device_index, lba, actual)) {
        serial_write("[DISKWRITE] Read-back failed.\n");
        return;
    }

    for (int i = 0; i < 256; i++) {
        if (actual[i] != expected[i]) {
            serial_write("[DISKWRITE] Verification FAILED at word ");
            serial_write_u64((uint64_t)i);
            serial_write(".\n");
            return;
        }
    }

    serial_write("[DISKWRITE] Write successful.\n");
    serial_write("[DISKWRITE] Read-back verification PASSED.\n");
}

static void shell_disk_read(uint32_t device_index, uint64_t lba)
{
    const struct ata_device_info *device = ata_get_device(device_index);

    if (!device) {
        serial_write("\n[ATA] Invalid device index. Use 'disk' to list disks.\n\n");
        return;
    }

    if (lba >= device->sectors) {
        serial_write("\n[ATA] LBA is outside the supported disk range.\n\n");
        return;
    }

    uint16_t sector[256];

    serial_write("\n[ATA] Reading device ");
    serial_write_number(device_index);
    serial_write(", LBA ");
    serial_write_u64(lba);
    serial_write("...\n");

    if (!ata_read_sector_device64((uint8_t)device_index, lba, sector)) {
        serial_write("[ATA] Sector read failed.\n\n");
        return;
    }

    const uint8_t *bytes = (const uint8_t *)sector;

    for (uint32_t offset = 0; offset < 512; offset += 16) {
        serial_write("  ");
        serial_write_number(offset);
        serial_write(": ");

        for (uint32_t i = 0; i < 16; i++) {
            serial_write_hex_byte(bytes[offset + i]);
            serial_write_char(' ');
        }

        serial_write("\n");
    }

    serial_write("[ATA] Sector read completed (read-only).\n\n");
}


/* =========================================
   GPT PARTITION SUPPORT
   ========================================= */

static uint32_t gpt_u32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t gpt_u64(const uint8_t *p)
{
    return (uint64_t)gpt_u32(p) |
           ((uint64_t)gpt_u32(p + 4) << 32);
}

static int gpt_guid_is_zero(const uint8_t *guid)
{
    for (uint32_t i = 0; i < 16; i++)
        if (guid[i])
            return 0;

    return 1;
}

static void gpt_print_guid(const uint8_t *g)
{
    static const uint8_t order[16] = {
        3, 2, 1, 0, 5, 4, 7, 6,
        8, 9, 10, 11, 12, 13, 14, 15
    };

    for (uint32_t i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            serial_write_char('-');

        serial_write_hex_byte(g[order[i]]);
    }
}

static void shell_partitions(uint32_t device_index)
{
    const struct ata_device_info *device =
        ata_get_device(device_index);

    if (!device) {
        serial_write("Invalid disk index.\n");
        return;
    }

    uint16_t sector[256];

    if (device->sectors < 2 ||
        !ata_read_sector_device64((uint8_t)device_index, 1, sector)) {
        serial_write("Unable to read GPT header.\n");
        return;
    }

    const uint8_t *header = (const uint8_t *)sector;

    if (header[0] != 'E' || header[1] != 'F' ||
        header[2] != 'I' || header[3] != ' ' ||
        header[4] != 'P' || header[5] != 'A' ||
        header[6] != 'R' || header[7] != 'T') {
        serial_write("No GPT header found on this disk.\n");
        return;
    }

    uint32_t header_size = gpt_u32(header + 12);
    uint64_t current_lba = gpt_u64(header + 24);
    uint64_t entries_lba = gpt_u64(header + 72);
    uint32_t entry_count = gpt_u32(header + 80);
    uint32_t entry_size = gpt_u32(header + 84);

    if (header_size < 92 || header_size > 512 ||
        current_lba != 1 || entry_size != 128 ||
        entry_count == 0 || entries_lba >= device->sectors) {
        serial_write("GPT header contains unsupported or invalid fields.\n");
        return;
    }

    uint32_t shown = entry_count;
    if (shown > 128)
        shown = 128;

    uint64_t entry_sectors = ((uint64_t)shown * 128 + 511) / 512;

    if (entry_sectors > device->sectors - entries_lba) {
        serial_write("GPT partition table is outside disk bounds.\n");
        return;
    }

    serial_write("\n========== GPT PARTITIONS ==========\n");
    serial_write("Disk: ");
    serial_write_u64(device_index);
    serial_write("\nPartition entries: ");
    serial_write_u64(entry_count);
    serial_write("\n\n");

    uint64_t cached_lba = UINT64_MAX;
    uint32_t found = 0;

    for (uint32_t i = 0; i < shown; i++) {
        uint64_t table_lba = entries_lba + ((uint64_t)i / 4);

        if (table_lba != cached_lba) {
            if (!ata_read_sector_device64(
                    (uint8_t)device_index, table_lba, sector)) {
                serial_write("Failed reading GPT partition table.\n");
                return;
            }
            cached_lba = table_lba;
        }

        const uint8_t *entry =
            ((const uint8_t *)sector) + ((i % 4) * 128);

        if (gpt_guid_is_zero(entry))
            continue;

        uint64_t first_lba = gpt_u64(entry + 32);
        uint64_t last_lba = gpt_u64(entry + 40);

        if (first_lba > last_lba || last_lba >= device->sectors) {
            serial_write("Skipping invalid partition entry ");
            serial_write_u64((uint64_t)i + 1);
            serial_write(".\n");
            continue;
        }

        serial_write("Partition ");
        serial_write_u64((uint64_t)i + 1);
        serial_write("\n  Type GUID: ");
        gpt_print_guid(entry);
        serial_write("\n  Unique GUID: ");
        gpt_print_guid(entry + 16);
        serial_write("\n  Name: ");

        int has_name = 0;
        for (uint32_t n = 0; n < 36; n++) {
            uint16_t ch = (uint16_t)entry[56 + n * 2] |
                          ((uint16_t)entry[57 + n * 2] << 8);

            if (ch == 0)
                break;

            has_name = 1;
            serial_write_char(ch >= 32 && ch <= 126
                              ? (char)ch : '?');
        }

        if (!has_name)
            serial_write("(unnamed)");

        serial_write("\n  First LBA: ");
        serial_write_u64(first_lba);
        serial_write("\n  Last LBA: ");
        serial_write_u64(last_lba);
        serial_write("\n  Sectors: ");
        serial_write_u64(last_lba - first_lba + 1);
        serial_write("\n  Size: ");
        serial_write_u64((last_lba - first_lba + 1) / 2048);
        serial_write(" MiB\n\n");

        found++;
    }

    serial_write("Partitions found: ");
    serial_write_u64(found);
    serial_write("\n");

    if (entry_count > shown)
        serial_write("Note: only the first 128 GPT entries were examined.\n");

    serial_write("====================================\n");
}


/* =========================================
   ACPI SUPPORT
   ========================================= */


static int shell_disk_range_valid(
    uint32_t device_index,
    uint64_t lba,
    uint32_t count)
{
    const struct ata_device_info *device =
        ata_get_device(device_index);

    if (!device || count == 0)
        return 0;

    if (lba >= device->sectors ||
        (uint64_t)count > device->sectors - lba)
        return 0;

    if (lba + count > 0x10000000ULL &&
        !device->supports_lba48)
        return 0;

    return 1;
}

static void shell_disk_info(uint32_t index)
{
    const struct ata_device_info *device = ata_get_device(index);

    if (!device) {
        serial_write("Invalid disk index.\n");
        return;
    }

    serial_write("\n========== DISK INFORMATION ==========\n");
    serial_write("Device: ");
    serial_write_u64(index);
    serial_write("\nModel: ");
    serial_write(device->model);
    serial_write("\nChannel: ");
    serial_write_u64(device->channel);
    serial_write("\nDrive: ");
    serial_write_u64(device->drive);
    serial_write("\nAddressing: ");
    serial_write(device->supports_lba48 ? "LBA48" : "LBA28");
    serial_write("\nSectors: ");
    serial_write_u64(device->sectors);
    serial_write("\nCapacity (bytes): ");
    serial_write_u64(device->sectors * 512ULL);
    serial_write("\n======================================\n");
}

static void shell_disk_verify(
    uint32_t device_index,
    uint64_t lba,
    uint32_t count)
{
    if (!shell_disk_range_valid(device_index, lba, count)) {
        serial_write("Invalid disk or sector range.\n");
        return;
    }

    uint16_t buffer[256];

    serial_write("Verifying readable sectors...\n");

    for (uint32_t i = 0; i < count; i++) {
        if (!ata_read_sector_device64(
                (uint8_t)device_index, lba + i, buffer)) {
            serial_write("READ FAILURE at LBA ");
            serial_write_u64(lba + i);
            serial_write("\n");
            return;
        }
    }

    serial_write("READ TEST PASSED. Sectors checked: ");
    serial_write_u64(count);
    serial_write("\n");
}

static void shell_disk_flush(uint32_t device_index)
{
    if (!ata_flush_cache_device((uint8_t)device_index)) {
        serial_write("Disk cache flush failed.\n");
        return;
    }

    serial_write("Disk cache flush successful.\n");
}

static void shell_disk_bench(
    uint32_t device_index,
    uint64_t lba,
    uint32_t count)
{
    if (!shell_disk_range_valid(device_index, lba, count)) {
        serial_write("Invalid disk or sector range.\n");
        return;
    }

    uint16_t buffer[256];

    serial_write("Starting sequential read benchmark...\n");

    uint64_t start = pit_get_ticks();

    for (uint32_t i = 0; i < count; i++) {
        if (!ata_read_sector_device64(
                (uint8_t)device_index, lba + i, buffer)) {
            serial_write("Benchmark read failed at LBA ");
            serial_write_u64(lba + i);
            serial_write("\n");
            return;
        }
    }

    uint64_t elapsed = pit_get_ticks() - start;

    if (elapsed == 0)
        elapsed = 1;

    uint64_t bytes = (uint64_t)count * 512ULL;
    uint64_t rate_tenths =
        (bytes * 1000ULL) / (elapsed * 1048576ULL);

    serial_write("Benchmark complete.\nSectors: ");
    serial_write_u64(count);
    serial_write("\nBytes read: ");
    serial_write_u64(bytes);
    serial_write("\nElapsed ticks: ");
    serial_write_u64(elapsed);
    serial_write("\nApproximate throughput: ");
    serial_write_u64(rate_tenths / 10);
    serial_write(".");
    serial_write_u64(rate_tenths % 10);
    serial_write(" MiB/s\n");
}

struct acpi_rsdp {
    char signature[8];
    uint8_t checksum;
    char oem_id[6];
    uint8_t revision;
    uint32_t rsdt_address;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t extended_checksum;
    uint8_t reserved[3];
} __attribute__((packed));

struct acpi_sdt_header {
    char signature[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    char oem_id[6];
    char oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed));

struct acpi_gas {
    uint8_t address_space;
    uint8_t bit_width;
    uint8_t bit_offset;
    uint8_t access_size;
    uint64_t address;
} __attribute__((packed));

struct acpi_register {
    uint8_t address_space;
    uint64_t address;
    uint8_t bit_width;
};

#define ACPI_SPACE_MEMORY 0
#define ACPI_SPACE_IO     1

#define ACPI_SLP_TYP_SHIFT 10
#define ACPI_SLP_TYP_MASK  (7 << ACPI_SLP_TYP_SHIFT)
#define ACPI_SLP_EN        (1 << 13)
#define ACPI_SCI_EN        1

static uint64_t acpi_hhdm = 0;

static uint8_t acpi_read8(const void *pointer, uint64_t offset)
{
    const volatile uint8_t *p = (const volatile uint8_t *)pointer;
    return p[offset];
}

static uint32_t acpi_read32(const void *pointer, uint64_t offset)
{
    uint32_t value = 0;

    for (uint32_t i = 0; i < 4; i++)
        value |= (uint32_t)acpi_read8(pointer, offset + i) << (i * 8);

    return value;
}

static uint64_t acpi_read64(const void *pointer, uint64_t offset)
{
    uint64_t value = 0;

    for (uint32_t i = 0; i < 8; i++)
        value |= (uint64_t)acpi_read8(pointer, offset + i) << (i * 8);

    return value;
}

/*
 * Map every 4 KiB page covered by a physical memory range.
 * ACPI tables can cross page boundaries, so mapping only
 * the first page is not sufficient.
 */
static int acpi_map_physical_range(uint64_t physical, uint64_t length)
{
    if (physical == 0 || length == 0)
        return 0;

    if (physical > UINT64_MAX - (length - 1))
        return 0;

    if (physical > UINTPTR_MAX - acpi_hhdm)
        return 0;

    uintptr_t virtual_start =
        (uintptr_t)(acpi_hhdm + physical);

    if (length - 1 > UINTPTR_MAX - virtual_start)
        return 0;

    uint64_t first_page = physical & ~(4096ULL - 1);
    uint64_t last_address = physical + length - 1;
    uint64_t last_page = last_address & ~(4096ULL - 1);

    for (uint64_t page = first_page;; page += 4096) {
        if (!vmm_map_hhdm_page(page)) {
            serial_write("[ACPI] Failed to map physical page: ");
            serial_write_hex(page);
            serial_write("\n");
            return 0;
        }

        if (page == last_page)
            break;

        if (page > UINT64_MAX - 4096)
            return 0;
    }

    return 1;
}

static void *acpi_physical_to_virtual(uint64_t physical)
{
    if (physical == 0)
        return 0;

    if (!acpi_map_physical_range(physical, 1))
        return 0;

    return (void *)(uintptr_t)(acpi_hhdm + physical);
}

static int acpi_checksum(const void *data, uint32_t length)
{
    const volatile uint8_t *bytes = (const volatile uint8_t *)data;
    uint8_t sum = 0;

    for (uint32_t i = 0; i < length; i++)
        sum = (uint8_t)(sum + bytes[i]);

    return sum == 0;
}

static int acpi_signature_matches(
    const void *data,
    const char *signature,
    uint32_t length
)
{
    const volatile char *bytes = (const volatile char *)data;

    for (uint32_t i = 0; i < length; i++) {
        if (bytes[i] != signature[i])
            return 0;
    }

    return 1;
}

/* =========================================
   ACPI RSDP
   ========================================= */

static struct acpi_rsdp *acpi_find_rsdp(void)
{
    acpi_hhdm = vmm_get_hhdm_offset();

    if (!rsdp_request.response) {
        serial_write("[ACPI] Limine did not provide an RSDP response.\n");
        return 0;
    }

    uint64_t physical_address = rsdp_request.response->address;

    if (physical_address == 0) {
        serial_write("[ACPI] Limine returned a null RSDP address.\n");
        return 0;
    }

    serial_write("[ACPI] Limine RSDP physical address: ");
    serial_write_hex(physical_address);
    serial_write("\n");

    if (!acpi_map_physical_range(physical_address, 20)) {
        serial_write("[ACPI] Could not map RSDP header.\n");
        return 0;
    }

    struct acpi_rsdp *rsdp =
        (struct acpi_rsdp *)acpi_physical_to_virtual(physical_address);

    if (!rsdp)
        return 0;

    if (!acpi_signature_matches(rsdp, "RSD PTR ", 8)) {
        serial_write("[ACPI] Invalid RSDP signature.\n");
        return 0;
    }

    if (!acpi_checksum(rsdp, 20)) {
        serial_write("[ACPI] RSDP checksum failed.\n");
        return 0;
    }

    if (rsdp->revision >= 2) {
        if (!acpi_map_physical_range(physical_address, 36)) {
            serial_write("[ACPI] Could not map extended RSDP header.\n");
            return 0;
        }

        uint32_t length = rsdp->length;

        if (length < 36 || length > 4096) {
            serial_write("[ACPI] Invalid extended RSDP length.\n");
            return 0;
        }

        if (!acpi_map_physical_range(physical_address, length)) {
            serial_write("[ACPI] Could not map complete RSDP.\n");
            return 0;
        }

        if (!acpi_checksum(rsdp, length)) {
            serial_write("[ACPI] Extended RSDP checksum failed.\n");
            return 0;
        }
    }

    serial_write("[ACPI] RSDP validated successfully.\n");
    return rsdp;
}

/* =========================================
   ACPI TABLE LOOKUP
   ========================================= */

static struct acpi_sdt_header *acpi_find_table(
    struct acpi_rsdp *rsdp,
    const char *signature
)
{
    if (!rsdp)
        return 0;

    uint64_t root_address = 0;
    uint32_t entry_size = 4;
    int use_xsdt = 0;

    if (rsdp->revision >= 2 && rsdp->xsdt_address != 0) {
        root_address = rsdp->xsdt_address;
        entry_size = 8;
        use_xsdt = 1;
    } else {
        root_address = rsdp->rsdt_address;
    }

    if (root_address == 0)
        return 0;

    if (!acpi_map_physical_range(
            root_address, sizeof(struct acpi_sdt_header)))
        return 0;

    struct acpi_sdt_header *root =
        (struct acpi_sdt_header *)acpi_physical_to_virtual(root_address);

    if (!root)
        return 0;

    uint32_t root_length = root->length;

    if (root_length < sizeof(struct acpi_sdt_header) ||
        root_length > 1024 * 1024)
        return 0;

    if (!acpi_map_physical_range(root_address, root_length))
        return 0;

    if (use_xsdt) {
        if (!acpi_signature_matches(root, "XSDT", 4))
            return 0;
    } else {
        if (!acpi_signature_matches(root, "RSDT", 4))
            return 0;
    }

    if (!acpi_checksum(root, root_length))
        return 0;

    uint32_t entries_length =
        root_length - sizeof(struct acpi_sdt_header);

    if (entries_length % entry_size != 0)
        return 0;

    uint32_t count = entries_length / entry_size;

    for (uint32_t i = 0; i < count; i++) {
        uint64_t address;

        if (use_xsdt)
            address = acpi_read64(root, 36 + (uint64_t)i * 8);
        else
            address = acpi_read32(root, 36 + (uint64_t)i * 4);

        if (address == 0)
            continue;

        if (!acpi_map_physical_range(
                address, sizeof(struct acpi_sdt_header)))
            continue;

        struct acpi_sdt_header *table =
            (struct acpi_sdt_header *)acpi_physical_to_virtual(address);

        if (!table)
            continue;

        uint32_t table_length = table->length;

        if (table_length < sizeof(struct acpi_sdt_header) ||
            table_length > 1024 * 1024)
            continue;

        if (!acpi_map_physical_range(address, table_length))
            continue;

        if (!acpi_checksum(table, table_length))
            continue;

        if (acpi_signature_matches(table, signature, 4))
            return table;
    }

    return 0;
}

/* =========================================
   ACPI AML PARSING
   ========================================= */

static int acpi_aml_integer(
    const uint8_t *aml,
    uint32_t length,
    uint32_t *position,
    uint64_t *value
)
{
    if (*position >= length)
        return 0;

    uint8_t opcode = aml[*position];
    (*position)++;

    if (opcode == 0x00) {
        *value = 0;
        return 1;
    }

    if (opcode == 0x01) {
        *value = 1;
        return 1;
    }

    uint32_t bytes = 0;

    switch (opcode) {
        case 0x0A: bytes = 1; break;
        case 0x0B: bytes = 2; break;
        case 0x0C: bytes = 4; break;
        case 0x0E: bytes = 8; break;
        default: return 0;
    }

    if (*position > length || bytes > length - *position)
        return 0;

    uint64_t result = 0;

    for (uint32_t i = 0; i < bytes; i++)
        result |= (uint64_t)aml[*position + i] << (i * 8);

    *position += bytes;
    *value = result;

    return 1;
}

static int acpi_aml_package_length(
    const uint8_t *aml,
    uint32_t length,
    uint32_t *position,
    uint32_t *package_length
)
{
    if (*position >= length)
        return 0;

    uint8_t lead = aml[*position];
    (*position)++;

    uint32_t follow = lead >> 6;
    uint32_t result;

    if (follow == 0) {
        result = lead & 0x3F;
    } else {
        result = lead & 0x0F;

        for (uint32_t i = 0; i < follow; i++) {
            if (*position >= length)
                return 0;

            result |= (uint32_t)aml[*position] << (4 + i * 8);
            (*position)++;
        }
    }

    *package_length = result;
    return 1;
}

static int acpi_find_s5(
    const uint8_t *aml,
    uint32_t length,
    uint8_t *sleep_a,
    uint8_t *sleep_b
)
{
    for (uint32_t i = 0; i + 6 < length; i++) {
        if (aml[i] != 0x08)
            continue;

        if (aml[i + 1] != '_' ||
            aml[i + 2] != 'S' ||
            aml[i + 3] != '5' ||
            aml[i + 4] != '_')
            continue;

        uint32_t position = i + 5;
        uint32_t package_length = 0;

        if (position >= length || aml[position] != 0x12)
            continue;

        position++;

        uint32_t package_length_start = position;

        if (!acpi_aml_package_length(
                aml, length, &position, &package_length))
            continue;

        if (package_length < position - package_length_start)
            continue;

        uint64_t package_end =
            (uint64_t)package_length_start + package_length;

        if (package_end > length || package_end <= position)
            continue;

        uint8_t elements = aml[position++];

        if (elements < 2)
            continue;

        uint64_t type_a = 0;
        uint64_t type_b = 0;

        if (!acpi_aml_integer(
                aml, (uint32_t)package_end, &position, &type_a))
            continue;

        if (!acpi_aml_integer(
                aml, (uint32_t)package_end, &position, &type_b))
            continue;

        if (type_a > 7 || type_b > 7)
            continue;

        *sleep_a = (uint8_t)type_a;
        *sleep_b = (uint8_t)type_b;

        return 1;
    }

    return 0;
}

/* =========================================
   ACPI REGISTER ACCESS
   ========================================= */

static int acpi_register_read(
    const struct acpi_register *reg,
    uint16_t *value
)
{
    if (!reg || !value || reg->address == 0 || reg->bit_width < 16)
        return 0;

    if (reg->address_space == ACPI_SPACE_IO) {
        if (reg->address > 0xFFFF)
            return 0;

        *value = inw((uint16_t)reg->address);
        return 1;
    }

    if (reg->address_space == ACPI_SPACE_MEMORY) {
        if (!acpi_map_physical_range(reg->address, sizeof(uint16_t)))
            return 0;

        void *pointer = acpi_physical_to_virtual(reg->address);

        if (!pointer)
            return 0;

        *value = *(volatile uint16_t *)pointer;
        return 1;
    }

    return 0;
}

static int acpi_register_write(
    const struct acpi_register *reg,
    uint16_t value
)
{
    if (!reg || reg->address == 0 || reg->bit_width < 16)
        return 0;

    if (reg->address_space == ACPI_SPACE_IO) {
        if (reg->address > 0xFFFF)
            return 0;

        outw((uint16_t)reg->address, value);
        return 1;
    }

    if (reg->address_space == ACPI_SPACE_MEMORY) {
        if (!acpi_map_physical_range(reg->address, sizeof(uint16_t)))
            return 0;

        void *pointer = acpi_physical_to_virtual(reg->address);

        if (!pointer)
            return 0;

        *(volatile uint16_t *)pointer = value;
        return 1;
    }

    return 0;
}

static int acpi_get_gas(
    const struct acpi_sdt_header *fadt,
    uint32_t offset,
    struct acpi_register *reg
)
{
    if (!fadt || !reg)
        return 0;

    if (offset > fadt->length ||
        sizeof(struct acpi_gas) > fadt->length - offset)
        return 0;

    const uint8_t *bytes = (const uint8_t *)fadt;

    reg->address_space = bytes[offset];
    reg->bit_width = bytes[offset + 1];

    uint64_t address = 0;

    for (uint32_t i = 0; i < 8; i++)
        address |= (uint64_t)bytes[offset + 4 + i] << (i * 8);

    reg->address = address;

    if (bytes[offset + 2] != 0 || reg->bit_width < 16)
        return 0;

    return 1;
}

static int acpi_get_pm1_registers(
    const struct acpi_sdt_header *fadt,
    struct acpi_register *pm1a,
    struct acpi_register *pm1b
)
{
    if (!fadt || !pm1a || !pm1b)
        return 0;

    if (fadt->length < 90) {
        serial_write("[ACPI] FADT is too short for PM1 control fields.\n");
        return 0;
    }

    const uint8_t *bytes = (const uint8_t *)fadt;
    uint32_t pm1_control_length = bytes[89];

    if (pm1_control_length < 2)
        return 0;

    int have_pm1a = 0;
    int have_pm1b = 0;

    if (fadt->length >= 184)
        have_pm1a = acpi_get_gas(fadt, 172, pm1a);

    if (fadt->length >= 196)
        have_pm1b = acpi_get_gas(fadt, 184, pm1b);

    if (!have_pm1a) {
        uint32_t address = acpi_read32(fadt, 64);

        if (address != 0) {
            pm1a->address_space = ACPI_SPACE_IO;
            pm1a->address = address;
            pm1a->bit_width = (uint8_t)(pm1_control_length * 8);
            have_pm1a = 1;
        }
    }

    if (!have_pm1b) {
        uint32_t address = acpi_read32(fadt, 68);

        if (address != 0) {
            pm1b->address_space = ACPI_SPACE_IO;
            pm1b->address = address;
            pm1b->bit_width = (uint8_t)(pm1_control_length * 8);
            have_pm1b = 1;
        }
    }

    return have_pm1a;
}

static int acpi_enable_mode(
    const struct acpi_sdt_header *fadt,
    const struct acpi_register *pm1a
)
{
    uint16_t control = 0;

    if (!acpi_register_read(pm1a, &control))
        return 0;

    if (control & ACPI_SCI_EN)
        return 1;

    if (fadt->length < 53)
        return 0;

    uint32_t smi_command_port = acpi_read32(fadt, 48);
    uint8_t acpi_enable_command = acpi_read8(fadt, 52);

    if (smi_command_port == 0 ||
        acpi_enable_command == 0 ||
        smi_command_port > 0xFFFF)
        return 0;

    outb((uint16_t)smi_command_port, acpi_enable_command);

    for (uint32_t i = 0; i < 3000000; i++) {
        if (acpi_register_read(pm1a, &control) &&
            (control & ACPI_SCI_EN))
            return 1;

        __asm__ volatile ("pause");
    }

    return 0;
}

/* =========================================
   ACPI SHUTDOWN
   ========================================= */

static int acpi_shutdown(void)
{
    serial_write("\n[ACPI] Searching for ACPI firmware tables...\n");

    struct acpi_rsdp *rsdp = acpi_find_rsdp();

    if (!rsdp) {
        serial_write("[ACPI] RSDP not found.\n");
        return 0;
    }

    serial_write("[ACPI] RSDP found.\n");

    struct acpi_sdt_header *fadt = acpi_find_table(rsdp, "FACP");

    if (!fadt) {
        serial_write("[ACPI] FADT not found or invalid.\n");
        return 0;
    }

    serial_write("[ACPI] FADT found.\n");

    if (fadt->length < 44) {
        serial_write("[ACPI] FADT is too short to contain a DSDT address.\n");
        return 0;
    }

    uint64_t dsdt_address = acpi_read32(fadt, 40);

    if (fadt->length >= 148) {
        uint64_t extended_dsdt = acpi_read64(fadt, 140);

        if (extended_dsdt != 0)
            dsdt_address = extended_dsdt;
    }

    if (dsdt_address == 0) {
        serial_write("[ACPI] DSDT address unavailable.\n");
        return 0;
    }

    if (!acpi_map_physical_range(
            dsdt_address, sizeof(struct acpi_sdt_header))) {
        serial_write("[ACPI] Could not map DSDT header.\n");
        return 0;
    }

    struct acpi_sdt_header *dsdt =
        (struct acpi_sdt_header *)acpi_physical_to_virtual(dsdt_address);

    if (!dsdt) {
        serial_write("[ACPI] DSDT could not be mapped.\n");
        return 0;
    }

    uint32_t dsdt_length = dsdt->length;

    if (dsdt_length < sizeof(struct acpi_sdt_header) ||
        dsdt_length > 1024 * 1024) {
        serial_write("[ACPI] Invalid DSDT length.\n");
        return 0;
    }

    if (!acpi_map_physical_range(dsdt_address, dsdt_length)) {
        serial_write("[ACPI] Could not map complete DSDT.\n");
        return 0;
    }

    if (!acpi_signature_matches(dsdt, "DSDT", 4) ||
        !acpi_checksum(dsdt, dsdt_length)) {
        serial_write("[ACPI] DSDT is invalid.\n");
        return 0;
    }

    serial_write("[ACPI] DSDT found and checksum verified.\n");

    uint8_t sleep_type_a = 0;
    uint8_t sleep_type_b = 0;

    const uint8_t *aml =
        (const uint8_t *)dsdt + sizeof(struct acpi_sdt_header);

    uint32_t aml_length =
        dsdt_length - sizeof(struct acpi_sdt_header);

    if (!acpi_find_s5(
            aml, aml_length, &sleep_type_a, &sleep_type_b)) {
        serial_write("[ACPI] Could not find a supported _S5_ package.\n");
        return 0;
    }

    serial_write("[ACPI] S5 sleep types found.\n");

    serial_write("[ACPI] Sleep type A: ");
    serial_write_number(sleep_type_a);
    serial_write("\n");

    serial_write("[ACPI] Sleep type B: ");
    serial_write_number(sleep_type_b);
    serial_write("\n");

    struct acpi_register pm1a = {0};
    struct acpi_register pm1b = {0};

    if (!acpi_get_pm1_registers(fadt, &pm1a, &pm1b)) {
        serial_write("[ACPI] PM1a control register unavailable.\n");
        return 0;
    }

    serial_write("[ACPI] PM1 control registers found.\n");

    if (!acpi_enable_mode(fadt, &pm1a)) {
        serial_write("[ACPI] Could not enable ACPI mode.\n");
        return 0;
    }

    serial_write("[ACPI] ACPI mode enabled.\n");

    uint16_t pm1a_value = 0;
    uint16_t pm1b_value = 0;

    if (!acpi_register_read(&pm1a, &pm1a_value)) {
        serial_write("[ACPI] Could not read PM1a control register.\n");
        return 0;
    }

    int have_pm1b = pm1b.address != 0;

    if (have_pm1b &&
        !acpi_register_read(&pm1b, &pm1b_value)) {
        serial_write("[ACPI] Could not read PM1b control register.\n");
        return 0;
    }

    pm1a_value &= (uint16_t)~(ACPI_SLP_TYP_MASK | ACPI_SLP_EN);
    pm1a_value |= (uint16_t)(sleep_type_a << ACPI_SLP_TYP_SHIFT);
    pm1a_value |= ACPI_SLP_EN;

    pm1b_value &= (uint16_t)~(ACPI_SLP_TYP_MASK | ACPI_SLP_EN);
    pm1b_value |= (uint16_t)(sleep_type_b << ACPI_SLP_TYP_SHIFT);
    pm1b_value |= ACPI_SLP_EN;

    serial_write("[ACPI] Requesting S5 soft-off...\n");

    if (have_pm1b &&
        !acpi_register_write(&pm1b, pm1b_value)) {
        serial_write("[ACPI] PM1b write failed.\n");
        return 0;
    }

    if (!acpi_register_write(&pm1a, pm1a_value)) {
        serial_write("[ACPI] PM1a write failed.\n");
        return 0;
    }

    serial_write("[ACPI] Shutdown request sent. CPU halted.\n");

    kernel_halt();
    return 1;
}

/* =========================================
   REBOOT
   ========================================= */

static void shell_reboot(void)
{
    serial_write("\n[AngelOS] Restarting system...\n");

    __asm__ volatile ("cli" ::: "memory");

    serial_write("[REBOOT] Trying keyboard-controller reset...\n");

    int controller_ready = 0;

    for (uint32_t i = 0; i < 1000000; i++) {
        if ((inb(0x64) & 0x02) == 0) {
            controller_ready = 1;
            break;
        }
    }

    if (controller_ready) {
        outb(0x64, 0xFE);

        for (volatile uint32_t i = 0; i < 1000000; i++)
            __asm__ volatile ("pause");
    }

    serial_write("[REBOOT] Trying chipset reset...\n");

    outb(0xCF9, 0x02);

    for (volatile uint32_t i = 0; i < 100000; i++)
        __asm__ volatile ("pause");

    outb(0xCF9, 0x06);

    for (volatile uint32_t i = 0; i < 1000000; i++)
        __asm__ volatile ("pause");

    serial_write("[REBOOT] Trying triple-fault reset...\n");

    struct {
        uint16_t limit;
        uint64_t base;
    } __attribute__((packed)) null_idt = {
        .limit = 0,
        .base = 0
    };

    __asm__ volatile (
        "lidt %0\n"
        "int3"
        :
        : "m"(null_idt)
        : "memory"
    );

    serial_write("[REBOOT] Reset failed. CPU halted.\n");
    kernel_halt();
}

/* =========================================
   COMMAND DISPATCH
   ========================================= */


static void shell_editor(const char *filename)
{
    char buffer[FS_CONTENT_MAX];
    uint32_t length = 0;

    const char *existing = fs_read(filename);

    if (existing == 0) {
        if (!fs_create_file(filename)) {
            serial_write("\n[EDITOR] Could not create file.\n\n");
            return;
        }

        existing = fs_read(filename);
    }

    if (existing != 0) {
        while (existing[length] &&
               length < FS_CONTENT_MAX - 1) {
            buffer[length] = existing[length];
            length++;
        }
    }

    buffer[length] = '\0';

    serial_write("\n================================\n");
    serial_write("          AngelOS Editor\n");
    serial_write("================================\n");
    serial_write("File: ");
    serial_write(filename);
    serial_write("\n");
    serial_write("Ctrl+S = Save | Ctrl+Q = Quit\n");
    serial_write("--------------------------------\n");

    if (length > 0)
        serial_write(buffer);

    int modified = 0;

    for (;;) {
        __asm__ volatile ("cli" ::: "memory");

        int key = keyboard_getkey();

        if (key < 0) {
            __asm__ volatile ("sti; hlt" ::: "memory");
            continue;
        }

        __asm__ volatile ("sti" ::: "memory");

        /* Ctrl+S: Save */
        if (key == 19) {
            buffer[length] = '\0';

            if (fs_write(filename, buffer)) {
                serial_write("\n\n[EDITOR] File saved.\n");
                modified = 0;
            } else {
                serial_write("\n\n[EDITOR] Save failed!\n");
            }

            continue;
        }

        /* Ctrl+Q: Quit */
        if (key == 17) {
            if (modified)
                serial_write("\n\n[EDITOR] Unsaved changes discarded.\n");

            serial_write("[EDITOR] Closing editor.\n\n");
            return;
        }

        /* Enter: New line */
        if (key == '\n') {
            if (length < FS_CONTENT_MAX - 1) {
                buffer[length++] = '\n';
                buffer[length] = '\0';

                serial_write("\r\n");
                modified = 1;
            }

            continue;
        }

        /* Backspace */
        if (key == '\b' || key == 0x7F) {
            if (length > 0) {
                length--;
                buffer[length] = '\0';

                serial_write("\b \b");
                modified = 1;
            }

            continue;
        }

        /* Printable characters */
        if (key >= 32 && key <= 126) {
            if (length < FS_CONTENT_MAX - 1) {
                buffer[length++] = (char)key;
                buffer[length] = '\0';

                char output[2];
                output[0] = (char)key;
                output[1] = '\0';

                serial_write(output);
                modified = 1;
            }

            continue;
        }
    }
}

static const char *pci_class_name(uint8_t class_code)
{
    switch (class_code) {

        case 0x01: return "Mass storage";
        case 0x02: return "Network";
        case 0x03: return "Display";
        case 0x04: return "Multimedia";
        case 0x05: return "Memory controller";
        case 0x06: return "Bridge";
        case 0x07: return "Communication";
        case 0x08: return "System peripheral";
        case 0x09: return "Input controller";
        case 0x0A: return "Docking station";
        case 0x0B: return "Processor";
        case 0x0C: return "Serial bus";
        case 0x0D: return "Wireless";
        case 0x0E: return "Intelligent I/O";
        case 0x0F: return "Satellite communication";
        case 0x10: return "Encryption";
        case 0x11: return "Signal processing";

        default:
            return "Unknown";
    }
}


static void shell_pci_list(void)
{
    uint32_t count = pci_get_device_count();

    serial_write("\n========== PCI DEVICES ==========\n");

    if (count == 0) {
        serial_write("No PCI devices detected.\n");
        serial_write("=================================\n\n");
        return;
    }

    for (uint32_t i = 0; i < count; i++) {

        const struct pci_device *device =
            pci_get_device(i);

        if (!device) {
            continue;
        }

        serial_write("[");
        serial_write_number(i);
        serial_write("] ");

        serial_write("Bus ");
        serial_write_number(device->bus);

        serial_write(", Device ");
        serial_write_number(device->device);

        serial_write(", Function ");
        serial_write_number(device->function);

        serial_write("\n");

        serial_write("    Vendor: ");
        serial_write_hex(device->vendor_id);

        serial_write("  Device: ");
        serial_write_hex(device->device_id);

        serial_write("\n");

        serial_write("    Class: ");
        serial_write(pci_class_name(device->class_code));

        serial_write(" (");
        serial_write_hex(device->class_code);

        serial_write(":");
        serial_write_hex(device->subclass);

        serial_write(")  ProgIF: ");
        serial_write_hex(device->programming_interface);

        serial_write("\n");
    }

    serial_write("Detected PCI devices: ");
    serial_write_number(count);

    serial_write("\n=================================\n\n");
}

static const char *aos_type_name(uint16_t type)
{
    if (type == AOS_TYPE_AEF)
        return "AEF (AngelOS Executable File)";

    if (type == AOS_TYPE_HLE)
        return "HLE (Halo Executable)";

    return "UNKNOWN";
}

static int shell_aos_load(
    const char *path,
    uint8_t *buffer,
    uint32_t capacity,
    uint32_t *size
)
{
    *size = 0;

    if (!fs_get_file_size(path, size)) {
        serial_write("\n[AEF/HLE] File not found or inaccessible: ");
        serial_write(path);
        serial_write("\n\n");
        return 0;
    }

    if (*size > capacity) {
        serial_write("\n[AEF/HLE] File is too large for the current loader.\n");
        serial_write("Maximum supported size: ");
        serial_write_number(capacity);
        serial_write(" bytes\n");
        serial_write("Actual file size: ");
        serial_write_number(*size);
        serial_write(" bytes\n\n");
        return 0;
    }

    if (*size == 0) {
        serial_write("\n[AEF/HLE] File is empty.\n\n");
        return 0;
    }

    if (!fs_read_binary(path, buffer, capacity, size)) {
        serial_write("\n[AEF/HLE] Failed to read file.\n\n");
        return 0;
    }

    return 1;
}

static void shell_aos_info(const char *path)
{
    uint8_t image[FS_CONTENT_MAX];
    uint32_t image_size = 0;

    if (!shell_aos_load(
        path,
        image,
        sizeof(image),
        &image_size
    )) {
        return;
    }

    struct aos_executable_info info;

    if (!aos_validate_image(
        image,
        image_size,
        0,
        &info
    )) {
        serial_write("\n[AEF/HLE] Invalid executable image.\n\n");
        return;
    }

    serial_write("\n========== AOS EXECUTABLE INFO ==========\n");

    serial_write("File:          ");
    serial_write(path);
    serial_write("\n");

    serial_write("Format:        ");
    serial_write(aos_type_name(info.image_type));
    serial_write("\n");

    serial_write("Version:       ");
    serial_write_number(AOS_FORMAT_VERSION);
    serial_write("\n");

    serial_write("Image size:    ");
    serial_write_number(image_size);
    serial_write(" bytes\n");

    serial_write("Payload size:  ");
    serial_write_number(info.payload_size);
    serial_write(" bytes\n");

    serial_write("Entry offset:  ");
    serial_write_number(info.entry_offset);
    serial_write("\n");

    serial_write("Flags:         ");
    serial_write_hex(info.flags);
    serial_write("\n");

    serial_write("=========================================\n\n");
}

static void shell_aos_check(const char *path)
{
    uint8_t image[FS_CONTENT_MAX];
    uint32_t image_size = 0;

    if (!shell_aos_load(
        path,
        image,
        sizeof(image),
        &image_size
    )) {
        return;
    }

    struct aos_executable_info info;

    if (!aos_validate_image(
        image,
        image_size,
        0,
        &info
    )) {
        serial_write("\n[INVALID] Executable validation failed.\n\n");
        return;
    }

    serial_write("\n[VALID] AngelOS executable recognized.\n");

    serial_write("Type: ");
    serial_write(aos_type_name(info.image_type));
    serial_write("\n");

    serial_write("Payload: ");
    serial_write_number(info.payload_size);
    serial_write(" bytes\n\n");
}

static void shell_aos_test(void)
{
    uint8_t image[sizeof(struct aos_executable_header) + 3];

    for (uint32_t i = 0; i < sizeof(image); i++)
        image[i] = 0;

    struct aos_executable_header *header =
        (struct aos_executable_header *)image;

    for (uint32_t i = 0; i < 8; i++)
        header->magic[i] = AOS_MAGIC[i];

    header->version = AOS_FORMAT_VERSION;
    header->header_size = sizeof(struct aos_executable_header);
    header->image_type = AOS_TYPE_AEF;
    header->flags = AOS_FLAG_NONE;
    header->payload_size = 3;
    header->entry_offset = 0;

    uint8_t *payload =
        image + sizeof(struct aos_executable_header);

    payload[0] = 0x90;
    payload[1] = 0x90;
    payload[2] = 0xC3;

    header->checksum = aos_checksum(payload, 3);

    struct aos_executable_info info;

    serial_write("\n========== AOS FORMAT SELF-TEST ==========\n");

    if (aos_validate_image(
        image,
        sizeof(image),
        AOS_TYPE_AEF,
        &info
    )) {
        serial_write("[PASS] Valid AEF image accepted.\n");
    } else {
        serial_write("[FAIL] Valid AEF image rejected.\n");
    }

    if (!aos_validate_image(
        image,
        sizeof(image),
        AOS_TYPE_HLE,
        &info
    )) {
        serial_write("[PASS] Incorrect executable type rejected.\n");
    } else {
        serial_write("[FAIL] Incorrect executable type accepted.\n");
    }

    payload[0] ^= 0xFF;

    if (!aos_validate_image(
        image,
        sizeof(image),
        AOS_TYPE_AEF,
        &info
    )) {
        serial_write("[PASS] Corrupted payload rejected.\n");
    } else {
        serial_write("[FAIL] Corrupted payload accepted.\n");
    }

    serial_write("==========================================\n\n");
}

static void shell_import(const char *destination)
{
    if (aos_import_size == 0) {
        serial_write("\nNo embedded file. Rebuild using embed-import.py first.\n\n");
        return;
    }

    if (aos_import_size > FS_CONTENT_MAX) {
        serial_write("\nEmbedded file exceeds HALORFS file capacity.\n\n");
        return;
    }

    struct aos_executable_info info;

    if (!aos_validate_image(
            aos_import_data,
            aos_import_size,
            0,
            &info)) {
        serial_write("\nImport rejected: invalid AEF/HLE image.\n\n");
        return;
    }

    if (info.image_type == AOS_TYPE_AEF) {
        serial_write("\nValidated AEF image.\n");
    } else if (info.image_type == AOS_TYPE_HLE) {
        serial_write("\nValidated HLE image.\n");
    } else {
        serial_write("\nUnsupported executable type.\n\n");
        return;
    }

    uint32_t existing_size;

    if (!fs_get_file_size(destination, &existing_size)) {
        if (!fs_create_file(destination)) {
            serial_write("Import failed: could not create destination file.\n\n");
            return;
        }
    }

    if (!fs_write_binary(
            destination,
            aos_import_data,
            aos_import_size)) {
        serial_write("Import failed: could not write destination file.\n\n");
        return;
    }

    serial_write("Import successful: ");
    serial_write(destination);
    serial_write(" (");
    serial_write_number(aos_import_size);
    serial_write(" bytes)\n\n");
}

static void shell_aef_load(const char *path)
{
    if (aos_current_image.memory) {
        serial_write("\nAn application is already loaded. Run aosunload first.\n\n");
        return;
    }

    serial_write("\nLoading AEF: ");
    serial_write(path);
    serial_write("\n");

    if (!aos_loader_load(path, &aos_current_image)) {
        serial_write("Failed to load AEF image.\n\n");
        return;
    }

    serial_write("Application loaded successfully.\n");

    serial_write("Payload size: ");
    serial_write_number(aos_current_image.payload_size);
    serial_write(" bytes\n");

    serial_write("Entry offset: ");
    serial_write_number(aos_current_image.entry_offset);
    serial_write("\n\n");
}

static void shell_aef_unload(void)
{
    if (!aos_current_image.memory) {
        serial_write("\nNo application is currently loaded.\n\n");
        return;
    }

    aos_loader_unload(&aos_current_image);

    serial_write("\nApplication unloaded. Memory released.\n\n");
}

static void shell_aef_loaded(void)
{
    if (!aos_current_image.memory) {
        serial_write("\nNo application is currently loaded.\n\n");
        return;
    }

    serial_write("\n========== LOADED AEF ==========\n");

    serial_write("Payload size: ");
    serial_write_number(aos_current_image.payload_size);
    serial_write(" bytes\n");

    serial_write("Entry offset: ");
    serial_write_number(aos_current_image.entry_offset);
    serial_write("\n");

    serial_write("Memory address: ");
    serial_write_hex(
        (uint64_t)(uintptr_t)aos_current_image.memory
    );

    serial_write("\nEntry address: ");
    serial_write_hex(
        (uint64_t)(uintptr_t)aos_loader_entry(&aos_current_image)
    );

    serial_write("\n================================\n\n");
}



static int shell_parse_ipv4(const char *text, uint32_t *address)
{
    if (!text || !address)
        return 0;

    uint32_t result = 0;

    for (int part = 0; part < 4; part++) {
        if (*text < '0' || *text > '9')
            return 0;

        uint32_t value = 0;

        while (*text >= '0' && *text <= '9') {
            value = value * 10 + (uint32_t)(*text - '0');

            if (value > 255)
                return 0;

            text++;
        }

        result = (result << 8) | value;

        if (part < 3) {
            if (*text != '.')
                return 0;
            text++;
        }
    }

    if (*text != '\0')
        return 0;

    *address = result;
    return 1;
}



static int shell_http_append(
    char *buffer,
    uint32_t capacity,
    uint32_t *length,
    const char *part
)
{
    if (!buffer || !length || !part)
        return 0;

    uint32_t part_length = (uint32_t)shell_string_length(part);

    if (*length + part_length >= capacity)
        return 0;

    for (uint32_t i = 0; i < part_length; i++)
        buffer[*length + i] = part[i];

    *length += part_length;
    buffer[*length] = '\0';
    return 1;
}

static void shell_callurl(const char *hostname, const char *path)
{
    static uint8_t redirect_depth = 0;
    uint32_t destination_ip = 0;

    if (!hostname || !path || path[0] != '/') {
        serial_write("Usage: callurl <hostname-or-ip> [/path]\n");
        shell_last_status = SHELL_STATUS_FAILURE;
        return;
    }

    if (!shell_parse_ipv4(hostname, &destination_ip)) {
        serial_write("[HTTP] Resolving hostname...\n");

        if (!dns_resolve(hostname, &destination_ip)) {
            serial_write("[HTTP] DNS resolution failed.\n");
            shell_last_status = SHELL_STATUS_FAILURE;
            return;
        }
    }

    serial_write("[HTTP] Connecting to ");
    serial_write(hostname);
    serial_write(":80...\n");

    uint16_t local_port = 0;

    if (!tcp_connect_ex(destination_ip, 80, &local_port)) {
        serial_write("[HTTP] Could not start TCP connection.\n");
        shell_last_status = SHELL_STATUS_FAILURE;
        return;
    }

    /*
     * Use the PIT clock instead of a fixed number of tight-loop
     * iterations. A fast busy loop can expire before QEMU has had
     * enough wall-clock time to deliver the SYN-ACK.
     *
     * PIT is configured at 100 Hz elsewhere in this kernel:
     * 500 ticks = 5 seconds.
     */
    uint64_t connect_start = pit_get_ticks();

    while ((pit_get_ticks() - connect_start) < 500) {
        net_poll();

        int state = tcp_get_state(destination_ip, local_port, 80);
        if (state == TCP_STATE_ESTABLISHED ||
            state == TCP_STATE_CLOSED)
            break;
    }

    int connect_state = tcp_get_state(destination_ip, local_port, 80);

    if (connect_state != TCP_STATE_ESTABLISHED) {
        serial_write("[HTTP] TCP connection failed or timed out. State: ");
        switch (connect_state) {
            case TCP_STATE_SYN_SENT:
                serial_write("SYN_SENT");
                break;
            case TCP_STATE_CLOSED:
                serial_write("CLOSED");
                break;
            case TCP_STATE_CLOSE_WAIT:
                serial_write("CLOSE_WAIT");
                break;
            default:
                serial_write("UNKNOWN");
                break;
        }
        serial_write("\n");
        shell_last_status = SHELL_STATUS_FAILURE;
        return;
    }

    char request[512];
    uint32_t request_length = 0;
    request[0] = '\0';

    if (!shell_http_append(request, sizeof(request), &request_length, "GET ") ||
        !shell_http_append(request, sizeof(request), &request_length, path) ||
        !shell_http_append(request, sizeof(request), &request_length, " HTTP/1.0\r\nHost: ") ||
        !shell_http_append(request, sizeof(request), &request_length, hostname) ||
        !shell_http_append(request, sizeof(request), &request_length,
                           "\r\nUser-Agent: AngelOS/1.0\r\nConnection: close\r\n\r\n")) {
        serial_write("[HTTP] Request is too long.\n");
        shell_last_status = SHELL_STATUS_FAILURE;
        return;
    }

    if (!tcp_send(destination_ip, local_port, 80,
                  (const uint8_t *)request, (uint16_t)request_length)) {
        serial_write("[HTTP] Failed to transmit request.\n");
        shell_last_status = SHELL_STATUS_FAILURE;
        return;
    }

    serial_write("[HTTP] Request sent. Waiting for response...\n");

    uint8_t response[TCP_MAX_DATA];
    uint32_t received_total = 0;
    uint32_t idle_polls = 0;

    for (uint32_t i = 0; i < 5000000 && received_total < TCP_MAX_DATA; i++) {
        net_poll();

        uint32_t available = tcp_available(
            destination_ip, local_port, 80
        );

        if (available) {
            uint32_t room = TCP_MAX_DATA - received_total;
            uint16_t amount = (uint16_t)(available < room ? available : room);

            int got = tcp_read(
                destination_ip,
                local_port,
                80,
                response + received_total,
                amount
            );

            if (got > 0) {
                received_total += (uint32_t)got;
                idle_polls = 0;
                continue;
            }
        }

        if (tcp_get_state(destination_ip, local_port, 80) ==
            TCP_STATE_CLOSE_WAIT)
            break;

        idle_polls++;

        if (received_total && idle_polls > 100000)
            break;

        if (!received_total && idle_polls > 1000000)
            break;
    }

    if (!received_total) {
        serial_write("[HTTP] No response data received.\n");
        shell_last_status = SHELL_STATUS_FAILURE;
        return;
    }

    /* HTTP redirect handling */
    if (received_total >= 12 &&
        response[0] == 'H' &&
        response[1] == 'T' &&
        response[2] == 'T' &&
        response[3] == 'P' &&
        response[9] >= '0' && response[9] <= '9' &&
        response[10] >= '0' && response[10] <= '9' &&
        response[11] >= '0' && response[11] <= '9') {

        int status =
            (response[9] - '0') * 100 +
            (response[10] - '0') * 10 +
            (response[11] - '0');

        if (status == 301 || status == 302 ||
            status == 307 || status == 308) {

            char location[512];
            char redirect_host[256];
            char redirect_path[512];

            uint32_t location_length = 0;
            uint32_t pos = 0;
            int found_location = 0;

            location[0] = '\0';

            /* Skip the HTTP status line. */
            while (pos < received_total && response[pos] != '\n')
                pos++;

            if (pos < received_total)
                pos++;

            /* Search HTTP headers for Location. */
            while (pos < received_total) {
                uint32_t line_start = pos;

                while (pos < received_total &&
                       response[pos] != '\r' &&
                       response[pos] != '\n')
                    pos++;

                uint32_t line_end = pos;

                while (pos < received_total &&
                       (response[pos] == '\r' ||
                        response[pos] == '\n'))
                    pos++;

                if (line_end == line_start)
                    break;

                if (line_end - line_start >= 9) {
                    const char *key = "location:";
                    int match = 1;

                    for (uint32_t k = 0; k < 9; k++) {
                        char c = (char)response[line_start + k];

                        if (c >= 'A' && c <= 'Z')
                            c += 32;

                        if (c != key[k]) {
                            match = 0;
                            break;
                        }
                    }

                    if (match) {
                        uint32_t value = line_start + 9;

                        while (value < line_end &&
                               (response[value] == ' ' ||
                                response[value] == '\t'))
                            value++;

                        while (value < line_end &&
                               location_length < sizeof(location) - 1) {
                            location[location_length++] =
                                (char)response[value++];
                        }

                        location[location_length] = '\0';
                        found_location = 1;
                        break;
                    }
                }
            }

            if (found_location && location_length) {
                redirect_host[0] = '\0';
                redirect_path[0] = '\0';

                /* Absolute HTTP URL. */
                if (location_length >= 7 &&
                    location[0] == 'h' &&
                    location[1] == 't' &&
                    location[2] == 't' &&
                    location[3] == 'p' &&
                    location[4] == ':' &&
                    location[5] == '/' &&
                    location[6] == '/') {

                    uint32_t i = 7;
                    uint32_t h = 0;

                    while (i < location_length &&
                           location[i] != '/' &&
                           location[i] != '?' &&
                           location[i] != '#') {

                        if (h >= sizeof(redirect_host) - 1)
                            break;

                        redirect_host[h++] = location[i++];
                    }

                    redirect_host[h] = '\0';

                    if (location[i] == '?') {
                        uint32_t p = 0;
                        redirect_path[p++] = '/';

                        while (i < location_length &&
                               location[i] != '#' &&
                               p < sizeof(redirect_path) - 1)
                            redirect_path[p++] = location[i++];

                        redirect_path[p] = '\0';
                    } else if (location[i] == '/') {
                        uint32_t p = 0;

                        while (i < location_length &&
                               location[i] != '#' &&
                               p < sizeof(redirect_path) - 1)
                            redirect_path[p++] = location[i++];

                        redirect_path[p] = '\0';
                    } else {
                        redirect_path[0] = '/';
                        redirect_path[1] = '\0';
                    }

                    /* This implementation supports HTTP port 80 only. */
                    for (uint32_t j = 0; redirect_host[j]; j++) {
                        if (redirect_host[j] == ':') {
                            redirect_host[0] = '\0';
                            break;
                        }
                    }
                }
                /* HTTPS cannot be followed until TLS exists. */
                else if (location_length >= 8 &&
                         location[0] == 'h' &&
                         location[1] == 't' &&
                         location[2] == 't' &&
                         location[3] == 'p' &&
                         location[4] == 's' &&
                         location[5] == ':' &&
                         location[6] == '/' &&
                         location[7] == '/') {

                    serial_write("[HTTP] HTTPS redirect detected. TLS is not implemented yet.\n");
                }
                /* Root-relative redirect. */
                else if (location[0] == '/') {
                    uint32_t p = 0;

                    for (uint32_t i = 0;
                         i < location_length &&
                         location[i] != '#' &&
                         p < sizeof(redirect_path) - 1;
                         i++)
                        redirect_path[p++] = location[i];

                    redirect_path[p] = '\0';

                    uint32_t h = 0;

                    while (hostname[h] &&
                           h < sizeof(redirect_host) - 1) {
                        redirect_host[h] = hostname[h];
                        h++;
                    }

                    redirect_host[h] = '\0';
                }

                if (redirect_host[0] && redirect_path[0]) {
                    if (redirect_depth >= 5) {
                        serial_write("[HTTP] Maximum redirect limit reached.\n");
                    } else {
                        serial_write("[HTTP] Redirecting to ");
                        serial_write(redirect_host);
                        serial_write(redirect_path);
                        serial_write("\n");

                        redirect_depth++;

                        shell_callurl(redirect_host, redirect_path);

                        redirect_depth--;
                        return;
                    }
                }
            } else {
                serial_write("[HTTP] Redirect response has no usable Location header.\n");
            }
        }
    }

    serial_write("\n========== HTTP RESPONSE ==========\n");

    for (uint32_t i = 0; i < received_total; i++) {
        uint8_t ch = response[i];

        if (ch == '\r' || ch == '\n' || ch == '\t' ||
            (ch >= 32 && ch <= 126))
            serial_write_char((char)ch);
        else
            serial_write_char('.');
    }

    serial_write("\n");

    if (received_total == TCP_MAX_DATA)
        serial_write("[HTTP] Response truncated at receive-buffer limit.\n");

    serial_write("========== END HTTP RESPONSE ======\n\n");
}

static void shell_dispatch(int argc, char *argv[])
{
    if (argc == 0)
        return;

    shell_last_status = SHELL_STATUS_SUCCESS;

    /* General commands */

    if (shell_equals(argv[0], "help")) {
        shell_help();
    }
    else if (shell_equals(argv[0], "clear")) {
        shell_clear();
    }
    else if (shell_equals(argv[0], "info")) {
        shell_info();
    }

    else if (shell_equals(argv[0], "crypto")) {
        if (argc != 2) {
            serial_write("Usage: crypto test | crypto sha512-test | crypto x25519-test | crypto ed25519-test | crypto cert-test | crypto hmac-test | crypto hkdf-test | crypto chacha-test | crypto poly1305-test | crypto aead-test\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else if (shell_equals(argv[1], "test")) {
            int result = sha256_self_test();
            serial_write("\n========== SHA-256 SELF-TEST ==========\n");
            if (result == 0) {
                serial_write("[SHA-256] Tests ............ PASS\n");
                serial_write("Results: 2 passed, 0 failed\n");
            } else {
                serial_write("[SHA-256] Tests ............ FAIL\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            serial_write("=======================================\n");
        }
        else if (shell_equals(argv[1], "sha512-test")) {
            int result = sha512_self_test();
            serial_write("\\n========== SHA-512 SELF-TEST ==========\\n");
            if (result == 0) {
                serial_write("[SHA-512] Empty input ........ PASS\\n");
                serial_write("[SHA-512] abc vector ......... PASS\\n");
                serial_write("[SHA-512] Streaming update ... PASS\\n");
                serial_write("Results: 3 passed, 0 failed\\n");
            } else {
                serial_write("[SHA-512] Self-test .......... FAIL\\n");
                serial_write("Results: FAILED\\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            serial_write("=======================================\\n");
        }
        else if (shell_equals(argv[1], "x25519-test")) {
            int result = x25519_self_test();
            serial_write("\n========== X25519 SELF-TEST (RFC 7748) ==========\n");
            if (result == 0) {
                serial_write("[X25519] Alice public key ...... PASS\n");
                serial_write("[X25519] Bob public key ........ PASS\n");
                serial_write("[X25519] Shared secret .......... PASS\n");
                serial_write("[X25519] Low-order rejection .... PASS\n");
                serial_write("Results: 4 passed, 0 failed\n");
            } else {
                serial_write("[X25519] RFC 7748 tests ......... FAIL\n");
                serial_write("Results: FAILED\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            serial_write("===============================================\n");
        }
        else if (shell_equals(argv[1], "ed25519-test")) {
            int result = ed25519_self_test();
            serial_write("\n========== ED25519 SELF-TEST (RFC 8032) ==========\n");
            if (result == 0) {
                serial_write("[Ed25519] Public-key vectors .... PASS\n");
                serial_write("[Ed25519] Signature vectors ...... PASS\n");
                serial_write("[Ed25519] Valid signature verify . PASS\n");
                serial_write("[Ed25519] Tamper rejection ....... PASS\n");
                serial_write("[Ed25519] Invalid key/scalar ..... PASS\n");
                serial_write("Results: 5 passed, 0 failed\n");
            } else {
                serial_write("[Ed25519] RFC 8032 tests ......... FAIL\n");
                serial_write("Results: FAILED\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            serial_write("===============================================\n");
        }
        else if (shell_equals(argv[1], "cert-test")) {
            int result = aos_cert_self_test();
            serial_write("\\n========== ANGELOS CERTIFICATE SELF-TEST ==========\\n");
            if (result == 0) {
                serial_write("[AOS-CERT] Certificate issuance .... PASS\\n");
                serial_write("[AOS-CERT] Trusted issuer check ..... PASS\\n");
                serial_write("[AOS-CERT] Signature verification .. PASS\\n");
                serial_write("[AOS-CERT] Validity period .......... PASS\\n");
                serial_write("[AOS-CERT] Identity match .......... PASS\\n");
                serial_write("[AOS-CERT] Tamper rejection ......... PASS\\n");
                serial_write("Results: 6 passed, 0 failed\\n");
            } else {
                serial_write("[AOS-CERT] Self-test ............... FAIL\\n");
                serial_write("Results: FAILED\\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            serial_write("==================================================\\n");
         }
        else if (shell_equals(argv[1], "hmac-test")) {
            int result = hmac_sha256_self_test();
            serial_write("\n========== HMAC-SHA256 SELF-TEST ==========\n");
            if (result == 0) {
                serial_write("[RFC 4231] Test vectors .... PASS\n");
                serial_write("Results: 5 passed, 0 failed\n");
            } else {
                serial_write("[HMAC-SHA256] Tests ........ FAIL\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            serial_write("===========================================\n");
        }
        else if (shell_equals(argv[1], "hkdf-test")) {
            int result = hkdf_sha256_self_test();
            serial_write("\n========== HKDF-SHA256 SELF-TEST ==========\n");
            if (result == 0) {
                serial_write("[RFC 5869] Test vector 1 .... PASS\n");
                serial_write("Results: 1 passed, 0 failed\n");
            } else {
                serial_write("[RFC 5869] Test vector 1 .... FAIL\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            serial_write("===========================================\n");
        }
        else if (shell_equals(argv[1], "chacha-test")) {
            int result = chacha20_self_test();
            serial_write("\n========== CHACHA20 SELF-TEST ==========\n");
            if (result == 0) {
                serial_write("[RFC 8439] Block function ... PASS\n");
                serial_write("[ChaCha20] Round trip ........ PASS\n");
                serial_write("Results: 2 passed, 0 failed\n");
            } else {
                serial_write("[ChaCha20] Self-test ........ FAIL\n");
                serial_write("Results: FAILED\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            serial_write("========================================\n");
        }
        else if (shell_equals(argv[1], "poly1305-test")) {
            int result = poly1305_self_test();
            serial_write("\n========== POLY1305 SELF-TEST ==========\n");
            if (result == 0) {
                serial_write("[RFC 8439] Test vectors ... PASS\n");
                serial_write("[Poly1305] Empty message ... PASS\n");
                serial_write("[Poly1305] Verify negative . PASS\n");
                serial_write("Results: 3 passed, 0 failed\n");
            } else {
                serial_write("[Poly1305] Self-test ..... FAIL\n");
                serial_write("Results: FAILED\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            serial_write("=======================================\n");
        }
        else if (shell_equals(argv[1], "aead-test")) {
            int result = chacha20_poly1305_self_test();
            serial_write("\n========== CHACHA20-POLY1305 AEAD TEST =========\n");
            if (result == 0) {
                serial_write("[ChaCha20-Poly1305] Self-tests ... PASS\n");
                serial_write("Results: PASS\n");
            } else {
                serial_write("[ChaCha20-Poly1305] Self-tests ... FAIL\n");
                serial_write("Results: FAILED\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            serial_write("===============================================\n");
        }
        else {
            serial_write("Unknown crypto test command.\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
    }

    else if (shell_equals(argv[0], "rng")) {
        if (argc == 2 && shell_equals(argv[1], "status")) {
            serial_write("\n========== SECURE RNG STATUS ==========\n");

            if (rng_is_ready()) {
                serial_write("[RNG] Status: READY\n");
                serial_write("[RNG] Entropy source: ");

                if (rng_get_entropy_source() == RNG_ENTROPY_RDSEED)
                    serial_write("RDSEED\n");
                else if (rng_get_entropy_source() == RNG_ENTROPY_RDRAND)
                    serial_write("RDRAND\n");
                else
                    serial_write("UNKNOWN\n");

                serial_write("[RNG] Generate/reseed counter: ");
                serial_write_number(rng_get_reseed_counter());
                serial_write("\n[RNG] Bytes since reseed: ");
                serial_write_number(rng_get_generated_bytes());
                serial_write("\n");
            } else {
                serial_write("[RNG] Status: UNAVAILABLE\n");
                serial_write("[RNG] Reason: ");
                serial_write(rng_get_failure_reason());
                serial_write("\n[RNG] Secure random requests are disabled.\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }

            serial_write("=======================================\n");
        }
        else if (argc == 2 && shell_equals(argv[1], "test")) {
            serial_write("\n========== HMAC-DRBG SELF-TEST =========\n");

            if (rng_self_test() == 0) {
                serial_write("[HMAC-DRBG] First output block ... PASS\n");
                serial_write("[HMAC-DRBG] Second output block .. PASS\n");
                serial_write("Results: 2 passed, 0 failed\n");
            } else {
                serial_write("[HMAC-DRBG] Known-answer test ..... FAIL\n");
                serial_write("Results: FAILED\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }

            serial_write("========================================\n");
        }
        else if (argc == 3 && shell_equals(argv[1], "bytes")) {
            uint32_t count = 0;
            uint8_t random_bytes[64];

            if (!shell_parse_u32(argv[2], &count) || count == 0 || count > sizeof(random_bytes)) {
                serial_write("Usage: rng bytes <1-64>\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            else if (!rng_generate(random_bytes, count)) {
                serial_write("[RNG] Secure random generation failed or RNG is unavailable.\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            else {
                serial_write("[RNG] Random bytes (hex):\n");

                for (uint32_t i = 0; i < count; i++) {
                    serial_write_hex_byte(random_bytes[i]);
                    if ((i & 15U) == 15U || i + 1 == count)
                        serial_write("\n");
                    else
                        serial_write(" ");
                }
            }

            for (uint32_t i = 0; i < sizeof(random_bytes); i++)
                random_bytes[i] = 0;
        }
        else {
            serial_write("Usage: rng status | rng test | rng bytes <1-64>\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
    }

    else if (shell_equals(argv[0], "callurl")) {
        if (argc < 2 || argc > 3) {
            serial_write("Usage: callurl <hostname-or-ip> [/path]\n");
            serial_write("Example: callurl example.com / \n");
            serial_write("Note: plain HTTP on port 80 only; HTTPS is not implemented yet.\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else {
            shell_callurl(argv[1], argc == 3 ? argv[2] : "/");
        }
    }

    /* Network commands */

    else if (shell_equals(argv[0], "net")) {

        if (argc < 2) {
            serial_write("\nNetwork commands:\n");
            serial_write("  net info       - Show network configuration\n");
            serial_write("  net dhcp       - Show DHCP configuration\n");
            serial_write("  net status     - Show network status\n");
            serial_write("  net devices    - List network devices\n");
            serial_write("  net adapters   - List network adapters\n");
            serial_write("  net use <index>- Select default adapter\n");
            serial_write("  net stats      - Show network statistics\n");
            serial_write("  net arp        - Resolve default gateway MAC\n");
            serial_write("  net dns <host> - Resolve a hostname\n");
            serial_write("  net ping <ip>  - Ping an IP or hostname\n");
            serial_write("  net hw         - Show RTL8139 registers\n");
            serial_write("  net poll       - Poll receive ring\n");
            serial_write("  net scan       - Discover network controllers\n");
            serial_write("  net hardware   - Show hardware information\n");
            serial_write("  net drivers    - List network drivers\n");
            serial_write("  net probe      - Probe network hardware\n\n");
        }

        else if (shell_equals(argv[1], "info")) {
            uint32_t local_ip = ipv4_get_local_ip();
            uint32_t gateway_ip = ipv4_get_gateway_ip();
            uint32_t subnet = ipv4_get_subnet_mask();

            struct net_device *device = netdev_get_default();

            serial_write("\n========== NETWORK CONFIGURATION ==========\n");

            serial_write("Driver: ");
            serial_write(device ? device->name : "None");
            serial_write("\n");

            serial_write("Local IPv4: ");
            serial_write_number((local_ip >> 24) & 255);
            serial_write_char('.');
            serial_write_number((local_ip >> 16) & 255);
            serial_write_char('.');
            serial_write_number((local_ip >> 8) & 255);
            serial_write_char('.');
            serial_write_number(local_ip & 255);
            serial_write("\n");

            serial_write("Subnet Mask: ");
            serial_write_number((subnet >> 24) & 255);
            serial_write_char('.');
            serial_write_number((subnet >> 16) & 255);
            serial_write_char('.');
            serial_write_number((subnet >> 8) & 255);
            serial_write_char('.');
            serial_write_number(subnet & 255);
            serial_write("\n");

            serial_write("Default Gateway: ");
            serial_write_number((gateway_ip >> 24) & 255);
            serial_write_char('.');
            serial_write_number((gateway_ip >> 16) & 255);
            serial_write_char('.');
            serial_write_number((gateway_ip >> 8) & 255);
            serial_write_char('.');
            serial_write_number(gateway_ip & 255);
            serial_write("\n");

            serial_write("============================================\n\n");
        }

        else if (shell_equals(argv[1], "dhcp")) {
            uint8_t state = dhcp_get_state();

            serial_write("\n========== DHCP CONFIGURATION ==========\n");

            serial_write("DHCP State: ");

            switch (state) {
                case DHCP_STATE_OFF:
                    serial_write("OFF");
                    break;

                case DHCP_STATE_DISCOVER:
                    serial_write("DISCOVER");
                    break;

                case DHCP_STATE_REQUEST:
                    serial_write("REQUEST");
                    break;

                case DHCP_STATE_BOUND:
                    serial_write("BOUND");
                    break;

                case DHCP_STATE_FAILED:
                    serial_write("FAILED");
                    break;
                case DHCP_STATE_RENEWING:
                    serial_write("RENEWING");
                    break;

                case DHCP_STATE_REBINDING:
                    serial_write("REBINDING");
                    break;

                default:
                    serial_write("UNKNOWN");
                    break;
            }

            serial_write("\n");

            serial_write("Configured: ");
            serial_write(dhcp_is_configured() ? "YES\n" : "NO\n");

            serial_write("Assigned IPv4: ");
            uint32_t ip = ipv4_get_local_ip();

            serial_write_number((ip >> 24) & 255);
            serial_write_char('.');
            serial_write_number((ip >> 16) & 255);
            serial_write_char('.');
            serial_write_number((ip >> 8) & 255);
            serial_write_char('.');
            serial_write_number(ip & 255);
            serial_write("\n");

            serial_write("Subnet Mask: ");
            uint32_t mask = ipv4_get_subnet_mask();

            serial_write_number((mask >> 24) & 255);
            serial_write_char('.');
            serial_write_number((mask >> 16) & 255);
            serial_write_char('.');
            serial_write_number((mask >> 8) & 255);
            serial_write_char('.');
            serial_write_number(mask & 255);
            serial_write("\n");

            serial_write("Gateway: ");
            uint32_t gateway = ipv4_get_gateway_ip();

            serial_write_number((gateway >> 24) & 255);
            serial_write_char('.');
            serial_write_number((gateway >> 16) & 255);
            serial_write_char('.');
            serial_write_number((gateway >> 8) & 255);
            serial_write_char('.');
            serial_write_number(gateway & 255);
            serial_write("\n");

            serial_write("Lease Duration: ");
            serial_write_number(dhcp_get_lease_time());
            serial_write(" seconds\n");

            serial_write("Remaining Lease: ");
            serial_write_number(dhcp_get_remaining_lease_time());
            serial_write(" seconds\n");

            serial_write("T1 Renewal: ");
            serial_write_number(dhcp_get_renewal_time());
            serial_write(" seconds\n");

            serial_write("T2 Rebinding: ");
            serial_write_number(dhcp_get_rebinding_time());
            serial_write(" seconds\n");

            serial_write("DHCP Server: ");
            uint32_t server = dhcp_get_server_ip();
            serial_write_number((server >> 24) & 255);
            serial_write_char('.');
            serial_write_number((server >> 16) & 255);
            serial_write_char('.');
            serial_write_number((server >> 8) & 255);
            serial_write_char('.');
            serial_write_number(server & 255);
            serial_write("\n");

            serial_write("DNS Server: ");
            uint32_t dns = dhcp_get_dns_server();
            serial_write_number((dns >> 24) & 255);
            serial_write_char('.');
            serial_write_number((dns >> 16) & 255);
            serial_write_char('.');
            serial_write_number((dns >> 8) & 255);
            serial_write_char('.');
            serial_write_number(dns & 255);
            serial_write("\n");

            serial_write("========================================\n\n");
        }

        else if (shell_equals(argv[1], "arp")) {
            if (net_arp_gateway()) {
                serial_write("[NET] Gateway ARP request sent or gateway already cached.\n");
            }
            else {
                serial_write("[NET] Could not send gateway ARP request.\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
        }

        else if (shell_equals(argv[1], "dns")) {
            uint32_t resolved_ip;

            if (argc < 3) {
                serial_write("Usage: net dns <hostname>\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            else {
                serial_write("[DNS] Resolving ");
                serial_write(argv[2]);
                serial_write("...\n");

                if (dns_resolve(argv[2], &resolved_ip)) {
                    serial_write("[DNS] Resolved: ");

                    serial_write_number((resolved_ip >> 24) & 255);
                    serial_write_char('.');
                    serial_write_number((resolved_ip >> 16) & 255);
                    serial_write_char('.');
                    serial_write_number((resolved_ip >> 8) & 255);
                    serial_write_char('.');
                    serial_write_number(resolved_ip & 255);

                    serial_write("\n");
                }
                else {
                    serial_write("[DNS] Resolution failed or timed out.\n");
                    shell_last_status = SHELL_STATUS_FAILURE;
                }
            }
        }

        else if (shell_equals(argv[1], "ping")) {
            uint32_t destination;

            if (argc < 3) {
                serial_write("Usage: net ping <IPv4 address | hostname>\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            else {
                if (!shell_parse_ipv4(argv[2], &destination)) {
                    serial_write("[DNS] Resolving hostname...\n");

                    if (!dns_resolve(argv[2], &destination)) {
                        serial_write("[DNS] Could not resolve hostname.\n");
                        shell_last_status = SHELL_STATUS_FAILURE;
                    }
                    else {
                        serial_write("[DNS] Resolved to ");

                        serial_write_number((destination >> 24) & 255);
                        serial_write_char('.');
                        serial_write_number((destination >> 16) & 255);
                        serial_write_char('.');
                        serial_write_number((destination >> 8) & 255);
                        serial_write_char('.');
                        serial_write_number(destination & 255);

                        serial_write("\n");
                    }
                }

                if (shell_last_status == SHELL_STATUS_SUCCESS) {
                    uint32_t received_before = icmp_get_received_count();

                    serial_write("[ICMP] Sending Echo Request...\n");

                    if (!icmp_send_echo_request(destination, 0xA05, 1)) {
                        serial_write("[ICMP] Request not transmitted.\n");
                        serial_write("[ICMP] The destination may need ARP resolution first.\n");
                        shell_last_status = SHELL_STATUS_FAILURE;
                    }
                    else {
                        serial_write("[ICMP] Echo request transmitted.\n");

                        for (volatile uint32_t i = 0; i < 10000000; i++) {
                            net_poll();

                            if (icmp_get_received_count() > received_before)
                                break;
                        }

                        if (icmp_get_received_count() > received_before) {
                            serial_write("[ICMP] Echo Reply received!\n");
                        }
                        else {
                            serial_write("[ICMP] No Echo Reply received.\n");
                            shell_last_status = SHELL_STATUS_FAILURE;
                        }
                    }
                }
            }
        }

        else if (shell_equals(argv[1], "tcp")) {
            if (argc >= 7 && shell_equals(argv[2], "send")) {
                uint32_t remote_ip;
                uint32_t local_port;
                uint32_t remote_port;
                uint32_t data_length = (uint32_t)shell_string_length(argv[6]);

                if (!shell_parse_ipv4(argv[3], &remote_ip) ||
                    !shell_parse_u32(argv[4], &local_port) ||
                    !shell_parse_u32(argv[5], &remote_port) ||
                    local_port == 0 || local_port > 65535 ||
                    remote_port == 0 || remote_port > 65535 ||
                    data_length == 0 || data_length > TCP_MAX_DATA) {
                    serial_write("\nUsage: net tcp send <ip> <local-port> <remote-port> \"text\"\n\n");
                    shell_last_status = SHELL_STATUS_FAILURE;
                }
                else if (tcp_send(remote_ip, (uint16_t)local_port,
                                  (uint16_t)remote_port,
                                  (const uint8_t *)argv[6],
                                  (uint16_t)data_length)) {
                    serial_write("\n[TCP] Sent ");
                    serial_write_number(data_length);
                    serial_write(" bytes.\n\n");
                }
                else {
                    serial_write("\n[TCP] Send failed. Check that the connection is established.\n\n");
                    shell_last_status = SHELL_STATUS_FAILURE;
                }
            }
            else if (argc >= 6 && shell_equals(argv[2], "read")) {
                uint32_t remote_ip;
                uint32_t local_port;
                uint32_t remote_port;

                if (!shell_parse_ipv4(argv[3], &remote_ip) ||
                    !shell_parse_u32(argv[4], &local_port) ||
                    !shell_parse_u32(argv[5], &remote_port) ||
                    local_port == 0 || local_port > 65535 ||
                    remote_port == 0 || remote_port > 65535) {
                    serial_write("\nUsage: net tcp read <ip> <local-port> <remote-port>\n\n");
                    shell_last_status = SHELL_STATUS_FAILURE;
                }
                else {
                    uint8_t data[TCP_MAX_DATA];
                    int received = tcp_read(remote_ip,
                                             (uint16_t)local_port,
                                             (uint16_t)remote_port,
                                             data, sizeof(data));

                    serial_write("\n========== TCP RECEIVE BUFFER ==========\n");
                    if (received <= 0) {
                        serial_write("No buffered data available.\n");
                    }
                    else {
                        serial_write("Received ");
                        serial_write_number((uint32_t)received);
                        serial_write(" bytes:\n");

                        for (int i = 0; i < received; i++) {
                            uint8_t ch = data[i];

                            if (ch == '\r' || ch == '\n' || ch == '\t' ||
                                (ch >= 32 && ch <= 126))
                                serial_write_char((char)ch);
                            else
                                serial_write_char('.');
                        }
                        serial_write("\n");
                    }
                    serial_write("=========================================\n\n");
                }
            }
            else if (argc >= 3 && shell_equals(argv[2], "status")) {
                net_poll();

                uint32_t count = tcp_get_connection_count();

                serial_write("\n========== TCP CONNECTIONS ==========\n");
                serial_write("Active connections: ");
                serial_write_number(count);
                serial_write("\n");

                for (uint32_t i = 0; i < count; i++) {
                    struct tcp_connection connection;

                    if (!tcp_get_connection(i, &connection))
                        continue;

                    serial_write("\n[");
                    serial_write_number(i);
                    serial_write("] ");

                    serial_write("Remote: ");
                    serial_write_number((connection.remote_ip >> 24) & 255);
                    serial_write_char('.');
                    serial_write_number((connection.remote_ip >> 16) & 255);
                    serial_write_char('.');
                    serial_write_number((connection.remote_ip >> 8) & 255);
                    serial_write_char('.');
                    serial_write_number(connection.remote_ip & 255);

                    serial_write_char(':');
                    serial_write_number(connection.remote_port);

                    serial_write("\n    Local port: ");
                    serial_write_number(connection.local_port);

                    serial_write("\n    State: ");

                    switch (connection.state) {
                        case TCP_STATE_SYN_SENT:
                            serial_write("SYN_SENT");
                            break;
                        case TCP_STATE_SYN_RECEIVED:
                            serial_write("SYN_RECEIVED");
                            break;
                        case TCP_STATE_ESTABLISHED:
                            serial_write("ESTABLISHED");
                            break;
                        case TCP_STATE_FIN_WAIT:
                            serial_write("FIN_WAIT");
                            break;
                        case TCP_STATE_CLOSE_WAIT:
                            serial_write("CLOSE_WAIT");
                            break;
                        case TCP_STATE_LAST_ACK:
                            serial_write("LAST_ACK");
                            break;
                        case TCP_STATE_TIME_WAIT:
                            serial_write("TIME_WAIT");
                            break;
                        default:
                            serial_write("CLOSED/UNKNOWN");
                            break;
                    }

                    serial_write("\n    TX bytes: ");
                    serial_write_number(connection.tx_bytes);
                    serial_write("\n    RX bytes: ");
                    serial_write_number(connection.rx_bytes);
                    serial_write("\n");
                }

                serial_write("\n=====================================\n\n");
            }
            else if (argc >= 4) {
                uint32_t destination_ip;
                uint32_t destination_port;

                if (!shell_parse_ipv4(argv[2], &destination_ip) ||
                    !shell_parse_u32(argv[3], &destination_port) ||
                    destination_port == 0 ||
                    destination_port > 65535) {
                    serial_write("\nUsage: net tcp <IPv4-address> <port>\n\n");
                    shell_last_status = SHELL_STATUS_FAILURE;
                }
                else {
                    uint16_t local_port = 0;

                    serial_write("\n[TCP] Connecting to ");

                    serial_write_number((destination_ip >> 24) & 255);
                    serial_write_char('.');
                    serial_write_number((destination_ip >> 16) & 255);
                    serial_write_char('.');
                    serial_write_number((destination_ip >> 8) & 255);
                    serial_write_char('.');
                    serial_write_number(destination_ip & 255);

                    serial_write_char(':');
                    serial_write_number(destination_port);
                    serial_write("\n");

                    if (!tcp_connect_ex(
                        destination_ip,
                        (uint16_t)destination_port,
                        &local_port
                    )) {
                        serial_write("[TCP] Could not start connection.\n\n");
                        shell_last_status = SHELL_STATUS_FAILURE;
                    }
                    else {
                        /* Poll for incoming handshake packets. */
                        for (uint32_t i = 0; i < 50000; i++)
                            net_poll();

                        int state = tcp_get_state(
                            destination_ip,
                            local_port,
                            (uint16_t)destination_port
                        );

                        serial_write("[TCP] Local port: ");
                        serial_write_number(local_port);
                        serial_write("\n[TCP] State: ");

                        if (state == TCP_STATE_ESTABLISHED) {
                            serial_write("ESTABLISHED\n");
                            serial_write("[TCP] Connection established.\n");
                        }
                        else if (state == TCP_STATE_SYN_SENT) {
                            serial_write("SYN_SENT\n");
                            serial_write("[TCP] Handshake pending; try 'net tcp status'.\n");
                        }
                        else {
                            serial_write("CLOSED/UNKNOWN\n");
                            serial_write("[TCP] Connection did not establish.\n");
                            shell_last_status = SHELL_STATUS_FAILURE;
                        }

                        serial_write("\n");
                    }
                }
            }
            else {
                serial_write("\nTCP commands:\n");
                serial_write("  net tcp <ip> <port> - Connect to a TCP endpoint\n");
                serial_write("  net tcp status      - List active TCP connections\n");
                serial_write("  net tcp send <ip> <local> <remote> \"text\" - Send TCP data\n");
                serial_write("  net tcp read <ip> <local> <remote> - Read buffered TCP data\n\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
        }

        else if (shell_equals(argv[1], "stats")) {
            serial_write("\n========== NETWORK STATISTICS ==========\n");

            serial_write("Received Ethernet frames: ");
            serial_write_number(ethernet_get_rx_count());
            serial_write("\n");

            serial_write("Transmitted Ethernet frames: ");
            serial_write_number(ethernet_get_tx_count());
            serial_write("\n");

            serial_write("ARP cache entries: ");
            serial_write_number(net_get_arp_count());
            serial_write("\n");

            serial_write("ICMP Echo Requests sent: ");
            serial_write_number(icmp_get_sent_count());
            serial_write("\n");

            serial_write("ICMP Echo Replies received: ");
            serial_write_number(icmp_get_received_count());
            serial_write("\n");

            serial_write("========================================\n\n");
        }

        else if (shell_equals(argv[1], "hw")) {
            serial_write("\n========== RTL8139 HARDWARE ==========\n");

            serial_write("Command Register: ");
            serial_write_number(rtl8139_debug_cr());
            serial_write("\n");

            serial_write("Current Buffer: ");
            serial_write_number(rtl8139_debug_cbr());
            serial_write("\n");

            serial_write("Read Pointer: ");
            serial_write_number(rtl8139_debug_capr());
            serial_write("\n");

            serial_write("Interrupt Status: ");
            serial_write_number(rtl8139_debug_isr());
            serial_write("\n");

            serial_write("Receive Configuration: ");
            serial_write_number(rtl8139_debug_rcr());
            serial_write("\n");

            serial_write("RX Ring Offset: ");
            serial_write_number(rtl8139_debug_rx_offset());
            serial_write("\n");

            serial_write("======================================\n\n");
        }

        else if (shell_equals(argv[1], "poll")) {
            net_poll();

            serial_write("[NET] Receive ring polled.\n");
            serial_write("Received frames: ");
            serial_write_number(ethernet_get_rx_count());
            serial_write("\n");
        }

        else if (shell_equals(argv[1], "devices")) {
            uint32_t count = netdev_get_count();

            serial_write("\n========== NETWORK DEVICES ==========\n");

            if (count == 0)
                serial_write("No network devices registered.\n");

            for (uint32_t i = 0; i < count; i++) {
                struct net_device *device = netdev_get_device(i);

                if (!device)
                    continue;

                struct net_device *active = netdev_get_default();

                serial_write("[");
                serial_write_number(i);
                serial_write("] ");
                serial_write(device->name);

                if (device == active)
                    serial_write(" [DEFAULT]");

                serial_write("\n    MAC: ");

                const char hex[] = "0123456789ABCDEF";

                for (uint32_t j = 0; j < 6; j++) {
                    serial_write_char(hex[device->mac_address[j] >> 4]);
                    serial_write_char(hex[device->mac_address[j] & 0x0F]);

                    if (j != 5)
                        serial_write_char(':');
                }

                serial_write("\n    Status: ");

                if (device->status == NETDEV_STATUS_UP)
                    serial_write("UP\n");
                else
                    serial_write("DOWN\n");
            }

            serial_write("=====================================\n\n");
        }

        else if (shell_equals(argv[1], "adapters")) {
            serial_write("\n========== NETWORK ADAPTERS ==========\n");

            serial_write("Registered adapters: ");
            serial_write_number(netdev_get_count());
            serial_write("\n");

            struct net_device *device = netdev_get_default();

            if (device) {
                serial_write("Default adapter: ");
                serial_write(device->name);
                serial_write("\n");
            }
            else {
                serial_write("Default adapter: None\n");
            }

            serial_write("======================================\n\n");
        }

        else if (shell_equals(argv[1], "status")) {
            serial_write("\n========== NETWORK STATUS ==========\n");

            serial_write("Network stack: ");

            if (net_is_initialized())
                serial_write("INITIALIZED\n");
            else
                serial_write("NOT INITIALIZED\n");

            serial_write("Registered devices: ");
            serial_write_number(netdev_get_count());
            serial_write("\n");

            struct net_device *device = netdev_get_default();

            if (device) {
                serial_write("Active adapter: ");
                serial_write(device->name);
                serial_write("\n");

                serial_write("Adapter state: ");

                if (device->status == NETDEV_STATUS_UP)
                    serial_write("UP\n");
                else
                    serial_write("DOWN\n");
            }
            else {
                serial_write("Active adapter: None\n");
            }

            serial_write("====================================\n\n");
        }

        else if (shell_equals(argv[1], "use")) {
            uint32_t index = 0;

            if (argc < 3 || !shell_parse_u32(argv[2], &index)) {
                serial_write("\nUsage: net use <device-index>\n\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            else if (netdev_set_default(index) != 0) {
                serial_write("\n[NET] Unable to select network adapter.\n");
                serial_write("[NET] Check that the device exists and is UP.\n\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
            else {
                struct net_device *device = netdev_get_default();

                serial_write("\n[NET] Default adapter changed to: ");
                serial_write(device ? device->name : "None");
                serial_write("\n\n");
            }
        }

        else if (shell_equals(argv[1], "scan")) {
            uint32_t count = net_discovery_scan();

            serial_write("\n========== NETWORK HARDWARE SCAN ==========\n");
            serial_write("Network controllers found: ");
            serial_write_number(count);
            serial_write("\n");

            char hex[] = "0123456789ABCDEF";
            char id[5];

            for (uint32_t i = 0; i < count; i++) {
                const struct net_discovered_device *device =
                    net_discovery_get_device(i);

                if (!device || !device->pci)
                    continue;

                serial_write("\n[");
                serial_write_number(i);
                serial_write("] ");
                serial_write(device->device_name);
                serial_write("\n");

                serial_write("    Vendor: ");
                serial_write(device->vendor_name);
                serial_write("\n");

                serial_write("    Type: ");
                serial_write(device->device_type);
                serial_write("\n");

                serial_write("    PCI ID: ");

                uint16_t vendor = device->pci->vendor_id;
                uint16_t device_id = device->pci->device_id;

                id[0] = hex[(vendor >> 12) & 0xF];
                id[1] = hex[(vendor >> 8) & 0xF];
                id[2] = hex[(vendor >> 4) & 0xF];
                id[3] = hex[vendor & 0xF];
                id[4] = '\0';

                serial_write(id);
                serial_write(":");

                id[0] = hex[(device_id >> 12) & 0xF];
                id[1] = hex[(device_id >> 8) & 0xF];
                id[2] = hex[(device_id >> 4) & 0xF];
                id[3] = hex[device_id & 0xF];
                id[4] = '\0';

                serial_write(id);
                serial_write("\n");

                serial_write("    Driver: ");
                serial_write(device->driver_name ?
                    device->driver_name : "None");

                serial_write("\n    Status: ");
                serial_write(device->driver_status);
                serial_write("\n");
            }

            serial_write("\n============================================\n");
        }

        else if (shell_equals(argv[1], "hardware")) {
            uint32_t count = net_discovery_get_count();

            serial_write("\n========== NETWORK HARDWARE ==========\n");

            if (count == 0)
                serial_write("No scan results. Run 'net scan' first.\n");

            for (uint32_t i = 0; i < count; i++) {
                const struct net_discovered_device *device =
                    net_discovery_get_device(i);

                if (!device || !device->pci)
                    continue;

                serial_write("\nDevice: ");
                serial_write(device->device_name);

                serial_write("\nVendor: ");
                serial_write(device->vendor_name);

                serial_write("\nType: ");
                serial_write(device->device_type);

                serial_write("\nPCI location: ");
                serial_write_number(device->pci->bus);
                serial_write_char(':');
                serial_write_number(device->pci->device);
                serial_write_char('.');
                serial_write_number(device->pci->function);

                serial_write("\nDriver: ");
                serial_write(device->driver_name ?
                    device->driver_name : "None");

                serial_write("\nDriver status: ");
                serial_write(device->driver_status);
                serial_write("\n");
            }

            serial_write("\n======================================\n");
        }

        else if (shell_equals(argv[1], "drivers")) {
            serial_write("\n========== NETWORK DRIVER REGISTRY ==========\n");

            uint32_t count = net_driver_manager_get_driver_count();

            serial_write("Registered drivers: ");
            serial_write_number(count);
            serial_write("\n");

            char hex[] = "0123456789ABCDEF";

            for (uint32_t i = 0; i < count; i++) {
                uint16_t vendor =
                    net_driver_manager_get_driver_vendor_id(i);

                uint16_t device =
                    net_driver_manager_get_driver_device_id(i);

                serial_write("\n[");
                serial_write_number(i);
                serial_write("] ");

                serial_write(net_driver_manager_get_driver_name(i));
                serial_write("\n    PCI Vendor: ");

                char id[5];

                id[0] = hex[(vendor >> 12) & 0xF];
                id[1] = hex[(vendor >> 8) & 0xF];
                id[2] = hex[(vendor >> 4) & 0xF];
                id[3] = hex[vendor & 0xF];
                id[4] = '\0';

                serial_write(id);
                serial_write("\n    PCI Device: ");

                id[0] = hex[(device >> 12) & 0xF];
                id[1] = hex[(device >> 8) & 0xF];
                id[2] = hex[(device >> 4) & 0xF];
                id[3] = hex[device & 0xF];
                id[4] = '\0';

                serial_write(id);
                serial_write("\n");
            }

            serial_write("\n=============================================\n");
        }

        else if (shell_equals(argv[1], "probe")) {
            serial_write("\n========== NETWORK HARDWARE PROBE ==========\n");

            int initialized = net_driver_manager_init();

            uint32_t count =
                net_driver_manager_get_device_count();

            serial_write("Detected controllers: ");
            serial_write_number(count);
            serial_write("\n");

            serial_write("Initialized drivers: ");
            serial_write_number((uint32_t)initialized);
            serial_write("\n");

            for (uint32_t i = 0; i < count; i++) {
                const struct net_driver_device *device =
                    net_driver_manager_get_device(i);

                if (!device || !device->pci)
                    continue;

                serial_write("\n[");
                serial_write_number(i);
                serial_write("] ");

                serial_write(device->driver_name ?
                    device->driver_name : "Unknown device");

                serial_write("\n    Status: ");
                serial_write(
                    net_driver_manager_status(device->status)
                );

                serial_write("\n");
            }

            serial_write("\n============================================\n");
        }

        else {
            serial_write("\nNetwork commands:\n");
            serial_write("  net info       - Show network configuration\n");
            serial_write("  net dhcp       - Show DHCP configuration\n");
            serial_write("  net stats      - Show network statistics\n");
            serial_write("  net arp        - Resolve default gateway MAC\n");
            serial_write("  net hw         - Show RTL8139 registers\n");
            serial_write("  net poll       - Poll receive ring\n");
            serial_write("  net ping <ip>  - Ping an IP or hostname\n");
            serial_write("  net dns <host> - Resolve a hostname\n");
            serial_write("  net devices    - List network devices\n");
            serial_write("  net adapters   - List network adapters\n");
            serial_write("  net status     - Show network status\n");
            serial_write("  net use <index>- Select default adapter\n");
            serial_write("  net scan       - Discover PCI network controllers\n");
            serial_write("  net hardware   - Show hardware information\n");
            serial_write("  net drivers    - List registered drivers\n");
            serial_write("  net probe      - Probe network hardware\n\n");

            shell_last_status = SHELL_STATUS_FAILURE;
        }
    }

    /* System information */

    else if (shell_equals(argv[0], "version")) {
        shell_version();
    }
    else if (shell_equals(argv[0], "uptime")) {
        shell_uptime();
    }
    else if (shell_equals(argv[0], "date")) {
        shell_date();
    }
    else if (shell_equals(argv[0], "time")) {
        shell_time();
    }
    else if (shell_equals(argv[0], "memory")) {
        shell_memory();
    }

    /* AOS executable commands */

    else if (shell_equals(argv[0], "aosinfo")) {
        if (argc < 2) {
            serial_write("\nUsage: aosinfo <filename>\n\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else {
            shell_aos_info(argv[1]);
        }
    }
    else if (shell_equals(argv[0], "aoscheck")) {
        if (argc < 2) {
            serial_write("\nUsage: aoscheck <filename>\n\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else {
            shell_aos_check(argv[1]);
        }
    }
    else if (shell_equals(argv[0], "aostest")) {
        shell_aos_test();
    }
    else if (shell_equals(argv[0], "import")) {
        if (argc < 2) {
            serial_write("\nUsage: import <destination-filename>\n\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else {
            shell_import(argv[1]);
        }
    }

    /* Text and aliases */

    else if (shell_equals(argv[0], "echo")) {
        serial_write("\n");

        for (int i = 1; i < argc; i++) {
            if (i > 1)
                serial_write(" ");

            serial_write(argv[i]);
        }

        serial_write("\n\n");
    }
    else if (shell_equals(argv[0], "alias")) {
        if (argc == 1) {
            shell_list_aliases();
        }
        else {
            char *equal = argv[1];

            while (*equal && *equal != '=')
                equal++;

            if (*equal == '=') {
                *equal++ = '\0';
                shell_create_alias(argv[1], equal);
            }
            else {
                serial_write("\nUsage: alias name=command\n\n");
                shell_last_status = SHELL_STATUS_FAILURE;
            }
        }
    }
    else if (shell_equals(argv[0], "unalias")) {
        if (argc < 2) {
            serial_write("\nUsage: unalias name\n\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else {
            shell_remove_alias(argv[1]);
        }
    }

    /* Power management */

    else if (shell_equals(argv[0], "reboot")) {
        shell_reboot();
    }
    else if (shell_equals(argv[0], "shutdown")) {
        __asm__ volatile ("cli" ::: "memory");

        if (!acpi_shutdown()) {
            serial_write("\nACPI shutdown failed.\n");
            serial_write("The system has been halted safely.\n");

            shell_last_status = SHELL_STATUS_FAILURE;
            kernel_halt();
        }
    }

    /* Disk commands */

    else if (shell_equals(argv[0], "disk")) {
        shell_disk_list();
    }
    else if (shell_equals(argv[0], "diskwrite")) {
    uint32_t device_index = 0;
    uint64_t lba = 0;
    uint32_t byte_value = 0;

    if (argc < 4 ||
        !shell_parse_u32(argv[1], &device_index) ||
        !shell_parse_u64(argv[2], &lba) ||
        !shell_parse_u32(argv[3], &byte_value) ||
        device_index > 255 ||
        byte_value > 255) {
        serial_write("Usage: diskwrite <device> <LBA> <byte 0-255>\n");
    } else {
        shell_disk_write(device_index, lba, (uint8_t)byte_value);
    }
}

else if (shell_equals(argv[0], "diskread")) {
        uint32_t device_index = 0;
        uint64_t lba = 0;

        if (argc < 3 ||
            !shell_parse_u32(argv[1], &device_index) ||
            !shell_parse_u64(argv[2], &lba) ||
            device_index > 255) {

            serial_write("\nUsage: diskread <device-index> <LBA>\n");
            serial_write("Example: diskread 1 268435456\n\n");

            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else {
            shell_disk_read(device_index, lba);
        }
    }

    
else if (shell_equals(argv[0], "diskinfo")) {
    uint32_t device = 0;

    if (argc != 2 || !shell_parse_u32(argv[1], &device)) {
        serial_write("Usage: diskinfo <device>\n");
    } else {
        shell_disk_info(device);
    }
}
else if (shell_equals(argv[0], "diskflush")) {
    uint32_t device = 0;

    if (argc != 2 || !shell_parse_u32(argv[1], &device) ||
        device > 255) {
        serial_write("Usage: diskflush <device>\n");
    } else {
        shell_disk_flush(device);
    }
}
else if (shell_equals(argv[0], "diskverify")) {
    uint32_t device = 0;
    uint64_t lba = 0;
    uint32_t count = 0;

    if (argc != 4 ||
        !shell_parse_u32(argv[1], &device) ||
        !shell_parse_u64(argv[2], &lba) ||
        !shell_parse_u32(argv[3], &count) ||
        device > 255 || count > 65536) {
        serial_write("Usage: diskverify <device> <LBA> <count>\n");
    } else {
        shell_disk_verify(device, lba, count);
    }
}
else if (shell_equals(argv[0], "diskbench")) {
    uint32_t device = 0;
    uint64_t lba = 0;
    uint32_t count = 0;

    if (argc != 4 ||
        !shell_parse_u32(argv[1], &device) ||
        !shell_parse_u64(argv[2], &lba) ||
        !shell_parse_u32(argv[3], &count) ||
        device > 255 || count > 65536) {
        serial_write("Usage: diskbench <device> <LBA> <count>\n");
    } else {
        shell_disk_bench(device, lba, count);
    }
}

else if (shell_equals(argv[0], "partitions")) {
    uint32_t device = 0;

    if (argc != 2 || !shell_parse_u32(argv[1], &device)) {
        serial_write("Usage: partitions <device>\n");
    } else {
        shell_partitions(device);
    }
}

/* Filesystem commands */

    else if (shell_equals(argv[0], "crdir")) {
        shell_last_status =
            argc < 2 ? SHELL_STATUS_FAILURE :
            shell_fs_create_dir(argv[1]) ?
            SHELL_STATUS_SUCCESS : SHELL_STATUS_FAILURE;
    }
    else if (shell_equals(argv[0], "list")) {
        serial_write("\n");
        fs_list(shell_fs_list_output);
        serial_write("\n");
    }
    else if (shell_equals(argv[0], "sdir")) {
        shell_last_status =
            argc < 2 ? SHELL_STATUS_FAILURE :
            shell_fs_change_dir(argv[1]) ?
            SHELL_STATUS_SUCCESS : SHELL_STATUS_FAILURE;
    }
    else if (shell_equals(argv[0], "edit")) {
        if (argc < 2) {
            serial_write("\nUsage: edit <filename>\n\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else {
            shell_editor(argv[1]);
        }
    }
    else if (shell_equals(argv[0], "crf")) {
        shell_last_status =
            argc < 2 ? SHELL_STATUS_FAILURE :
            shell_fs_create_file(argv[1]) ?
            SHELL_STATUS_SUCCESS : SHELL_STATUS_FAILURE;
    }
    else if (shell_equals(argv[0], "src")) {
        shell_last_status =
            argc < 2 ? SHELL_STATUS_FAILURE :
            shell_fs_read(argv[1]) ?
            SHELL_STATUS_SUCCESS : SHELL_STATUS_FAILURE;
    }
    else if (shell_equals(argv[0], "write")) {
        if (argc < 3) {
            serial_write("\nUsage: write <filename> <text>\n\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else {
            char contents[SHELL_INPUT_SIZE];
            uint32_t position = 0;

            for (int i = 2; i < argc; i++) {
                if (i > 2 && position < SHELL_INPUT_SIZE - 1)
                    contents[position++] = ' ';

                for (uint32_t j = 0;
                     argv[i][j] && position < SHELL_INPUT_SIZE - 1;
                     j++) {
                    contents[position++] = argv[i][j];
                }
            }

            contents[position] = '\0';

            shell_last_status =
                shell_fs_write(argv[1], contents) ?
                SHELL_STATUS_SUCCESS : SHELL_STATUS_FAILURE;
        }
    }
    else if (shell_equals(argv[0], "rm")) {
        shell_last_status =
            argc < 2 ? SHELL_STATUS_FAILURE :
            shell_fs_remove(argv[1]) ?
            SHELL_STATUS_SUCCESS : SHELL_STATUS_FAILURE;
    }
    else if (shell_equals(argv[0], "pwd")) {
        serial_write("\n");
        fs_pwd(shell_fs_pwd_output);
        serial_write("\n\n");
    }

    /* Hardware and PCI */

    else if (shell_equals(argv[0], "pci")) {
        shell_pci_list();
    }

    /* AEF loader */

    else if (shell_equals(argv[0], "aosload")) {
        if (argc < 2) {
            serial_write("\nUsage: aosload <file.aef>\n\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else {
            shell_aef_load(argv[1]);
        }
    }
    else if (shell_equals(argv[0], "aosunload")) {
        shell_aef_unload();
    }
    else if (shell_equals(argv[0], "aosloaded")) {
        shell_aef_loaded();
    }

    /* Filesystem tree operations */

    else if (shell_string_equals(argv[0], "tree")) {
        if (argc > 2) {
            serial_write("Usage: tree [path]\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else {
            shell_last_status = fs_tree(
                argc == 2 ? argv[1] : 0,
                shell_fs_list_output
            ) ? SHELL_STATUS_SUCCESS
              : SHELL_STATUS_FAILURE;

            if (shell_last_status == SHELL_STATUS_FAILURE)
                serial_write("Directory not found\n");
        }
    }
    else if (shell_string_equals(argv[0], "copy")) {
        if (argc != 3) {
            serial_write("Usage: copy <source> <destination>\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else if (fs_copy_file(argv[1], argv[2])) {
            serial_write("File copied successfully.\n");
            shell_last_status = SHELL_STATUS_SUCCESS;
        }
        else {
            serial_write("Error: Could not copy file.\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
    }
    else if (shell_string_equals(argv[0], "move")) {
        if (argc != 3) {
            serial_write("Usage: move <source> <destination>\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
        else if (fs_move_file(argv[1], argv[2])) {
            serial_write("File moved successfully.\n");
            shell_last_status = SHELL_STATUS_SUCCESS;
        }
        else {
            serial_write("Error: Could not move file.\n");
            shell_last_status = SHELL_STATUS_FAILURE;
        }
    }

    /* Unknown command */

    else {
        serial_write("\nUnknown command: ");
        serial_write(argv[0]);
        serial_write("\nType 'help' to see available commands.\n\n");

        shell_last_status = SHELL_STATUS_FAILURE;
    }
}

static void shell_fs_list_output(const char *text)
{
    if (text == 0)
        return;

    serial_write(text);
}

static void shell_fs_pwd_output(const char *text)
{
    if (text == 0)
        return;

    serial_write(text);
}

static void shell_execute(char *command)
{
    char *argv[SHELL_MAX_ARGUMENTS];

    int argc = shell_parse_arguments(
        command,
        argv,
        SHELL_MAX_ARGUMENTS
    );

    if (argc == 0)
        return;

    /* DEBUG: Show parsed command arguments */
    serial_write("\n========== SHELL DEBUG ==========\n");

    serial_write("Command: ");
    serial_write(command);
    serial_write("\n");

    serial_write("Argument count: ");
    serial_write_number(argc);
    serial_write("\n");

    for (int i = 0; i < argc; i++)
    {
        serial_write("argv[");
        serial_write_number(i);
        serial_write("] = ");
        serial_write(argv[i]);
        serial_write("\n");
    }

    serial_write("=================================\n");

    int alias_index = shell_find_alias(argv[0]);

    if (alias_index >= 0)
    {
        char expansion[SHELL_INPUT_SIZE];

        shell_string_copy(
            expansion,
            aliases[alias_index].command
        );

        char *expanded[SHELL_MAX_ARGUMENTS];

        int expanded_count = shell_parse_arguments(
            expansion,
            expanded,
            SHELL_MAX_ARGUMENTS
        );

        for (int i = 1;
             i < argc && expanded_count < SHELL_MAX_ARGUMENTS;
             i++)
        {
            expanded[expanded_count++] = argv[i];
        }

        shell_dispatch(expanded_count, expanded);
        return;
    }

    shell_dispatch(argc, argv);
}

/* =========================================
   SHELL INPUT LOOP
   ========================================= */

static void shell_start(void)
{
    char input_line[SHELL_INPUT_SIZE];

    uint64_t input_length = 0;
    uint64_t cursor = 0;

    history_position = history_count;
    input_line[0] = '\0';
    history_draft[0] = '\0';

    shell_clear();

    serial_write("====================================\n");
    serial_write("          AngelOS Shell 1.6         \n");
    serial_write("====================================\n");
    serial_write("Welcome to AngelOS!\n");
    serial_write("Type 'help' to see available commands.\n\n");

    shell_print_prompt();

    for (;;) {
        __asm__ volatile ("cli" ::: "memory");

        int key = keyboard_getkey();

        __asm__ volatile ("sti" ::: "memory");

        /* Mouse drag selection of visible terminal history. */
        mouse_state_t angel_ms;
        mouse_get_state(&angel_ms);
        int angel_left_down = (angel_ms.buttons & MOUSE_BUTTON_LEFT) != 0;
        if (angel_left_down || angel_mouse_left_was_down) {
            graphics_console_mouse_select(angel_ms.x, angel_ms.y, angel_left_down);
        }
        angel_mouse_left_was_down = (uint8_t)angel_left_down;

        /* Automatically process incoming network packets */
        net_poll();

        /* Update graphics cursor */
        graphics_console_update_cursor(pit_get_ticks());

        /* Process mouse scrolling */
        int wheel = mouse_get_wheel_delta();

        if (wheel != 0) {
            graphics_console_scroll(wheel * 3);
        }

        /* Page Up */
        if (key == KEYBOARD_KEY_PAGE_UP) {
            graphics_console_scroll(10);
            continue;
        }

        /* Page Down */
        if (key == KEYBOARD_KEY_PAGE_DOWN) {
            graphics_console_scroll(-10);
            continue;
        }

        /* No keyboard input */
        if (key < 0) {
            __asm__ volatile ("hlt" ::: "memory");
            continue;
        }

        /* Shell keyboard shortcuts. */
        int angel_ctrl = keyboard_control_down();
        int angel_shift = keyboard_shift_down();

        if (angel_ctrl && key == 1) { /* Ctrl+A */
            shell_sel_anchor = 0; shell_sel_end = input_length;
            shell_sel_active = input_length != 0;
            shell_selection_redraw(input_line, input_length, cursor);
            continue;
        }
        if (angel_ctrl && key == 3) { /* Ctrl+C */
            if (shell_sel_active) {
                shell_selection_copy(input_line);
                shell_selection_clear();
                shell_redraw_line(input_line, input_length, cursor);
            } else if (graphics_console_selection_active()) {
                graphics_console_selection_copy(angel_clipboard, sizeof(angel_clipboard));
                graphics_console_selection_clear();
            } else {
                /* No selection: clear the current command line. */
                input_length = cursor = 0;
                input_line[0] = '\0';
                shell_selection_clear();
                shell_redraw_line(input_line, input_length, cursor);
            }
            continue;
        }
        if (angel_ctrl && key == 24) { /* Ctrl+X */
            if (shell_sel_active) {
                shell_selection_copy(input_line);
                shell_selection_delete(input_line, &input_length, &cursor);
                shell_redraw_line(input_line, input_length, cursor);
            } else if (graphics_console_selection_active()) {
                graphics_console_selection_copy(angel_clipboard, sizeof(angel_clipboard));
                graphics_console_selection_clear();
            }
            continue;
        }
        if (angel_ctrl && key == 22) { /* Ctrl+V */
            shell_selection_paste(input_line, &input_length, &cursor);
            shell_redraw_line(input_line, input_length, cursor);
            history_position = history_count;
            continue;
        }
        if (angel_ctrl && key == 12) { /* Ctrl+L */
            shell_clear();
            shell_print_prompt();
            shell_redraw_line(input_line, input_length, cursor);
            continue;
        }
        if (angel_ctrl && key == 21) { /* Ctrl+U */
            input_length = cursor = 0;
            input_line[0] = '\0';
            shell_selection_clear();
            shell_redraw_line(input_line, input_length, cursor);
            continue;
        }
        if (angel_ctrl && key == 11) { /* Ctrl+K */
            input_length = cursor;
            input_line[input_length] = '\0';
            shell_selection_clear();
            shell_redraw_line(input_line, input_length, cursor);
            continue;
        }
        if (angel_ctrl && key == 23) { /* Ctrl+W */
            uint64_t new_cursor = shell_word_left(input_line, cursor);
            while (cursor > new_cursor) {
                for (uint64_t i = cursor; i < input_length; i++) input_line[i - 1] = input_line[i];
                cursor--; input_length--;
            }
            input_line[input_length] = '\0';
            shell_selection_clear();
            shell_redraw_line(input_line, input_length, cursor);
            continue;
        }

        /* Enter */
        if (key == '\n') {
            serial_write("\r\n");

            input_line[input_length] = '\0';

            shell_history_save(input_line);

            history_position = history_count;
            history_draft[0] = '\0';

            shell_execute(input_line);

            input_length = 0;
            cursor = 0;
            input_line[0] = '\0';
            shell_selection_clear();

            shell_print_prompt();
            continue;
        }

        /* Backspace */
        if (key == '\b' || key == 0x7F) {
            if (shell_sel_active) {
                shell_selection_delete(input_line, &input_length, &cursor);
                shell_redraw_line(input_line, input_length, cursor);
            } else if (angel_ctrl && cursor) {
                uint64_t target = shell_word_left(input_line, cursor);
                while (cursor > target) {
                    for (uint64_t i = cursor; i < input_length; i++) input_line[i - 1] = input_line[i];
                    cursor--; input_length--;
                }
                input_line[input_length] = '\0';
                shell_redraw_line(input_line, input_length, cursor);
            } else shell_backspace(input_line, &input_length, &cursor);
            history_position = history_count;
            continue;
        }

        /* Tab completion */
        if (key == '\t') {
            shell_tab_complete(input_line, &input_length, &cursor);
            history_position = history_count;
            continue;
        }

        /* History Up */
        if (key == KEYBOARD_KEY_UP) {
            shell_history_up(input_line);

            input_length = shell_string_length(input_line);
            cursor = input_length;

            shell_redraw_line(input_line, input_length, cursor);
            continue;
        }

        /* History Down */
        if (key == KEYBOARD_KEY_DOWN) {
            shell_history_down(input_line);

            input_length = shell_string_length(input_line);
            cursor = input_length;

            shell_redraw_line(input_line, input_length, cursor);
            continue;
        }

        /* Left Arrow / Shift selection / Ctrl word navigation */
        if (key == KEYBOARD_KEY_LEFT) {
            uint64_t old_cursor = cursor;
            uint64_t next = angel_ctrl ? shell_word_left(input_line, cursor) :
                            (cursor ? cursor - 1 : 0);
            if (angel_shift) {
                if (!shell_sel_active) { shell_sel_anchor = old_cursor; shell_sel_active = 1; }
                shell_sel_end = next;
            } else shell_selection_clear();
            cursor = next;
            shell_redraw_line(input_line, input_length, cursor);
            continue;
        }

        /* Right Arrow / Shift selection / Ctrl word navigation */
        if (key == KEYBOARD_KEY_RIGHT) {
            uint64_t old_cursor = cursor;
            uint64_t next = angel_ctrl ? shell_word_right(input_line, input_length, cursor) :
                            (cursor < input_length ? cursor + 1 : input_length);
            if (angel_shift) {
                if (!shell_sel_active) { shell_sel_anchor = old_cursor; shell_sel_active = 1; }
                shell_sel_end = next;
            } else shell_selection_clear();
            cursor = next;
            shell_redraw_line(input_line, input_length, cursor);
            continue;
        }

        /* Home */
        if (key == KEYBOARD_KEY_HOME) {
            if (angel_shift) {
                if (!shell_sel_active) { shell_sel_anchor = cursor; shell_sel_active = 1; }
                shell_sel_end = 0;
            } else shell_selection_clear();
            cursor = 0;
            shell_redraw_line(input_line, input_length, cursor);
            continue;
        }

        /* End */
        if (key == KEYBOARD_KEY_END) {
            if (angel_shift) {
                if (!shell_sel_active) { shell_sel_anchor = cursor; shell_sel_active = 1; }
                shell_sel_end = input_length;
            } else shell_selection_clear();
            cursor = input_length;
            shell_redraw_line(input_line, input_length, cursor);
            continue;
        }

        /* Delete */
        if (key == KEYBOARD_KEY_DELETE) {
            shell_delete(input_line, &input_length, cursor);
            history_position = history_count;
            continue;
        }

        /* Ignore non-printable characters */
        if (key < 32 || key > 126)
            continue;

        /* Typing replaces the active selection. */
        if (shell_sel_active) {
            shell_selection_delete(input_line, &input_length, &cursor);
        }
        shell_insert_character(
            input_line,
            &input_length,
            &cursor,
            (char)key
        );

        history_position = history_count;
    }
}

/* =========================================
   HALOROOT KERNEL
   ========================================= */


void kernel_main(void)
{
    serial_init();

    serial_write("\n");
    serial_write("====================================\n");
    serial_write("             AngelOS                \n");
    serial_write("====================================\n");

    serial_write("[HaloRoot] Kernel entry reached.\n");

    if (limine_base_revision[2] != 0) {
        serial_write("[ERROR] Limine revision unsupported.\n");
        kernel_halt();
    }

    serial_write("[OK] Boot protocol initialized.\n");
    serial_write("[OK] Architecture: x86-64.\n");
    serial_write("[OK] Kernel: HaloRoot 1.6.\n");
    serial_write("[OK] Serial output initialized.\n");

    /* =====================================
       GDT AND TSS
       ===================================== */

    serial_write("\n========== CPU SEGMENTATION ==========\n");
    serial_write("[GDT] Initializing Global Descriptor Table...\n");

    if (!gdt_init()) {
        serial_write("[ERROR] GDT initialization failed.\n");
        kernel_halt();
    }

    serial_write("[GDT] Global Descriptor Table installed.\n");
    serial_write("[GDT] Kernel code segment: 0x08\n");
    serial_write("[GDT] Kernel data segment: 0x10\n");
    serial_write("[GDT] User data segment:   0x1B\n");
    serial_write("[GDT] User code segment:   0x23\n");

    serial_write("[TSS] Task State Segment loaded.\n");
    serial_write("[TSS] Ring 0 stack: ");
    serial_write_hex(gdt_get_kernel_stack());
    serial_write("\n");

    serial_write("[TSS] Double-fault IST1 stack: ");
    serial_write_hex(gdt_get_double_fault_stack());
    serial_write("\n");

    serial_write("[GDT] Segmentation initialized successfully.\n");

    /* =====================================
       IDT
       ===================================== */

    serial_write("\n[INTERRUPTS] Initializing IDT...\n");

    if (!interrupts_init()) {
        serial_write("[ERROR] IDT initialization failed.\n");
        kernel_halt();
    }

    serial_write("[INTERRUPTS] IDT installed successfully.\n");
    serial_write("[INTERRUPTS] 32 CPU exception handlers installed.\n");
    serial_write("[INTERRUPTS] 16 hardware IRQ handlers available.\n");

    serial_write("\nWelcome to AngelOS.\n");
    serial_write("HaloRoot is alive!\n\n");

    /* =====================================
       LIMINE MEMORY INFORMATION
       ===================================== */

    if (memmap_request.response == 0 ||
        kernel_address_request.response == 0 ||
        hhdm_request.response == 0) {

        serial_write("[ERROR] Required Limine response unavailable.\n");
        kernel_halt();
    }

    serial_write("[MEMORY] Memory map received.\n");

    uint64_t virtual_start = (uint64_t)(uintptr_t)__kernel_start;
    uint64_t virtual_end = (uint64_t)(uintptr_t)__kernel_end;

    uint64_t physical_base =
        kernel_address_request.response->physical_base;

    uint64_t virtual_base =
        kernel_address_request.response->virtual_base;

    if (virtual_start < virtual_base ||
        virtual_end < virtual_start) {

        serial_write("[ERROR] Invalid kernel address range.\n");
        kernel_halt();
    }

    uint64_t start_offset = virtual_start - virtual_base;
    uint64_t end_offset = virtual_end - virtual_base;

    if (start_offset > UINT64_MAX - physical_base ||
        end_offset > UINT64_MAX - physical_base) {

        serial_write("[ERROR] Kernel address overflow.\n");
        kernel_halt();
    }

    uint64_t kernel_physical_start =
        physical_base + start_offset;

    uint64_t kernel_physical_end =
        physical_base + end_offset;

    serial_write("[MEMORY] Kernel physical start: ");
    serial_write_hex(kernel_physical_start);
    serial_write("\n");

    serial_write("[MEMORY] Kernel physical end:   ");
    serial_write_hex(kernel_physical_end);
    serial_write("\n");

    /* =====================================
       PHYSICAL MEMORY MANAGER
       ===================================== */

    if (!pmm_init(
    memmap_request.response,
    kernel_physical_start,
    kernel_physical_end,
    hhdm_request.response->offset
)) {
        serial_write("[ERROR] PMM initialization failed.\n");
        kernel_halt();
    }

    serial_write("[PMM] Physical memory manager initialized.\n");
    serial_write("[PMM] Managed regions: ");
    serial_write_hex(pmm_get_region_count());
    serial_write("\n");
    serial_write("[PMM] Highest managed address: ");
    serial_write_hex(pmm_get_highest_address());
    serial_write("\n");
    serial_write("[PMM] Metadata bytes: ");
    serial_write_hex(pmm_get_metadata_bytes());
    serial_write("\n");

    serial_write("\n========== MEMORY STATISTICS ==========\n");

    serial_write("[PMM] Total managed pages: ");
    serial_write_hex(pmm_get_total_pages());
    serial_write("\n");

    serial_write("[PMM] Used pages:          ");
    serial_write_hex(pmm_get_used_pages());
    serial_write("\n");

    serial_write("[PMM] Free pages:          ");
    serial_write_hex(pmm_get_free_pages());
    serial_write("\n");

    serial_write("[PMM] Allocation count:    ");
    serial_write_hex(pmm_get_allocation_count());
    serial_write("\n");

    serial_write("[PMM] Release count:       ");
    serial_write_hex(pmm_get_release_count());
    serial_write("\n");

    serial_write("=======================================\n");

    uint64_t page = pmm_alloc_page();

    if (page == 0) {
        serial_write("[ERROR] Page allocation failed.\n");
        kernel_halt();
    }

    serial_write("\n[PMM] Allocated physical page at: ");
    serial_write_hex(page);
    serial_write("\n");

    if (!pmm_free_page(page)) {
        serial_write("[ERROR] Page release failed.\n");
        kernel_halt();
    }

    serial_write("[PMM] Page successfully released.\n");

    uint64_t kernel_page =
        kernel_physical_start & ~(PMM_PAGE_SIZE - 1);

    if (pmm_is_managed_page(kernel_page)) {
        if (!pmm_is_reserved_page(kernel_page)) {
            serial_write("[ERROR] Managed kernel page is not reserved!\\n");
            kernel_halt();
        }

        serial_write("[PMM] Kernel page reservation verified.\\n");

        if (pmm_free_page(kernel_page)) {
            serial_write("[ERROR] Reserved kernel page was freed!\\n");
            kernel_halt();
        }

        serial_write("[PMM] Kernel page cannot be released.\\n");
    } else {
        serial_write("[PMM] Kernel page is outside managed memory.\\n");
    }

    /* =====================================
       VIRTUAL MEMORY MANAGER
       ===================================== */

    if (!vmm_init(hhdm_request.response)) {
        serial_write("[ERROR] VMM initialization failed.\n");
        kernel_halt();
    }

    serial_write("\n========== VIRTUAL MEMORY ==========\n");

    serial_write("[VMM] HHDM offset: ");
    serial_write_hex(vmm_get_hhdm_offset());
    serial_write("\n");

    serial_write("[VMM] Active PML4 physical address: ");
    serial_write_hex(vmm_get_current_pml4());
    serial_write("\n");

    serial_write("[VMM] Paging environment detected.\n");
    serial_write("====================================\n");

    int vmm_test_result = vmm_address_space_test();

    if (vmm_test_result == 0) {
        serial_write("[VMM] Address-space test PASSED.\n");
    } else {
        serial_write("[VMM] Address-space test FAILED. Code: ");
        serial_write_hex((uint64_t)vmm_test_result);
        serial_write("\n");
    }

    /* =====================================
       GRAPHICS
       ===================================== */

    if (framebuffer_request.response &&
        graphics_init(framebuffer_request.response)) {

        serial_write("[GRAPHICS] Framebuffer initialized.\n");

        serial_write("[GRAPHICS] Resolution: ");
        serial_write_number(graphics_width());
        serial_write(" x ");
        serial_write_number(graphics_height());
        serial_write("\n");

    } else {
        serial_write("[GRAPHICS] Framebuffer unavailable or unsupported.\n");
    }

    /* =====================================
       KERNEL HEAP
       ===================================== */

    serial_write("\n========== KERNEL HEAP =============\n");

    if (!heap_init()) {
        serial_write("[ERROR] Kernel heap initialization failed.\n");
        kernel_halt();
    }

    serial_write("[HEAP] Kernel heap initialized.\n");

    /* =====================================
       CRYPTOGRAPHIC RANDOM GENERATOR
       ===================================== */

    serial_write("\n========== SECURE RANDOM GENERATOR =========\n");
    serial_write("[RNG] Detecting CPU entropy instructions...\n");

    if (rng_init()) {
        serial_write("[RNG] HMAC-DRBG-SHA256 initialized.\n");
        serial_write("[RNG] Entropy source: ");

        if (rng_get_entropy_source() == RNG_ENTROPY_RDSEED)
            serial_write("RDSEED\n");
        else if (rng_get_entropy_source() == RNG_ENTROPY_RDRAND)
            serial_write("RDRAND\n");
        else
            serial_write("UNKNOWN\n");
    } else {
        serial_write("[RNG] Secure RNG unavailable: ");
        serial_write(rng_get_failure_reason());
        serial_write("\n[RNG] Secure random requests will fail closed.\n");
    }

    serial_write("=============================================\n");

    /* =====================================
       PROCESS MANAGER
       ===================================== */

    serial_write("\n========== PROCESS MANAGER ==========\n");

    serial_write("[PROCESS] Initializing process manager...\n");

    if (!process_manager_init()) {
        serial_write("[ERROR] Process manager initialization failed.\n");
        kernel_halt();
    }

    serial_write("[PROCESS] Process manager initialized.\n");

    serial_write("[PROCESS] Running process self-test...\n");

    int process_result = process_test();

    if (process_result != 0) {
        serial_write("[ERROR] Process self-test FAILED. Code: ");
        serial_write_hex((uint64_t)process_result);
        serial_write("\n");
        kernel_halt();
    }

    serial_write("[PROCESS] Process creation test passed.\n");
    serial_write("[PROCESS] Address-space isolation test passed.\n");
    serial_write("[PROCESS] Kernel stack allocation test passed.\n");
    serial_write("[PROCESS] Process destruction test passed.\n");
    serial_write("[PROCESS] All process tests PASSED.\n");

    serial_write("=====================================\n");

    /* =====================================
       SCHEDULER
       ===================================== */

    serial_write("\n========== SCHEDULER ==============\n");

    if (!scheduler_init()) {
        serial_write("[SCHED] Scheduler initialization FAILED.\n");

        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }

    serial_write("[SCHED] Scheduler initialized.\n");

    /*
     * TEMPORARILY DISABLED:
     * Do not create or execute test tasks until
     * the context-switching path is verified.
     */

    /*
    if (!scheduler_test_start()) {
        serial_write("[SCHED] Test task creation FAILED.\n");

        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    */

    /*
    serial_write("[SCHED] Test tasks temporarily disabled.\n");

    serial_write("[SCHED] Created kernel task A.\n");
    serial_write("[SCHED] Created kernel task B.\n");
    serial_write("[SCHED] Waiting for timer scheduling.\n");
    */

    serial_write("==================================\n");

    /* =====================================
       KERNEL HEAP TESTS
       ===================================== */

    uint8_t *test_a = (uint8_t *)kmalloc(64);
    uint8_t *test_b = (uint8_t *)kmalloc(128);

    if (!test_a || !test_b) {
        serial_write("[ERROR] kmalloc test failed.\n");
        kernel_halt();
    }

    for (uint64_t i = 0; i < 64; i++)
        test_a[i] = 0xA5;

    for (uint64_t i = 0; i < 128; i++)
        test_b[i] = 0x5A;

    for (uint64_t i = 0; i < 64; i++) {
        if (test_a[i] != 0xA5) {
            serial_write("[ERROR] Heap memory test failed.\n");
            kernel_halt();
        }
    }

    for (uint64_t i = 0; i < 128; i++) {
        if (test_b[i] != 0x5A) {
            serial_write("[ERROR] Heap memory test failed.\n");
            kernel_halt();
        }
    }

    serial_write("[HEAP] Memory read/write test passed.\n");

    uint32_t *zero_test =
        (uint32_t *)kcalloc(16, sizeof(uint32_t));

    if (!zero_test) {
        serial_write("[ERROR] kcalloc allocation failed.\n");
        kernel_halt();
    }

    for (uint64_t i = 0; i < 16; i++) {
        if (zero_test[i] != 0) {
            serial_write("[ERROR] kcalloc zero test failed.\n");
            kernel_halt();
        }
    }

    serial_write("[HEAP] kcalloc test passed.\n");

    uint8_t *resized = (uint8_t *)krealloc(test_a, 128);

    if (!resized) {
        serial_write("[ERROR] krealloc failed.\n");
        kernel_halt();
    }

    for (uint64_t i = 0; i < 64; i++) {
        if (resized[i] != 0xA5) {
            serial_write("[ERROR] krealloc data preservation failed.\n");
            kernel_halt();
        }
    }

    serial_write("[HEAP] krealloc test passed.\n");

    kfree(resized);
    kfree(test_b);
    kfree(zero_test);

    serial_write("[HEAP] kfree test passed.\n");

    serial_write("\n[HEAP] Heap pages: ");
    serial_write_hex(heap_get_page_count());
    serial_write("\n");

    serial_write("[HEAP] Free blocks: ");
    serial_write_hex(heap_get_free_block_count());
    serial_write("\n");

    serial_write("====================================\n");
    serial_write("\n[OK] HaloRoot 1.5 memory tests complete.\n");

    /* =====================================
       ATA
       ===================================== */

    serial_write("\n========== ATA INITIALIZATION ==========\n");
    serial_write("[ATA] Probing legacy IDE channels...\n");

    uint32_t ata_devices = ata_init();

    if (ata_devices == 0) {
        serial_write("[ATA ERROR] No supported ATA disks detected.\n");
    } else {
        serial_write("[ATA] Detected disks: ");
        serial_write_number(ata_devices);
        serial_write("\n");

        for (uint32_t i = 0; i < ata_devices; i++) {
            const struct ata_device_info *device = ata_get_device(i);

            if (device) {
                serial_write("[ATA] Device model: ");
                serial_write(device->model);
                serial_write("\n");

                serial_write("[ATA] Sector count: ");
                serial_write_number((uint32_t)device->sectors);
                serial_write("\n");
            }
        }
    }

    /* =====================================
       FILESYSTEM
       ===================================== */

    serial_write("\n[FILESYSTEM] Initializing RAM filesystem...\n");

    if (!fs_init()) {
        serial_write("[ERROR] Filesystem initialization failed.\n");
        kernel_halt();
    }

    serial_write("[FILESYSTEM] RAM filesystem initialized.\n");
    serial_write("[FILESYSTEM] Root directory ready.\n");

    /* =====================================
       RTC
       ===================================== */

    serial_write("\n[RTC] Initializing hardware clock...\n");

    if (rtc_init())
        serial_write("[RTC] Hardware clock initialized.\n");
    else
        serial_write("[RTC] Warning: Hardware clock unavailable.\n");

    /* =====================================
       HARDWARE INTERRUPTS
       ===================================== */

    serial_write("\n========== HARDWARE INTERRUPTS ==========\n");

    pic_init();

    serial_write("[PIC] Master PIC remapped to vector 32.\n");
    serial_write("[PIC] Slave PIC remapped to vector 40.\n");

    serial_write("\n[PIT] Initializing system timer...\n");

    if (!pit_init(100)) {
        serial_write("[ERROR] PIT initialization failed.\n");
        kernel_halt();
    }

    serial_write("[PIT] Timer configured at 100 Hz.\n");

    serial_write("\n[KEYBOARD] Initializing keyboard driver...\n");

    if (!keyboard_init()) {
        serial_write("[ERROR] Keyboard initialization failed.\n");
        kernel_halt();
    }

    serial_write("\n[MOUSE] Initializing PS/2 mouse...\n");

    if (mouse_init()) {
        serial_write("[MOUSE] PS/2 mouse initialized.\n");
        pic_unmask_irq(12);
    if (graphics_width() && graphics_height()) {
        mouse_set_bounds((uint32_t)graphics_width(), (uint32_t)graphics_height());
    }
        serial_write("[MOUSE] IRQ12 enabled.\n");
    } else {
        serial_write("[MOUSE] Mouse unavailable; continuing without mouse.\n");
    }

    serial_write("[KEYBOARD] IRQ1 handler registered.\n");

    pic_unmask_irq(0);
    pic_unmask_irq(1);

    serial_write("[PIC] Timer IRQ0 enabled.\n");
    serial_write("[PIC] Keyboard IRQ1 enabled.\n");

    serial_write("\n[OK] Hardware interrupt handlers installed.\n");

    __asm__ volatile ("sti");

    serial_write("[HALOROOT] Interrupts enabled.\n");
    serial_write("[HALOROOT] System timer running.\n");

    /* =====================================
       PCI
       ===================================== */

    serial_write("\n[PCI] Enumerating PCI devices...\n");

    int pci_devices = pci_init();

    if (pci_devices < 0) {
        serial_write("[PCI] Enumeration failed.\n");
    } else {
        serial_write("[PCI] Detected devices: ");
        serial_write_number((uint32_t)pci_devices);
        serial_write("\n");
    }


    /* =====================================
       NETWORK DRIVER MANAGER
       ===================================== */
       serial_write("\n========== NETWORK DRIVER MANAGER ==========\n");
       int initialized_drivers = net_driver_manager_init();
       serial_write("[NET] Registered drivers: ");
       serial_write_number(net_driver_manager_get_driver_count());
       serial_write("\n");
       serial_write("[NET] Detected controllers: ");
       serial_write_number(net_driver_manager_get_device_count());
       serial_write("\n");
       serial_write("[NET] Initialized drivers: ");
       serial_write_number((uint32_t)initialized_drivers);
       serial_write("\n");
       if (initialized_drivers > 0) {
        serial_write("\n[NET] Network controller initialized.\n");
        if (net_init()) {
            serial_write("[NET] Ethernet stack initialized.\n");
            serial_write("[DHCP] Automatic configuration started.\n");
        } else {
            serial_write("[NET] Ethernet stack initialization failed.\n");
        }
    } else {
        serial_write("[NET] No supported network driver initialized.\n");
    }
    serial_write("\n");

    /* =====================================
       ANGELOS SPLASH SCREEN
       ===================================== */

    if (graphics_is_initialized()) {
        uint64_t w = graphics_width();
        uint64_t h = graphics_height();

        graphics_clear(0x101827);

        graphics_fill_rect(
            0, 0,
            w, h / 3,
            0x172A46
        );

        graphics_fill_rect(
            w / 10,
            h / 2,
            (w * 8) / 10,
            3,
            0x35B8A5
        );

        graphics_draw_text(
            w / 10,
            h / 3,
            "ANGELOS",
            0xFFFFFF,
            0x101827
        );

        graphics_draw_text(
            w / 10,
            h / 3 + 24,
            "HALOROOT KERNEL",
            0x9EDBD3,
            0x101827
        );

        graphics_draw_text(
            w / 10,
            h / 3 + 48,
            "GRAPHICS READY",
            0xFFFFFF,
            0x101827
        );
    }

    /* =====================================
       FRAMEBUFFER TEST
       ===================================== */

    if (graphics_is_initialized()) {
        graphics_clear(0x0000FF);

        graphics_draw_text(
            40, 40,
            "ANGELOS FRAMEBUFFER TEST",
            0xFFFFFF,
            0x0000FF
        );

        /* Continue booting instead of halting here. */
    }

    graphics_console_init();
    graphical_console_active = 1;
    shell_start();
}

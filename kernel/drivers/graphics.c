
#include "graphics.h"
#include "pit.h"

#include <stdint.h>

static volatile uint8_t *fb;

static uint64_t width;
static uint64_t height;
static uint64_t pitch;

static uint16_t bpp;

static uint8_t red_size, red_shift;
static uint8_t green_size, green_shift;
static uint8_t blue_size, blue_shift;

static uint8_t cursor_saved[7][2][4];
static uint64_t cursor_saved_x;
static uint64_t cursor_saved_y;

static int cursor_drawn;
static int cursor_visible = 1;
static uint64_t cursor_last_tick;
static int cursor_initialized;

static int ready;

/* =========================================
   FRAMEBUFFER
   ========================================= */

static uint32_t scale_channel(uint8_t value, uint8_t bits)
{
    if (!bits)
        return 0;

    if (bits >= 8)
        return value;

    return ((uint32_t)value * ((1U << bits) - 1U) + 127U) / 255U;
}

static uint32_t encode_rgb(uint32_t rgb)
{
    uint8_t r = (uint8_t)(rgb >> 16);
    uint8_t g = (uint8_t)(rgb >> 8);
    uint8_t b = (uint8_t)rgb;

    return
        (scale_channel(r, red_size) << red_shift) |
        (scale_channel(g, green_size) << green_shift) |
        (scale_channel(b, blue_size) << blue_shift);
}

int graphics_init(const struct limine_framebuffer_response *response)
{
    ready = 0;
    fb = 0;

    if (!response ||
        !response->framebuffer_count ||
        !response->framebuffers ||
        !response->framebuffers[0])
        return 0;

    const struct limine_framebuffer *f =
        response->framebuffers[0];

    if (!f->address ||
        !f->width ||
        !f->height ||
        !f->pitch ||
        f->memory_model != LIMINE_FRAMEBUFFER_RGB ||
        (f->bpp != 24 && f->bpp != 32))
        return 0;

    uint64_t bytes = f->bpp / 8;

    if (f->width > UINT64_MAX / bytes ||
        f->pitch < f->width * bytes)
        return 0;

    if (!f->red_mask_size ||
        !f->green_mask_size ||
        !f->blue_mask_size)
        return 0;

    if (f->red_mask_shift + f->red_mask_size > f->bpp ||
        f->green_mask_shift + f->green_mask_size > f->bpp ||
        f->blue_mask_shift + f->blue_mask_size > f->bpp)
        return 0;

    fb = (volatile uint8_t *)f->address;

    width = f->width;
    height = f->height;
    pitch = f->pitch;
    bpp = f->bpp;

    red_size = f->red_mask_size;
    red_shift = f->red_mask_shift;

    green_size = f->green_mask_size;
    green_shift = f->green_mask_shift;

    blue_size = f->blue_mask_size;
    blue_shift = f->blue_mask_shift;

    ready = 1;
    return 1;
}

int graphics_is_initialized(void)
{
    return ready;
}

uint64_t graphics_width(void)
{
    return ready ? width : 0;
}

uint64_t graphics_height(void)
{
    return ready ? height : 0;
}

void graphics_put_pixel(uint64_t x, uint64_t y, uint32_t rgb)
{
    if (!ready || x >= width || y >= height)
        return;

    uint32_t pixel = encode_rgb(rgb);
    uint64_t offset = y * pitch + x * (bpp / 8);
    uint8_t bytes = bpp / 8;

    for (uint8_t i = 0; i < bytes; i++)
        fb[offset + i] = (uint8_t)(pixel >> (i * 8));
}

void graphics_fill_rect(
    uint64_t x,
    uint64_t y,
    uint64_t w,
    uint64_t h,
    uint32_t rgb
)
{
    if (!ready || x >= width || y >= height)
        return;

    if (w > width - x)
        w = width - x;

    if (h > height - y)
        h = height - y;

    uint32_t pixel = encode_rgb(rgb);
    uint8_t bytes = bpp / 8;

    for (uint64_t yy = 0; yy < h; yy++) {
        uint64_t offset = (y + yy) * pitch + x * bytes;

        for (uint64_t xx = 0; xx < w; xx++) {
            for (uint8_t b = 0; b < bytes; b++) {
                fb[offset + xx * bytes + b] =
                    (uint8_t)(pixel >> (b * 8));
            }
        }
    }
}

void graphics_clear(uint32_t rgb)
{
    if (!ready)
        return;

    graphics_fill_rect(0, 0, width, height, rgb);
}

/* =========================================
   FONT
   ========================================= */

static const uint8_t font[36][5] = {
    {0x7E,0x11,0x11,0x11,0x7E},
    {0x7F,0x49,0x49,0x49,0x36},
    {0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},
    {0x7F,0x49,0x49,0x49,0x41},
    {0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F},
    {0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01},
    {0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F},
    {0x7F,0x04,0x08,0x10,0x7F},
    {0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},
    {0x3E,0x41,0x51,0x21,0x5E},
    {0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01},
    {0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F},
    {0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07},
    {0x61,0x51,0x49,0x45,0x43},

    {0x3E,0x51,0x49,0x45,0x3E},
    {0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46},
    {0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39},
    {0x3C,0x4A,0x49,0x49,0x30},
    {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},
    {0x06,0x49,0x49,0x29,0x1E}
};

static const uint8_t *get_glyph(char c)
{
    static const uint8_t space[5]      = {0,0,0,0,0};
    static const uint8_t dash[5]       = {0x08,0x08,0x08,0x08,0x08};
    static const uint8_t underscore[5] = {0x40,0x40,0x40,0x40,0x40};
    static const uint8_t period[5]     = {0x00,0x60,0x60,0x00,0x00};
    static const uint8_t comma[5]      = {0x00,0x40,0x60,0x00,0x00};
    static const uint8_t colon[5]      = {0x00,0x36,0x36,0x00,0x00};
    static const uint8_t semicolon[5]  = {0x00,0x56,0x36,0x00,0x00};
    static const uint8_t slash[5]      = {0x20,0x10,0x08,0x04,0x02};
    static const uint8_t backslash[5]  = {0x02,0x04,0x08,0x10,0x20};
    static const uint8_t plus[5]       = {0x08,0x08,0x3E,0x08,0x08};
    static const uint8_t equal[5]      = {0x14,0x14,0x14,0x14,0x14};
    static const uint8_t greater[5]    = {0x00,0x41,0x22,0x14,0x08};
    static const uint8_t less[5]       = {0x08,0x14,0x22,0x41,0x00};
    static const uint8_t question[5]   = {0x02,0x01,0x51,0x09,0x06};
    static const uint8_t exclamation[5]= {0x00,0x00,0x5F,0x00,0x00};
    static const uint8_t apostrophe[5] = {0x00,0x03,0x01,0x00,0x00};
    static const uint8_t quote[5]      = {0x00,0x07,0x00,0x07,0x00};
    static const uint8_t star[5]       = {0x14,0x08,0x3E,0x08,0x14};
    static const uint8_t hash[5]       = {0x14,0x7F,0x14,0x7F,0x14};
    static const uint8_t percent[5]    = {0x23,0x13,0x08,0x64,0x62};
    static const uint8_t at[5]         = {0x3E,0x41,0x5D,0x55,0x1E};
    static const uint8_t lparen[5]     = {0x00,0x1C,0x22,0x41,0x00};
    static const uint8_t rparen[5]     = {0x00,0x41,0x22,0x1C,0x00};
    static const uint8_t lbracket[5]   = {0x00,0x7F,0x41,0x41,0x00};
    static const uint8_t rbracket[5]   = {0x00,0x41,0x41,0x7F,0x00};
    static const uint8_t pipe[5]       = {0x00,0x00,0x7F,0x00,0x00};
    static const uint8_t tilde[5]      = {0x04,0x02,0x04,0x08,0x04};

    if (c >= 'a' && c <= 'z')
        c = (char)(c - 'a' + 'A');

    if (c >= 'A' && c <= 'Z')
        return font[c - 'A'];

    if (c >= '0' && c <= '9')
        return font[26 + c - '0'];

    switch (c) {
        case ' ': return space;
        case '-': return dash;
        case '_': return underscore;
        case '.': return period;
        case ',': return comma;
        case ':': return colon;
        case ';': return semicolon;
        case '/': return slash;
        case '\\': return backslash;
        case '+': return plus;
        case '=': return equal;
        case '>': return greater;
        case '<': return less;
        case '?': return question;
        case '!': return exclamation;
        case '\'': return apostrophe;
        case '"': return quote;
        case '*': return star;
        case '#': return hash;
        case '%': return percent;
        case '@': return at;
        case '(': return lparen;
        case ')': return rparen;
        case '[': return lbracket;
        case ']': return rbracket;
        case '|': return pipe;
        case '~': return tilde;
        default: return 0;
    }
}

static void draw_char(
    uint64_t x,
    uint64_t y,
    char c,
    uint32_t fg,
    uint32_t bg
)
{
    const uint8_t *glyph = get_glyph(c);

    for (uint64_t row = 0; row < 8; row++) {
        for (uint64_t col = 0; col < 6; col++) {
            int on =
                glyph &&
                row < 7 &&
                col < 5 &&
                (glyph[col] & (1U << row));

            graphics_put_pixel(
                x + col,
                y + row,
                on ? fg : bg
            );
        }
    }
}

void graphics_draw_text(
    uint64_t x,
    uint64_t y,
    const char *text,
    uint32_t fg,
    uint32_t bg
)
{
    if (!text)
        return;

    while (*text) {
        if (*text == '\n') {
            x = 0;
            y += 10;
        } else {
            draw_char(x, y, *text, fg, bg);
            x += 7;
        }

        text++;
    }
}

/* =========================================
   GRAPHICAL CONSOLE
   ========================================= */

#define CONSOLE_CHAR_WIDTH    7
#define CONSOLE_CHAR_HEIGHT   10

#define CONSOLE_BACKGROUND    0x101827
#define CONSOLE_FOREGROUND    0xE6EDF7
#define CONSOLE_ACCENT        0x35B8A5

#define CONSOLE_HISTORY_LINES 512
#define CONSOLE_MAX_COLUMNS   320

typedef struct {
    char character;
    uint8_t foreground;
    uint8_t background;
} console_cell_t;

static console_cell_t console_history[
    CONSOLE_HISTORY_LINES
][CONSOLE_MAX_COLUMNS];

static uint32_t console_current_fg = CONSOLE_FOREGROUND;
static uint32_t console_current_bg = CONSOLE_BACKGROUND;

static const uint32_t console_colors[8] = {
    0x1C1C1C,
    0xE05A5A,
    0x50C878,
    0xE5C07B,
    0x61AFEF,
    0xC678DD,
    0x35B8A5,
    0xE6EDF7
};

static const uint32_t console_bright_colors[8] = {
    0x808080,
    0xFF7070,
    0x70E890,
    0xFFE080,
    0x80BFFF,
    0xE090FF,
    0x70E8D8,
    0xFFFFFF
};

static uint32_t console_palette[18] = {
    CONSOLE_FOREGROUND,
    CONSOLE_BACKGROUND,

    0x1C1C1C,
    0xE05A5A,
    0x50C878,
    0xE5C07B,
    0x61AFEF,
    0xC678DD,
    0x35B8A5,
    0xE6EDF7,

    0x808080,
    0xFF7070,
    0x70E890,
    0xFFE080,
    0x80BFFF,
    0xE090FF,
    0x70E8D8,
    0xFFFFFF
};

static uint64_t console_x;
static uint64_t console_y;

static uint64_t console_column;
static uint64_t console_line;
static uint64_t console_view_offset;

static uint8_t ansi_state;
static uint32_t ansi_value;
static uint8_t ansi_has_value;

static void console_cursor_hide(void);
static void console_cursor_draw(void);

/* =========================================
   DIMENSIONS
   ========================================= */

static uint64_t console_columns(void)
{
    uint64_t columns = width / CONSOLE_CHAR_WIDTH;

    if (columns > CONSOLE_MAX_COLUMNS)
        columns = CONSOLE_MAX_COLUMNS;

    return columns;
}

static uint64_t console_rows(void)
{
    uint64_t rows = height / CONSOLE_CHAR_HEIGHT;

    if (rows > CONSOLE_HISTORY_LINES)
        rows = CONSOLE_HISTORY_LINES;

    return rows;
}

/* =========================================
   SCROLLBACK
   ========================================= */

static uint64_t console_oldest_line(void)
{
    if (console_line >= CONSOLE_HISTORY_LINES)
        return console_line - CONSOLE_HISTORY_LINES + 1;

    return 0;
}

static uint64_t console_display_top(void)
{
    uint64_t rows = console_rows();

    if (!rows)
        return 0;

    uint64_t top = 0;

    if (console_line >= rows)
        top = console_line - rows + 1;

    if (console_view_offset > top)
        top = 0;
    else
        top -= console_view_offset;

    uint64_t oldest = console_oldest_line();

    if (top < oldest)
        top = oldest;

    return top;
}

static uint64_t console_display_y(void)
{
    uint64_t top = console_display_top();

    if (console_line < top)
        return 0;

    return (console_line - top) * CONSOLE_CHAR_HEIGHT;
}

/* =========================================
   COLORS
   ========================================= */

static uint8_t console_color_index(uint32_t color)
{
    for (uint8_t i = 0; i < 18; i++) {
        if (console_palette[i] == color)
            return i;
    }

    return 0;
}

static uint32_t console_color_value(uint8_t index)
{
    if (index >= 18)
        return CONSOLE_FOREGROUND;

    return console_palette[index];
}

/* =========================================
   HISTORY
   ========================================= */

static void console_clear_history_line(uint64_t line)
{
    uint64_t index = line % CONSOLE_HISTORY_LINES;

    for (uint64_t x = 0; x < CONSOLE_MAX_COLUMNS; x++) {
        console_history[index][x].character = ' ';
        console_history[index][x].foreground = 0;
        console_history[index][x].background = 1;
    }
}

static void console_store_character(
    uint64_t line,
    uint64_t column,
    char character
)
{
    if (column >= console_columns())
        return;

    uint64_t index = line % CONSOLE_HISTORY_LINES;

    console_history[index][column].character = character;
    console_history[index][column].foreground =
        console_color_index(console_current_fg);
    console_history[index][column].background =
        console_color_index(console_current_bg);
}

/* =========================================
   CURSOR
   ========================================= */

static void console_cursor_hide(void)
{
    if (!ready || !cursor_drawn)
        return;

    uint8_t bytes = bpp / 8;

    for (uint64_t row = 0; row < 7; row++) {
        for (uint64_t col = 0; col < 2; col++) {
            uint64_t x = cursor_saved_x + col;
            uint64_t y = cursor_saved_y + row;

            if (x >= width || y >= height)
                continue;

            uint64_t offset = y * pitch + x * bytes;

            for (uint8_t b = 0; b < bytes; b++)
                fb[offset + b] = cursor_saved[row][col][b];
        }
    }

    cursor_drawn = 0;
}

static void console_cursor_draw(void)
{
    if (!ready ||
        !cursor_visible ||
        cursor_drawn ||
        console_view_offset != 0)
        return;

    uint64_t x = console_x;
    uint64_t y = console_y + 1;

    if (x + 2 > width || y + 7 > height)
        return;

    uint8_t bytes = bpp / 8;

    cursor_saved_x = x;
    cursor_saved_y = y;

    for (uint64_t row = 0; row < 7; row++) {
        for (uint64_t col = 0; col < 2; col++) {
            uint64_t offset =
                (y + row) * pitch + (x + col) * bytes;

            for (uint8_t b = 0; b < bytes; b++)
                cursor_saved[row][col][b] = fb[offset + b];
        }
    }

    graphics_fill_rect(
        x,
        y,
        2,
        7,
        CONSOLE_ACCENT
    );

    cursor_drawn = 1;
}

/* =========================================
   RENDER HISTORY
   ========================================= */


static void console_render_view(void);

static uint8_t console_selecting;
static uint8_t console_selection_valid;
static uint64_t console_sel_anchor_line, console_sel_anchor_col;
static uint64_t console_sel_end_line, console_sel_end_col;

static int console_cell_selected(uint64_t line, uint64_t col)
{
    if (!console_selection_valid) return 0;
    uint64_t al = console_sel_anchor_line, ac = console_sel_anchor_col;
    uint64_t bl = console_sel_end_line, bc = console_sel_end_col;
    if (al > bl || (al == bl && ac > bc)) {
        uint64_t t = al; al = bl; bl = t;
        t = ac; ac = bc; bc = t;
    }
    return (line > al || (line == al && col >= ac)) &&
           (line < bl || (line == bl && col <= bc));
}

void graphics_console_mouse_select(int32_t x, int32_t y, int pressed)
{
    if (!ready || width == 0 || height == 0) return;
    uint64_t cols = console_columns(), rows = console_rows();
    if (!cols || !rows) return;

    if (x < 0) x = 0;
    if (y < 0) y = 0;
    uint64_t col = (uint64_t)x / CONSOLE_CHAR_WIDTH;
    uint64_t row = (uint64_t)y / CONSOLE_CHAR_HEIGHT;
    if (col >= cols) col = cols - 1;
    if (row >= rows) row = rows - 1;

    uint64_t line = console_display_top() + row;
    if (line > console_line) line = console_line;
    uint64_t oldest = console_oldest_line();
    if (line < oldest) line = oldest;

    if (pressed && !console_selecting) {
        console_sel_anchor_line = line;
        console_sel_anchor_col = col;
        console_sel_end_line = line;
        console_sel_end_col = col;
        console_selection_valid = 1;
        console_selecting = 1;
    } else if (pressed && console_selecting) {
        console_sel_end_line = line;
        console_sel_end_col = col;
        console_selection_valid = 1;
    } else if (!pressed) {
        console_selecting = 0;
    }
    console_render_view();
}

void graphics_console_selection_clear(void)
{
    console_selecting = 0;
    console_selection_valid = 0;
    console_render_view();
}

int graphics_console_selection_active(void)
{
    return console_selection_valid;
}

uint64_t graphics_console_selection_copy(char *out, uint64_t capacity)
{
    if (!out || capacity == 0 || !console_selection_valid) return 0;

    uint64_t al = console_sel_anchor_line, ac = console_sel_anchor_col;
    uint64_t bl = console_sel_end_line, bc = console_sel_end_col;
    if (al > bl || (al == bl && ac > bc)) {
        uint64_t t = al; al = bl; bl = t;
        t = ac; ac = bc; bc = t;
    }

    uint64_t written = 0;
    for (uint64_t line = al; line <= bl && written + 1 < capacity; line++) {
        uint64_t index = line % CONSOLE_HISTORY_LINES;
        uint64_t first = line == al ? ac : 0;
        uint64_t last = line == bl ? bc : console_columns() - 1;
        if (last >= console_columns()) last = console_columns() - 1;

        uint64_t end = last + 1;
        while (end > first && console_history[index][end - 1].character == ' ')
            end--;

        for (uint64_t col = first; col < end && written + 1 < capacity; col++) {
            char ch = console_history[index][col].character;
            out[written++] = ch ? ch : ' ';
        }
        if (line != bl && written + 1 < capacity)
            out[written++] = '\n';
    }
    out[written] = '\0';
    return written;
}

static void console_render_view(void)
{
    if (!ready)
        return;

    console_cursor_hide();

    graphics_fill_rect(
        0,
        0,
        width,
        height,
        CONSOLE_BACKGROUND
    );

    uint64_t columns = console_columns();
    uint64_t rows = console_rows();
    uint64_t top = console_display_top();
    uint64_t oldest = console_oldest_line();

    for (uint64_t row = 0; row < rows; row++) {
        uint64_t line = top + row;

        if (line > console_line)
            break;

        if (line < oldest)
            continue;

        uint64_t index = line % CONSOLE_HISTORY_LINES;

        for (uint64_t column = 0; column < columns; column++) {
            console_cell_t *cell =
                &console_history[index][column];

            if (console_cell_selected(line, column)) {
                uint64_t px = column * CONSOLE_CHAR_WIDTH;
                uint64_t py = row * CONSOLE_CHAR_HEIGHT;
                const uint32_t outline = 0xF4C95D;

                draw_char(
                    px, py,
                    cell->character,
                    0x101827,
                    0x35B8A5
                );

                /* Draw only the outside perimeter of the selection. */
                if (row == 0 || !console_cell_selected(line - 1, column))
                    graphics_fill_rect(px, py, CONSOLE_CHAR_WIDTH, 1, outline);

                if (row + 1 >= rows || !console_cell_selected(line + 1, column))
                    graphics_fill_rect(px, py + CONSOLE_CHAR_HEIGHT - 1,
                                       CONSOLE_CHAR_WIDTH, 1, outline);

                if (column == 0 || !console_cell_selected(line, column - 1))
                    graphics_fill_rect(px, py, 1, CONSOLE_CHAR_HEIGHT, outline);

                if (column + 1 >= columns || !console_cell_selected(line, column + 1))
                    graphics_fill_rect(px + CONSOLE_CHAR_WIDTH - 1, py,
                                       1, CONSOLE_CHAR_HEIGHT, outline);
            } else {
                draw_char(
                    column * CONSOLE_CHAR_WIDTH,
                    row * CONSOLE_CHAR_HEIGHT,
                    cell->character,
                    console_color_value(cell->foreground),
                    console_color_value(cell->background)
                );
            }
        }
    }

    console_x = console_column * CONSOLE_CHAR_WIDTH;
    console_y = console_display_y();

    if (console_view_offset == 0)
        console_cursor_draw();
}

/* =========================================
   SCROLLING
   ========================================= */

void graphics_console_scroll(int lines)
{
    if (!ready || lines == 0)
        return;

    console_cursor_hide();

    uint64_t rows = console_rows();

    if (!rows)
        return;

    uint64_t bottom = 0;

    if (console_line >= rows)
        bottom = console_line - rows + 1;

    uint64_t oldest = console_oldest_line();
    uint64_t maximum_offset = 0;

    if (bottom > oldest)
        maximum_offset = bottom - oldest;

    if (console_view_offset > maximum_offset)
        console_view_offset = maximum_offset;

    if (lines > 0) {
        uint64_t amount = (uint64_t)lines;
        uint64_t remaining = maximum_offset - console_view_offset;

        if (amount > remaining)
            console_view_offset = maximum_offset;
        else
            console_view_offset += amount;
    } else {
        uint64_t amount = (uint64_t)(-(int64_t)lines);

        if (amount > console_view_offset)
            console_view_offset = 0;
        else
            console_view_offset -= amount;
    }

    console_render_view();
}

/* =========================================
   NEWLINE
   ========================================= */

static void console_newline(void)
{
    uint64_t old_top = console_display_top();

    console_column = 0;
    console_line++;

    console_clear_history_line(console_line);

    if (console_view_offset > 0)
        console_view_offset++;

    uint64_t new_top = console_display_top();

    console_x = 0;
    console_y = console_display_y();

    if (console_view_offset != 0)
        return;

    if (new_top != old_top) {
        console_render_view();
    } else {
        graphics_fill_rect(
            0,
            console_y,
            width,
            CONSOLE_CHAR_HEIGHT,
            CONSOLE_BACKGROUND
        );
    }
}

/* =========================================
   CLEAR
   ========================================= */

static void console_clear(void)
{
    console_cursor_hide();

    console_line = 0;
    console_column = 0;
    console_view_offset = 0;

    console_x = 0;
    console_y = 0;

    for (uint64_t line = 0; line < CONSOLE_HISTORY_LINES; line++)
        console_clear_history_line(line);

    graphics_clear(CONSOLE_BACKGROUND);
}

/* =========================================
   BACKSPACE
   ========================================= */

static void console_backspace(void)
{
    uint64_t columns = console_columns();

    if (!columns)
        return;

    if (console_column > 0) {
        console_column--;
    } else if (console_line > 0) {
        console_line--;
        console_column = columns - 1;
    } else {
        return;
    }

    console_store_character(console_line, console_column, ' ');

    console_x = console_column * CONSOLE_CHAR_WIDTH;
    console_y = console_display_y();

    if (console_view_offset == 0) {
        draw_char(
            console_x,
            console_y,
            ' ',
            console_current_fg,
            console_current_bg
        );
    }
}

/* =========================================
   CHARACTER OUTPUT
   ========================================= */

static void console_draw_character(char c)
{
    if (c == '\n') {
        console_newline();
        return;
    }

    if (c == '\r') {
        console_column = 0;
        console_x = 0;
        return;
    }

    if (c == '\b') {
        console_backspace();
        return;
    }

    if (c == '\t') {
        uint64_t spaces = 4 - (console_column % 4);

        while (spaces--)
            console_draw_character(' ');

        return;
    }

    if (c < 32 || c > 126 || width < CONSOLE_CHAR_WIDTH)
        return;

    uint64_t columns = console_columns();

    if (!columns)
        return;

    if (console_column >= columns)
        console_newline();

    console_store_character(
        console_line,
        console_column,
        c
    );

    console_x = console_column * CONSOLE_CHAR_WIDTH;
    console_y = console_display_y();

    if (console_view_offset == 0) {
        draw_char(
            console_x,
            console_y,
            c,
            console_current_fg,
            console_current_bg
        );
    }

    console_column++;
    console_x = console_column * CONSOLE_CHAR_WIDTH;
}

/* =========================================
   CURSOR MOVEMENT
   ========================================= */

static void console_cursor_move(uint32_t amount, char direction)
{
    if (!amount)
        amount = 1;

    uint64_t columns = console_columns();

    if (!columns)
        return;

    if (console_column >= columns)
        console_column = columns - 1;

    if (direction == 'C') {
        uint64_t remaining = columns - 1 - console_column;

        if (amount > remaining)
            console_column = columns - 1;
        else
            console_column += amount;
    } else if (direction == 'D') {
        if (amount > console_column)
            console_column = 0;
        else
            console_column -= amount;
    }

    console_x = console_column * CONSOLE_CHAR_WIDTH;
    console_y = console_display_y();
}

/* =========================================
   INITIALIZATION
   ========================================= */

void graphics_console_init(void)
{
    if (!ready)
        return;

    ansi_state = 0;
    ansi_value = 0;
    ansi_has_value = 0;

    console_current_fg = CONSOLE_FOREGROUND;
    console_current_bg = CONSOLE_BACKGROUND;

    cursor_drawn = 0;
    cursor_visible = 1;
    cursor_initialized = 0;

    console_clear();

    graphics_fill_rect(
        0,
        0,
        width,
        3,
        CONSOLE_ACCENT
    );
}

/* =========================================
   ANSI COLORS
   ========================================= */

static void console_set_ansi_color(uint32_t code)
{
    if (code == 0) {
        console_current_fg = CONSOLE_FOREGROUND;
        console_current_bg = CONSOLE_BACKGROUND;
        return;
    }

    if (code == 39) {
        console_current_fg = CONSOLE_FOREGROUND;
        return;
    }

    if (code == 49) {
        console_current_bg = CONSOLE_BACKGROUND;
        return;
    }

    if (code >= 30 && code <= 37) {
        console_current_fg = console_colors[code - 30];
        return;
    }

    if (code >= 40 && code <= 47) {
        console_current_bg = console_colors[code - 40];
        return;
    }

    if (code >= 90 && code <= 97) {
        console_current_fg =
            console_bright_colors[code - 90];
    }
}

/* =========================================
   ANSI PARSER
   ========================================= */

void graphics_console_putchar(char c)
{
    if (!ready)
        return;

    console_cursor_hide();

    if (ansi_state == 0) {
        if ((uint8_t)c == 0x1B) {
            ansi_state = 1;
            return;
        }

        console_draw_character(c);
        return;
    }

    if (ansi_state == 1) {
        if (c == '[') {
            ansi_state = 2;
            ansi_value = 0;
            ansi_has_value = 0;
        } else {
            ansi_state = 0;
        }

        return;
    }

    if (ansi_state == 2) {
        if (c >= '0' && c <= '9') {
            if (ansi_value < 100000)
                ansi_value =
                    ansi_value * 10 + (uint32_t)(c - '0');

            ansi_has_value = 1;
            return;
        }

        uint32_t amount = ansi_has_value ? ansi_value : 1;

        switch (c) {
            case 'C':
            case 'D':
                console_cursor_move(amount, c);
                break;

            case 'H':
                console_column = 0;
                console_line = console_display_top();
                console_x = 0;
                console_y = console_display_y();
                break;

            case 'J':
                if (amount == 2 || amount == 0)
                    console_clear();

                break;

            /*
             * ANSI K:
             * Erase from the cursor to the end of the line.
             * Update only those cells. Never redraw the
             * entire framebuffer here.
             */
            case 'K':
                if (console_column < console_columns()) {
                    uint64_t columns = console_columns();
                    uint64_t y = console_display_y();

                    for (
                        uint64_t column = console_column;
                        column < columns;
                        column++
                    ) {
                        console_store_character(
                            console_line,
                            column,
                            ' '
                        );

                        if (console_view_offset == 0) {
                            draw_char(
                                column * CONSOLE_CHAR_WIDTH,
                                y,
                                ' ',
                                console_current_fg,
                                console_current_bg
                            );
                        }
                    }
                }

                break;

            case 'm':
                console_set_ansi_color(
                    ansi_has_value ? ansi_value : 0
                );
                break;

            default:
                break;
        }

        ansi_state = 0;
        ansi_value = 0;
        ansi_has_value = 0;
    }
}

/* =========================================
   STRING OUTPUT
   ========================================= */

void graphics_console_write(const char *text)
{
    if (!text)
        return;

    while (*text)
        graphics_console_putchar(*text++);
}

/* =========================================
   BLINKING CURSOR
   ========================================= */

void graphics_console_update_cursor(uint64_t ticks)
{
    if (!ready)
        return;

    if (!cursor_initialized) {
        cursor_last_tick = ticks;
        cursor_initialized = 1;
    }

    if (ticks - cursor_last_tick >= 50) {
        cursor_last_tick = ticks;
        cursor_visible = !cursor_visible;

        if (!cursor_visible)
            console_cursor_hide();
    }

    if (cursor_visible)
        console_cursor_draw();
}

#include <stddef.h>
#include "screen.h"
#include "font.h"

#define CELL_W   FONT_WIDTH
#define CELL_H   (FONT_ROWS + 2)
#define COLS_MAX 200
#define ROWS_MAX 80
#define INK      0x00000000u
#define PAPER    0x00ffffffu

struct framebuffer {
    void *address;
    uint64_t width, height, pitch;
    uint16_t bpp;
    uint8_t model;
};

struct framebuffer_response {
    uint64_t revision;
    uint64_t count;
    struct framebuffer **buffers;
};

__attribute__((used, section(".limine_requests")))
static volatile struct {
    uint64_t id[4];
    uint64_t revision;
    struct framebuffer_response *response;
} request = {
    .id = { 0xc7b1dd30df4c8b88, 0x0a82e883a194f07b,
            0x9d5827dcd881dd75, 0xa3148604f6fab11b }
};

static uint8_t *pixels;
static uint64_t pitch, size;
static unsigned cols, rows, col, row;
static uint8_t cells[ROWS_MAX][COLS_MAX];

static void draw(unsigned r, unsigned c)
{
    uint8_t ch = cells[r][c];
    const uint16_t *glyph = font[ch >= 32 && ch < 127 ? ch - 32 : 0];
    for (unsigned y = 0; y < CELL_H; y++) {
        volatile uint32_t *line = (volatile uint32_t *)
            (pixels + (r * CELL_H + y) * pitch) + c * CELL_W;
        unsigned bits = y < FONT_ROWS ? glyph[y] : 0;
        if (r == row && c == col && y == FONT_ROWS)
            bits = (1u << CELL_W) - 1;
        for (unsigned x = 0; x < CELL_W; x++)
            line[x] = bits & (1u << (CELL_W - 1 - x)) ? INK : PAPER;
    }
}

static void line_feed(void)
{
    if (row + 1 < rows) {
        row++;
        return;
    }
    for (unsigned r = 0; r < rows; r++) {
        for (unsigned c = 0; c < cols; c++) {
            uint8_t ch = r + 1 < rows ? cells[r + 1][c] : 0;
            if (cells[r][c] == ch)
                continue;
            cells[r][c] = ch;
            draw(r, c);
        }
    }
}

void screen_put(uint8_t byte)
{
    if (!pixels)
        return;
    if ((byte & 0xc0) == 0x80)
        return;
    unsigned old_row = row, old_col = col;
    if (byte == '\r') {
        col = 0;
    } else if (byte == '\n') {
        line_feed();
    } else if (byte == '\b') {
        if (col) {
            col--;
        } else if (row) {
            row--;
            col = cols - 1;
        }
    } else if (byte >= 32 && byte != 127) {
        cells[row][col] = byte < 127 ? byte : '?';
        if (++col == cols) {
            col = 0;
            line_feed();
        }
    }
    draw(old_row, old_col);
    draw(row, col);
}

uint64_t screen_buffer(uint64_t *addr)
{
    *addr = (uintptr_t)pixels;
    return size;
}

void screen_init(void)
{
    struct framebuffer_response *response = request.response;
    if (!response || !response->count)
        return;
    const struct framebuffer *fb = response->buffers[0];
    if (fb->bpp != 32 || fb->model != 1 || fb->width < CELL_W || fb->height < CELL_H)
        return;
    pixels = fb->address;
    pitch = fb->pitch;
    size = fb->pitch * fb->height;
    cols = fb->width / CELL_W < COLS_MAX ? fb->width / CELL_W : COLS_MAX;
    rows = fb->height / CELL_H < ROWS_MAX ? fb->height / CELL_H : ROWS_MAX;
    for (uint64_t y = 0; y < fb->height; y++) {
        volatile uint32_t *line = (volatile uint32_t *)(pixels + y * pitch);
        for (uint64_t x = 0; x < fb->width; x++)
            line[x] = PAPER;
    }
}

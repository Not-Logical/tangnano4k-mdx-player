/* SH1106 driver (1.3" 128x64 OLED module), page addressing.
 * The SH1106 has 132 columns of display RAM; a 128-pixel panel is wired to
 * columns 2..129, so every column address is offset by OLED_COL_OFFSET. */
#include "oled.h"
#include "i2c.h"
#include "font6x8.h"

static uint8_t oled_addr = 0x3Cu;   /* 0x3D is tried too (address jumper) */
#define OLED_ADDR   oled_addr
#define CTRL_CMD    0x00u
#define CTRL_DATA   0x40u

#ifndef OLED_COL_OFFSET
#define OLED_COL_OFFSET 2       /* 0 if the image is shifted 2 pixels to the left */
#endif

uint8_t oled_rowbuf[128];
static int present;                     /* 0: no display, all drawing is skipped */
static void (*yield_fn)(void);          /* called after every transfer (sequencer) */
static int fails;

void oled_set_yield(void (*fn)(void)) { yield_fn = fn; }
int  oled_present(void) { return present; }

static int xfer(uint8_t ctrl, const uint8_t *d, uint32_t n)
{
    if (!present)
        return -1;
    int r = i2c_write_prefixed(OLED_ADDR, ctrl, d, n);
    if (r != 0 && ++fails >= 8)
        present = 0;                    /* display gone: stop wasting time */
    else if (r == 0)
        fails = 0;
    if (yield_fn)
        yield_fn();
    return r;
}

static int cmds(const uint8_t *c, uint32_t n)
{
    return xfer(CTRL_CMD, c, n);
}

static void goto_xy(int x, int page)
{
    x += OLED_COL_OFFSET;
    uint8_t c[3] = {
        (uint8_t)(0xB0u | (page & 7)),          /* page address */
        (uint8_t)(0x00u | (x & 0x0F)),          /* lower column */
        (uint8_t)(0x10u | ((x >> 4) & 0x0F)),   /* higher column */
    };
    cmds(c, 3);
}

int oled_init(void)
{
    static const uint8_t init[] = {
        0xAE,               /* display off */
        0xD5, 0x80,         /* clock divide / oscillator */
        0xA8, 0x3F,         /* multiplex 64 */
        0xD3, 0x00,         /* display offset */
        0x40,               /* start line 0 */
        0xAD, 0x8B,         /* DC-DC converter on (SH1106 internal pump) */
        0x32,               /* pump voltage 8.0 V */
        0xA1,               /* segment remap (flip X) - adjust to module orientation */
        0xC8,               /* COM scan reverse (flip Y) - adjust to module orientation */
        0xDA, 0x12,         /* COM pins: alternative */
        0x81, 0x7F,         /* contrast */
        0xD9, 0x22,         /* pre-charge / discharge */
        0xDB, 0x35,         /* VCOM deselect level */
        0xA4,               /* display follows RAM */
        0xA6,               /* normal (not inverted) */
    };
    i2c_init();
    if (i2c_probe(0x3Cu) == 0)      oled_addr = 0x3Cu;
    else if (i2c_probe(0x3Du) == 0) oled_addr = 0x3Du;
    else return -1;
    present = 1;
    fails = 0;
    if (cmds(init, sizeof init) != 0)
        return -1;
    oled_clear();
    {
        static const uint8_t on[] = { 0xAF };
        cmds(on, 1);
    }
    return 0;
}

void oled_clear_row(int row)
{
    if (!present)
        return;
    static const uint8_t zero[16] = { 0 };
    goto_xy(0, row);
    for (int i = 0; i < 128 / 16; i++)
        xfer(CTRL_DATA, zero, sizeof zero);
}

void oled_clear(void)
{
    for (int r = 0; r < OLED_ROWS; r++)
        oled_clear_row(r);
}

static void put_text(int col, int row, const char *s, uint8_t xor_mask)
{
    uint8_t buf[OLED_COLS * 6];
    int n = 0;
    if (!present)
        return;
    if (row < 0 || row >= OLED_ROWS || col < 0 || col >= OLED_COLS)
        return;
    while (*s && col + n / 6 < OLED_COLS) {
        uint8_t ch = (uint8_t)*s++;
        if (ch < 0x20 || ch > 0x7F)
            ch = '?';
        const uint8_t *g = font6x8[ch - 0x20];
        for (int i = 0; i < 6; i++)
            buf[n++] = (uint8_t)(g[i] ^ xor_mask);
    }
    goto_xy(col * 6, row);
    xfer(CTRL_DATA, buf, (uint32_t)n);
}

void oled_puts(int col, int row, const char *s)     { put_text(col, row, s, 0x00); }
void oled_puts_inv(int col, int row, const char *s) { put_text(col, row, s, 0xFF); }

void oled_contrast(uint8_t level)
{
    uint8_t c[2] = { 0x81, level };
    cmds(c, 2);
}

void oled_power(int on)
{
    uint8_t c = on ? 0xAF : 0xAE;
    cmds(&c, 1);
}

void oled_draw_cols(int x, int row, const uint8_t *cols, int n)
{
    if (!present || row < 0 || row >= OLED_ROWS)
        return;
    goto_xy(x, row);
    xfer(CTRL_DATA, cols, (uint32_t)n);
}

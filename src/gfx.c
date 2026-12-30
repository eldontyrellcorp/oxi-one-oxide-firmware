/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "gfx.h"

#include <string.h>

#include "font.h"

static uint8_t fb[GFX_PAGES][GFX_W];

void gfx_clear(void) { memset(fb, 0, sizeof(fb)); }

void gfx_pixel(int x, int y, gfx_op_t op)
{
    if (x < 0 || x >= GFX_W || y < 0 || y >= GFX_H) {
        return;
    }
    uint8_t bit = (uint8_t)(1u << (y & 7));
    uint8_t *p = &fb[y >> 3][x];
    switch (op) {
    case GFX_SET:   *p |= bit;  break;
    case GFX_CLEAR: *p &= (uint8_t)~bit; break;
    default:        *p ^= bit;  break;
    }
}

void gfx_hline(int x0, int x1, int y, gfx_op_t op)
{
    for (int x = x0; x <= x1; x++) {
        gfx_pixel(x, y, op);
    }
}

void gfx_vline(int x, int y0, int y1, gfx_op_t op)
{
    for (int y = y0; y <= y1; y++) {
        gfx_pixel(x, y, op);
    }
}

void gfx_fill(int x, int y, int w, int h, gfx_op_t op)
{
    for (int j = 0; j < h; j++) {
        gfx_hline(x, x + w - 1, y + j, op);
    }
}

void gfx_rect(int x, int y, int w, int h, gfx_op_t op)
{
    gfx_hline(x, x + w - 1, y, op);
    gfx_hline(x, x + w - 1, y + h - 1, op);
    gfx_vline(x, y + 1, y + h - 2, op);
    gfx_vline(x + w - 1, y + 1, y + h - 2, op);
}

int gfx_text_width(const char *s, int scale)
{
    return (int)strlen(s) * 6 * scale - scale;      /* no spacing after the last character */
}

int gfx_text(int x, int y, const char *s, int scale, gfx_op_t op)
{
    for (; *s; s++) {
        char c = *s >= FONT_FIRST && *s <= FONT_LAST ? *s : '?';
        for (int col = 0; col < FONT_WIDTH; col++) {
            uint8_t bits = font[c - FONT_FIRST][col];
            for (int row = 0; row < FONT_HEIGHT; row++) {
                if (bits & (1u << row)) {
                    gfx_fill(x + col * scale, y + row * scale, scale, scale, op);
                }
            }
        }
        x += 6 * scale;
    }
    return x;
}

int gfx_text_centered(int cx, int y, const char *s, int scale, gfx_op_t op)
{
    return gfx_text(cx - gfx_text_width(s, scale) / 2, y, s, scale, op);
}

const uint8_t *gfx_page(int page) { return fb[page]; }

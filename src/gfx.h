/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A 128x64 monochrome frame buffer with lines, boxes and 5x7 text. No hardware here. */
#ifndef GFX_HEADER_H
#define GFX_HEADER_H

#include <stdint.h>

#define GFX_W 128
#define GFX_H 64
#define GFX_PAGES (GFX_H / 8)

typedef enum { GFX_SET, GFX_CLEAR, GFX_XOR } gfx_op_t;

void gfx_clear(void);
void gfx_pixel(int x, int y, gfx_op_t op);
void gfx_hline(int x0, int x1, int y, gfx_op_t op);
void gfx_vline(int x, int y0, int y1, gfx_op_t op);
void gfx_fill(int x, int y, int w, int h, gfx_op_t op);
void gfx_rect(int x, int y, int w, int h, gfx_op_t op);     /* outline */

/* A character cell is 6 x 8 pixels times scale. Returns the x after the text. */
int gfx_text(int x, int y, const char *s, int scale, gfx_op_t op);
int gfx_text_width(const char *s, int scale);
int gfx_text_centered(int cx, int y, const char *s, int scale, gfx_op_t op);

/* One display page (8 rows): 128 bytes, bit 0 = top pixel, as display_write() wants. */
const uint8_t *gfx_page(int page);

#endif

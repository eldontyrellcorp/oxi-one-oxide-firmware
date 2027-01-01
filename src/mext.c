/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "mext.h"

#include <string.h>

#define ID_TEXT "oxi-monome"

/* Whole message length (header included) of each header byte the host can send; 0 = not one we know. */
static int msg_len(uint8_t h)
{
    switch (h) {
    case 0x00: case 0x01: case 0x03: case 0x05: case 0x07: case 0x0F: return 1;    /* query, id, offsets, size, addresses, version */
    case 0x02: return 33;                                                           /* write the id */
    case 0x04: return 4;                                                            /* set a grid offset */
    case 0x06: case 0x08: return 3;                                                 /* set the size, set an address */
    case 0x10: case 0x11: return 3;                                                 /* led off / on */
    case 0x12: case 0x13: return 1;                                                 /* all off / on */
    case 0x14: return 11;                                                           /* 8 x 8 map */
    case 0x15: case 0x16: return 4;                                                 /* row / column */
    case 0x17: return 2;                                                            /* intensity */
    case 0x18: return 4;                                                            /* one led's level */
    case 0x19: return 2;                                                            /* all levels */
    case 0x1A: return 35;                                                           /* 8 x 8 levels, 4 bits each */
    case 0x1B: case 0x1C: return 7;                                                 /* row / column of levels, 4 bits each */
    case 0x80: return 1;                                                            /* tilt: state request, enable, disable */
    case 0x81: case 0x82: return 2;
    case 0x90: return 4;                                                            /* led ring messages: taken in, ignored */
    case 0x91: return 3;
    case 0x92: return 34;
    case 0x93: return 5;
    case 0x94: return 3;
    default: return 0;
    }
}

void mext_init(mext_t *m, const char *version)
{
    memset(m, 0, sizeof(*m));
    m->intensity = 15;
    strncpy(m->version, version, 8);
}

static void set(mext_t *m, int x, int y, int level)
{
    if (x >= 0 && x < MEXT_COLS && y >= 0 && y < MEXT_ROWS) {
        m->led[y][x] = (uint8_t)(level & 15);
    }
}

static void fill(mext_t *m, int level)
{
    memset(m->led, level & 15, sizeof(m->led));
}

/* The i-th of the packed 4-bit values of a level message: the even ones are in the high half. */
static int nyb(const uint8_t *d, int i)
{
    return (i & 1) ? d[i >> 1] & 15 : d[i >> 1] >> 4;
}

static void handle(mext_t *m, const uint8_t *p, mext_reply_fn reply, void *ctx)
{
    uint8_t out[33];
    switch (p[0]) {
    case 0x00:                                  /* query: one reply per kind of part: a led grid and a key grid */
        out[0] = 0x00; out[1] = 0x01; out[2] = 0x01;
        reply(ctx, out, 3);
        out[1] = 0x02;
        reply(ctx, out, 3);
        break;
    case 0x01:                                  /* the id, 32 characters padded with zeros */
        memset(out, 0, sizeof(out));
        out[0] = 0x01;
        memcpy(out + 1, ID_TEXT, sizeof(ID_TEXT) - 1);
        reply(ctx, out, 33);
        break;
    case 0x03:                                  /* grid offsets: one grid at 0, 0 */
        out[0] = 0x02; out[1] = 0; out[2] = 0; out[3] = 0;
        reply(ctx, out, 4);
        break;
    case 0x05:                                  /* grid size */
        out[0] = 0x03; out[1] = MEXT_COLS; out[2] = MEXT_ROWS;
        reply(ctx, out, 3);
        break;
    case 0x0F:                                  /* firmware version, 8 characters */
        out[0] = 0x0F;
        memset(out + 1, ' ', 8);
        memcpy(out + 1, m->version, strlen(m->version));
        reply(ctx, out, 9);
        break;
    case 0x10: set(m, p[1], p[2], 0); break;
    case 0x11: set(m, p[1], p[2], 15); break;
    case 0x12: fill(m, 0); break;
    case 0x13: fill(m, 15); break;
    case 0x14:                                  /* 8 x 8 map: a byte a row, bit 0 the left LED */
        for (int r = 0; r < 8; r++) {
            for (int c = 0; c < 8; c++) {
                set(m, (p[1] & ~7) + c, (p[2] & ~7) + r, (p[3 + r] >> c) & 1 ? 15 : 0);
            }
        }
        break;
    case 0x15:                                  /* a row of 8 */
        for (int c = 0; c < 8; c++) {
            set(m, (p[1] & ~7) + c, p[2], (p[3] >> c) & 1 ? 15 : 0);
        }
        break;
    case 0x16:                                  /* a column of 8 */
        for (int r = 0; r < 8; r++) {
            set(m, p[1], (p[2] & ~7) + r, (p[3] >> r) & 1 ? 15 : 0);
        }
        break;
    case 0x17: m->intensity = p[1] & 15; break;
    case 0x18: set(m, p[1], p[2], p[3] > 15 ? 15 : p[3]); break;
    case 0x19: fill(m, p[1] > 15 ? 15 : p[1]); break;
    case 0x1A:                                  /* 8 x 8 levels: 64 values, a row after a row */
        for (int i = 0; i < 64; i++) {
            set(m, (p[1] & ~7) + (i & 7), (p[2] & ~7) + (i >> 3), nyb(p + 3, i));
        }
        break;
    case 0x1B:                                  /* a row of 8 levels */
        for (int c = 0; c < 8; c++) {
            set(m, (p[1] & ~7) + c, p[2], nyb(p + 3, c));
        }
        break;
    case 0x1C:                                  /* a column of 8 levels */
        for (int r = 0; r < 8; r++) {
            set(m, p[1], (p[2] & ~7) + r, nyb(p + 3, r));
        }
        break;
    default:                                    /* set id, set offset / size / address, tilt, rings: nothing to do here */
        break;
    }
}

void mext_feed(mext_t *m, const uint8_t *in, size_t n, mext_reply_fn reply, void *ctx)
{
    for (size_t i = 0; i < n; i++) {
        uint8_t b = in[i];
        if (m->have == 0) {
            int len = msg_len(b);
            if (len == 0) {
                continue;                       /* not a header we know: skip it and look for the next one */
            }
            m->need = (uint8_t)len;
        }
        m->buf[m->have++] = b;
        if (m->have >= m->need) {
            handle(m, m->buf, reply, ctx);
            m->have = 0;
        }
    }
}

size_t mext_key(uint8_t out[3], int x, int y, bool down)
{
    out[0] = down ? 0x21 : 0x20;
    out[1] = (uint8_t)x;
    out[2] = (uint8_t)y;
    return 3;
}

int mext_level(const mext_t *m, int x, int y)
{
    return m->led[y][x] * m->intensity / 15;
}

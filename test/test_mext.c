/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of the monome serial protocol: gcc -Wall -Isrc test/test_mext.c src/mext.c -o test/test_mext */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mext.h"

static uint8_t out[256];
static size_t nout;
static int nmsg;
static void reply(void *c, const uint8_t *d, size_t n) { (void)c; memcpy(out + nout, d, n); nout += n; nmsg++; }
static void feed(mext_t *m, const uint8_t *d, size_t n) { nout = 0; nmsg = 0; mext_feed(m, d, n, reply, NULL); }

int main(void)
{
    mext_t m;
    mext_init(&m, "OXIDE2.5");

    /* what libmonome's open does: query, id and size, until each is answered */
    feed(&m, (const uint8_t[]){0x00}, 1);
    assert(nmsg == 2 && out[0] == 0x00 && out[1] == 0x01 && out[2] == 0x01 && out[3] == 0x00 && out[4] == 0x02);
    feed(&m, (const uint8_t[]){0x01}, 1);
    assert(nmsg == 1 && nout == 33 && out[0] == 0x01 && !memcmp(out + 1, "oxi-monome", 10) && out[11] == 0 && out[32] == 0);
    feed(&m, (const uint8_t[]){0x05}, 1);
    assert(nmsg == 1 && out[0] == 0x03 && out[1] == 16 && out[2] == 8);
    feed(&m, (const uint8_t[]){0x0F}, 1);
    assert(nout == 9 && out[0] == 0x0F && !memcmp(out + 1, "OXIDE2.5", 8));
    feed(&m, (const uint8_t[]){0x03}, 1);
    assert(nout == 4 && out[0] == 0x02);
    /* all three in one write, as a host may send them */
    feed(&m, (const uint8_t[]){0x00, 0x01, 0x05}, 3);
    assert(nmsg == 4);

    /* single leds, all on / off */
    feed(&m, (const uint8_t[]){0x11, 3, 2, 0x11, 15, 7}, 6);
    assert(m.led[2][3] == 15 && m.led[7][15] == 15 && nmsg == 0);
    feed(&m, (const uint8_t[]){0x10, 3, 2}, 3);
    assert(m.led[2][3] == 0 && m.led[7][15] == 15);
    feed(&m, (const uint8_t[]){0x13}, 1);
    assert(m.led[0][0] == 15 && m.led[7][15] == 15);
    feed(&m, (const uint8_t[]){0x12}, 1);
    assert(m.led[0][0] == 0 && m.led[7][15] == 0);
    feed(&m, (const uint8_t[]){0x11, 200, 50}, 3);      /* off the grid: ignored */
    assert(m.led[0][0] == 0);

    /* 8 x 8 map: a byte a row, bit 0 the left LED; the second block is the right half */
    feed(&m, (const uint8_t[]){0x14, 0, 0, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80}, 11);
    for (int r = 0; r < 8; r++) for (int c = 0; c < 8; c++) assert(m.led[r][c] == (r == c ? 15 : 0));
    feed(&m, (const uint8_t[]){0x14, 8, 0, 0xFF, 0, 0, 0, 0, 0, 0, 0x81}, 11);
    assert(m.led[0][8] == 15 && m.led[0][15] == 15 && m.led[1][8] == 0 && m.led[7][8] == 15 && m.led[7][15] == 15 && m.led[3][3] == 15);
    feed(&m, (const uint8_t[]){0x14, 13, 3, 0xFF, 0, 0, 0, 0, 0, 0, 0}, 11);   /* offsets are floored to multiples of 8 */
    assert(m.led[0][8] == 15);

    /* row and column */
    feed(&m, (const uint8_t[]){0x12, 0x15, 8, 5, 0x03}, 5);
    assert(m.led[5][8] == 15 && m.led[5][9] == 15 && m.led[5][10] == 0 && m.led[5][7] == 0);
    feed(&m, (const uint8_t[]){0x12, 0x16, 4, 0, 0x81}, 5);
    assert(m.led[0][4] == 15 && m.led[7][4] == 15 && m.led[3][4] == 0);

    /* levels: one, all, a row and a column of packed 4-bit values (the first value in the high half), a whole block */
    feed(&m, (const uint8_t[]){0x12, 0x18, 1, 1, 9, 0x18, 2, 1, 200}, 9);
    assert(m.led[1][1] == 9 && m.led[1][2] == 15);
    feed(&m, (const uint8_t[]){0x19, 5}, 2);
    assert(m.led[0][0] == 5 && m.led[7][15] == 5);
    feed(&m, (const uint8_t[]){0x19, 0, 0x1B, 0, 2, 0x12, 0x34, 0x56, 0x78}, 9);
    for (int c = 0; c < 8; c++) assert(m.led[2][c] == c + 1);
    feed(&m, (const uint8_t[]){0x19, 0, 0x1C, 15, 0, 0x9A, 0xBC, 0xDE, 0xF0}, 9);
    assert(m.led[0][15] == 9 && m.led[1][15] == 10 && m.led[2][15] == 11 && m.led[7][15] == 0);
    {
        uint8_t blk[35] = {0x1A, 8, 0};
        for (int i = 0; i < 64; i++) blk[3 + i / 2] |= (uint8_t)((i & 1) ? (i & 15) : (i & 15) << 4);
        feed(&m, blk, sizeof(blk));
        assert(m.led[0][8] == 0 && m.led[0][9] == 1 && m.led[1][8] == 8 && m.led[7][15] == 63 % 16);
    }

    /* intensity scales what is shown, not the stored levels */
    feed(&m, (const uint8_t[]){0x13, 0x17, 8}, 3);
    assert(m.intensity == 8 && m.led[0][0] == 15 && mext_level(&m, 0, 0) == 8);
    feed(&m, (const uint8_t[]){0x17, 15}, 2);
    assert(mext_level(&m, 0, 0) == 15);

    /* messages split across writes are put together; unknown bytes are skipped; messages we ignore are consumed whole */
    feed(&m, (const uint8_t[]){0x12, 0x11}, 2);
    feed(&m, (const uint8_t[]){6}, 1);
    feed(&m, (const uint8_t[]){1}, 1);
    assert(m.led[1][6] == 15);
    feed(&m, (const uint8_t[]){0xEE, 0x11, 0, 0}, 4);
    assert(m.led[0][0] == 15);
    {
        uint8_t ring[37] = {0x12, 0x92, 0};                 /* a ring map: 34 bytes, taken in whole, then a led on */
        memset(ring + 3, 0x5A, 32);
        ring[35] = 0x11; ring[36] = 1;
        uint8_t all[38];
        memcpy(all, ring, 37);
        all[37] = 1;
        feed(&m, all, sizeof(all));
    }
    assert(m.led[1][1] == 15 && m.led[0][0] == 0);

    /* keys */
    uint8_t k[3];
    assert(mext_key(k, 12, 5, true) == 3 && k[0] == 0x21 && k[1] == 12 && k[2] == 5);
    assert(mext_key(k, 0, 7, false) == 3 && k[0] == 0x20 && k[1] == 0 && k[2] == 7);

    puts("mext tests passed");
    return 0;
}

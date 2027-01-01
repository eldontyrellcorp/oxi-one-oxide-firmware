/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The monome "mext" serial protocol for a 16 x 8 grid, the device side: what a host (libmonome, serialosc, norns) sends is turned
 * into LED state and answers, and key presses are turned into messages. No hardware in here (tested on the PC, test/test_mext.c).
 * The byte layouts follow libmonome's mext.c (the host side that serialosc uses) and monome's serial.txt; where the two differ
 * (the packed 4-bit level messages) libmonome is followed.
 */
#ifndef MEXT_H
#define MEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MEXT_COLS 16
#define MEXT_ROWS 8

typedef struct {
    uint8_t led[MEXT_ROWS][MEXT_COLS];  /* level 0-15 of each LED, before the global intensity */
    uint8_t intensity;                  /* 0-15, the whole grid */
    char version[9];                    /* what the firmware version query answers: 8 characters */
    uint8_t buf[40];                    /* the message being received */
    uint8_t have, need;
} mext_t;

/* The host's replies go out through this, a message at a time. */
typedef void (*mext_reply_fn)(void *ctx, const uint8_t *data, size_t n);

void mext_init(mext_t *m, const char *version);

/* Bytes from the host: messages are put together, LEDs updated, queries answered through reply(). */
void mext_feed(mext_t *m, const uint8_t *in, size_t n, mext_reply_fn reply, void *ctx);

/* A key message for the host (3 bytes): down or up at column x, row y. */
size_t mext_key(uint8_t out[3], int x, int y, bool down);

/* What pad (x, y) shows, 0-15, with the grid's intensity applied. */
int mext_level(const mext_t *m, int x, int y);

#endif

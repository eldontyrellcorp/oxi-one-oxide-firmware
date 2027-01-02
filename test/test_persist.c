/* SPDX-License-Identifier: GPL-3.0-or-later */
/* gcc -Wall -Isrc -I../sdk/bsp/include test/test_persist.c test/stub_storage.c src/persist.c src/seq.c */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "persist.h"

extern unsigned stub_erases, stub_writes, stub_lowest_touched, stub_highest_touched;
extern bool stub_refuse_erase;
void stub_corrupt(uint32_t a);
void stub_raw(uint32_t a, const void *d, size_t n);
uint32_t stub_sector(int slot, int which);

static void on(void *c, int t, uint8_t n, uint8_t v) { (void)c; (void)t; (void)n; (void)v; }
static void off(void *c, int t, uint8_t n) { (void)c; (void)t; (void)n; }

/* A pattern as versions 3-11 stored it: 64 steps of 7 bytes (4 notes, vel, gate, prob), then length, dir, def_vel, def_gate. */
#define PAT3 (SEQ_MAX_STEPS * 7 + 4)
static void put_pat3(uint8_t *d, const seq_pattern_t *p)
{
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        memcpy(d + i * 7, p->steps[i].note, SEQ_POLY);
        d[i * 7 + 4] = p->steps[i].vel;
        d[i * 7 + 5] = p->steps[i].gate;
        d[i * 7 + 6] = p->steps[i].prob;
    }
    d += SEQ_MAX_STEPS * 7;
    d[0] = p->length; d[1] = p->dir; d[2] = p->def_vel; d[3] = p->def_gate;
}

typedef struct { uint32_t magic, counter, pad[2]; } spill_hdr_t;
extern void storage_read(uint32_t a, void *b, size_t n);
static uint32_t stub_spill(int slot, int which) { return stub_sector(slot, which) + PROJECT_COUNT * 2u * 4096u; }
static uint32_t stub_ext(int slot, int which, int k)
{
    return 0x4C0000u + 2u * PROJECT_COUNT * 2u * 4096u + (uint32_t)(slot * 2 + which) * PROJECT_EXT_SECTORS * 4096u + (uint32_t)k * 4096u;
}

static persist_settings_t S(int bpm) { persist_settings_t s = {(uint16_t)bpm, 60, 3, 7, 4, 2, 1, 70, 3, 9, {9, 8, 7, 6, 5, 4, 3, 2}}; return s; }

int main(void)
{
    seq_t a, b;
    seq_init(&a, (seq_io_t){on, off, 0, 0});
    seq_init(&b, (seq_io_t){on, off, 0, 0});
    persist_settings_t set = S(133), got;
    project_info_t info[PROJECT_COUNT];
    char name[PROJECT_NAME_LEN + 1];

    /* A blank flash: 20 empty slots; looking never writes. */
    assert(persist_list(info) == PERSIST_OK);
    for (int i = 0; i < PROJECT_COUNT; i++) assert(info[i].state == SLOT_EMPTY);
    assert(persist_load(3, &b, &got, name) == PERSIST_NOTHING_SAVED);
    assert(stub_erases == 0 && stub_writes == 0);
    assert(persist_save(-1, "x", &a, &set) == PERSIST_BAD_SLOT && persist_save(20, "x", &a, &set) == PERSIST_BAD_SLOT);

    /* Save a named project, list it, load it back. */
    seq_step_toggle(&a.track[7].pat, 9, 71);
    seq_step_toggle(&a.track[2].pat, 5, 64);
    seq_step_toggle(&a.track[2].pat, 5, 67);
    a.track[2].pat.length = 48;
    a.track[6].muted = true;
    a.track[2].mode = SEQ_MODE_CHORD;
    a.track[2].chord = (seq_chord_t){8, 2, 3, 5};
    a.track[4].mode = SEQ_MODE_POLY;
    a.track[5].mode = SEQ_MODE_MULTI;
    a.track[5].lane_note[0] = 35;
    a.track[5].lane_note[7] = 127;
    a.track[7].mode = SEQ_MODE_MATRIX;
    a.track[7].mx.cell[MX_NOTE][5] = 6 | 2 << 3;           /* with two octaves up */
    a.track[7].mx.cell[MX_NOTE][9] = 3 | 1 << 3;
    a.track[7].mx.cell[MX_NOTE][9] |= 5 << 5;                  /* and ratchet codes */
    a.track[7].mx.cell[MX_NOTE][5] |= 7 << 5;
    a.track[7].mx.len[MX_NOTE] = 9;
    a.track[7].mx.speed[MX_PROB] = 6;
    a.track[7].mx_base = 36;
    a.track[6].mode = SEQ_MODE_STOCH;
    a.track[6].stoch = (seq_stoch_t){45, 40, 90, SEQ_W_WALK, 15};
    assert(persist_save(3, "Jazz Tune", &a, &set) == PERSIST_OK);
    assert(stub_erases == 1);
    assert(persist_list(info) == PERSIST_OK);
    assert(info[3].state == SLOT_USED && !strcmp(info[3].name, "Jazz Tune") && info[2].state == SLOT_EMPTY);
    assert(persist_load(3, &b, &got, name) == PERSIST_OK && !strcmp(name, "Jazz Tune"));
    assert(got.bpm == 133 && got.channel[7] == 2 && got.screen_level == 9 && got.gate_10v == 1);
    assert(b.track[2].pat.length == 48 && seq_step_find(&b.track[2].pat.steps[5], 64) >= 0);   /* a chord track keeps the root only */
    assert(seq_step_find(&b.track[7].pat.steps[9], 71) >= 0 && b.track[6].muted && !b.track[0].muted);
    assert(b.track[2].mode == SEQ_MODE_CHORD && b.track[2].chord.type == 8 && b.track[2].chord.voicing == 2);
    assert(b.track[2].chord.spread == 3 && b.track[2].chord.strum == 5);
    assert(b.track[4].mode == SEQ_MODE_POLY && b.track[0].mode == SEQ_MODE_MONO);
    assert(b.track[5].mode == SEQ_MODE_MULTI && b.track[5].lane_note[0] == 35 && b.track[5].lane_note[7] == 127);
    assert(b.track[5].lane_note[1] == 38 && b.track[0].lane_note[0] == 36);
    assert(b.track[6].mode == SEQ_MODE_STOCH && b.track[6].stoch.density == 45 && b.track[6].stoch.low == 40);
    assert(b.track[6].stoch.high == 90 && b.track[6].stoch.weights == SEQ_W_WALK && b.track[6].stoch.mutate == 15);
    assert(b.track[0].stoch.density == 60 && b.track[0].stoch.mutate == 30);
    assert(b.track[7].mx.cell[MX_NOTE][9] == (3 | 1 << 3 | 5 << 5) && b.track[7].mx.cell[MX_NOTE][4] == 0);
    assert(b.track[7].mode == SEQ_MODE_MATRIX && b.track[7].mx.cell[MX_NOTE][5] == (6 | 2 << 3 | 7 << 5) && b.track[7].mx.len[MX_NOTE] == 9);
    assert(b.track[7].mx.speed[MX_PROB] == 6 && b.track[7].mx_base == 36 && b.track[7].mx.len[MX_PROB] == 1);
    assert(b.track[0].mx.cell[MX_NOTE][3] == 2 && b.track[0].mx_base == 48);

    /* Counters run across slots; resaving uses the slot's other sector and keeps the old as a fallback. */
    seq_step_toggle(&a.track[0].pat, 0, 40);
    assert(persist_save(11, "Second", &a, &set) == PERSIST_OK);
    set.bpm = 90;
    assert(persist_save(3, "Jazz Tune 2", &a, &set) == PERSIST_OK);
    assert(persist_list(info) == PERSIST_OK);
    assert(info[3].counter > info[11].counter && info[11].counter > 0);          /* slot 3 was saved last */
    assert(!strcmp(info[3].name, "Jazz Tune 2"));
    assert(persist_load(3, &b, &got, name) == PERSIST_OK && got.bpm == 90);
    int newest_sector = -1;
    for (int k = 0; k < 2; k++) {
        uint32_t hdr[4];
        extern void storage_read(uint32_t, void *, size_t);
        storage_read(stub_sector(3, k), hdr, sizeof(hdr));
        if (hdr[2] == info[3].counter) newest_sector = k;
    }
    assert(newest_sector >= 0);
    stub_corrupt(stub_sector(3, newest_sector) + 100);                            /* the newest copy rots */
    assert(persist_load(3, &b, &got, name) == PERSIST_OK && got.bpm == 133 && !strcmp(name, "Jazz Tune"));
    assert(persist_load(11, &b, &got, name) == PERSIST_OK && !strcmp(name, "Second"));

    /* Names are cleaned: printable only, trailing spaces cut, never empty, 12 characters. */
    assert(persist_save(0, "", &a, &set) == PERSIST_OK);
    assert(persist_save(1, "   ", &a, &set) == PERSIST_OK);
    assert(persist_save(2, "A\x01" "B  ", &a, &set) == PERSIST_OK);
    assert(persist_save(4, "ABCDEFGHIJKLMNOP", &a, &set) == PERSIST_OK);
    persist_list(info);
    assert(!strcmp(info[0].name, "UNTITLED") && !strcmp(info[1].name, "UNTITLED"));
    assert(!strcmp(info[2].name, "A B") && !strcmp(info[4].name, "ABCDEFGHIJKL"));

    /* FOREIGN DATA IS NEVER TOUCHED: another firmware's bytes in a slot lock it, even deep in the sector. */
    uint8_t other[16] = "OFFICIAL-PROJEC";
    stub_raw(stub_sector(5, 0), other, sizeof(other));
    uint8_t deep = 0x42;
    stub_raw(stub_sector(6, 1) + 3000, &deep, 1);                                 /* one stray byte, far from the header */
    unsigned e = stub_erases, w = stub_writes;
    assert(persist_save(5, "mine", &a, &set) == PERSIST_LOCKED);
    assert(persist_save(6, "mine", &a, &set) == PERSIST_LOCKED);
    assert(stub_erases == e && stub_writes == w);                                  /* not a single erase or write */
    persist_list(info);
    assert(info[5].state == SLOT_LOCKED && info[7].state == SLOT_EMPTY);
    /* The quick listing only looks at the start of a sector, so a lone stray byte deep inside slot 6
     * isn't seen there; the save's full check still catches it (asserted above). */
    assert(info[6].state == SLOT_EMPTY);
    assert(persist_load(5, &b, &got, name) == PERSIST_NOTHING_SAVED);
    assert(persist_save(7, "fine", &a, &set) == PERSIST_OK);                       /* other slots still work */

    /* A save that lost power half-way (header with a bad checksum) is ours: the slot stays usable. */
    uint32_t torn[4] = {0x5153584Fu, 4u, 99u, 0xDEADBEEFu};
    stub_raw(stub_sector(8, 0), torn, sizeof(torn));
    persist_list(info);
    assert(info[8].state == SLOT_EMPTY);
    assert(persist_save(8, "recovered", &a, &set) == PERSIST_OK);

    /* The old save format (version 3, unnamed) is still readable if one is found in a slot. */
    {
        enum { P3 = sizeof(persist_settings_t) + SEQ_TRACKS * PAT3 + SEQ_TRACKS };
        uint8_t blob[16 + P3];
        persist_settings_t ls = S(77);
        memcpy(blob + 16, &ls, sizeof(ls));
        seq_t old;
        seq_init(&old, (seq_io_t){on, off, 0, 0});
        seq_step_toggle(&old.track[0].pat, 1, 55);
        for (int t = 0; t < SEQ_TRACKS; t++) put_pat3(blob + 16 + sizeof(ls) + t * PAT3, &old.track[t].pat);
        memset(blob + 16 + sizeof(ls) + SEQ_TRACKS * PAT3, 0, SEQ_TRACKS);
        uint32_t h[4] = {0x5153584Fu, 3u, 2u, persist_crc32(blob + 16, P3)};
        memcpy(blob, h, sizeof(h));
        stub_raw(stub_sector(19, 0), blob, sizeof(blob));
        persist_list(info);
        assert(info[19].state == SLOT_USED && !strcmp(info[19].name, "SAVE"));
        assert(persist_load(19, &b, &got, name) == PERSIST_OK && got.bpm == 77 && seq_step_find(&b.track[0].pat.steps[1], 55) >= 0);
        assert(b.track[0].mode == SEQ_MODE_POLY);       /* old saves were all poly: nothing gets hidden */
    }

    /* The biggest project: eight matrix tracks, every pattern full. It must still fit one sector and survive. */
    {
        seq_t big;
        seq_init(&big, (seq_io_t){on, off, 0, 0});
        for (int t = 0; t < SEQ_TRACKS; t++) {
            big.track[t].mode = SEQ_MODE_MATRIX;
            big.track[t].mx_base = (uint8_t)(24 + t * 7);
            for (int k = 0; k < SEQ_MX; k++) {
                big.track[t].mx.len[k] = (uint8_t)(1 + (t + k * 3) % 16);
                big.track[t].mx.speed[k] = (uint8_t)((t + k) % 8);
                for (int i = 0; i < SEQ_MX_CELLS; i++) big.track[t].mx.cell[k][i] = (uint8_t)((t * 5 + k * 3 + i) % 8);
            }
            for (int i = 0; i < SEQ_MAX_STEPS; i++) for (int n = 0; n < SEQ_POLY; n++) seq_step_toggle(&big.track[t].pat, i, (uint8_t)(30 + n + t));
        }
        assert(persist_save(14, "Big One", &big, &set) == PERSIST_OK);
        assert(persist_load(14, &b, &got, name) == PERSIST_OK && !strcmp(name, "Big One"));
        for (int t = 0; t < SEQ_TRACKS; t++) {
            assert(b.track[t].mode == SEQ_MODE_MATRIX && b.track[t].mx_base == 24 + t * 7);
            assert(memcmp(&b.track[t].mx, &big.track[t].mx, sizeof(seq_matrix_t)) == 0);
            assert(seq_step_find(&b.track[t].pat.steps[63], (uint8_t)(30 + t)) >= 0);
        }
        /* a track that is not in matrix mode does not keep its matrices; one that is, does */
        big.track[2].mode = SEQ_MODE_MONO;
        big.track[2].mx.cell[0][0] = 5;
        assert(persist_save(14, "Big Two", &big, &set) == PERSIST_OK);
        assert(persist_load(14, &b, &got, name) == PERSIST_OK);
        assert(b.track[2].mode == SEQ_MODE_MONO && b.track[2].mx.cell[0][0] == 0 && b.track[3].mode == SEQ_MODE_MATRIX);
    }

    /* Version 8 (matrices, before octaves): reads as octave 0. */
    {
        enum { M8 = SEQ_TRACKS + 4 * SEQ_TRACKS + SEQ_TRACKS * SEQ_LANES + 5 * SEQ_TRACKS };   /* fixed part, with lanes only on MULTI tracks below */
        enum { FIXED = SEQ_TRACKS + 4 * SEQ_TRACKS + 5 * SEQ_TRACKS };
        enum { PAY = sizeof(persist_settings_t) + SEQ_TRACKS * PAT3 + SEQ_TRACKS + PROJECT_NAME_LEN + 1 };
        enum { P8 = PAY + FIXED + 36 };
        (void)sizeof(char[M8 > 0]);
        static uint8_t blob[16 + P8];
        memset(blob, 0, sizeof(blob));
        persist_settings_t ls = S(33);
        memcpy(blob + 16, &ls, sizeof(ls));
        uint8_t *name_at = blob + 16 + sizeof(ls) + SEQ_TRACKS * PAT3 + SEQ_TRACKS;
        memcpy(name_at, "EIGHT", 5);
        uint8_t *modes = blob + 16 + PAY;
        modes[1] = SEQ_MODE_MATRIX;                             /* track 1 only */
        uint8_t *mx = modes + FIXED;
        mx[0] = 5 | 6 << 3;                                     /* NOTE: cell 0 = level 5, cell 1 = level 6 (bits 3-5) */
        for (int k = 0; k < SEQ_MX; k++) mx[k * 7 + 6] = (uint8_t)((15 << 3) | 3);   /* length 16, speed x1 */
        mx[SEQ_MX * 7] = 36;                                    /* base note */
        uint32_t h[4] = {0x5153584Fu, 8u, 6u, persist_crc32(blob + 16, P8)};
        memcpy(blob, h, sizeof(h));
        stub_raw(stub_sector(15, 0), blob, sizeof(blob));
        persist_list(info);
        assert(info[15].state == SLOT_USED && !strcmp(info[15].name, "EIGHT"));
        assert(persist_load(15, &b, &got, name) == PERSIST_OK && got.bpm == 33);
        assert(b.track[1].mode == SEQ_MODE_MATRIX && b.track[1].mx.cell[MX_NOTE][0] == 5 && b.track[1].mx.cell[MX_NOTE][1] == 6);
        assert(b.track[1].mx_base == 36 && b.track[1].mx.len[MX_NOTE] == 16 && b.track[1].mx.speed[MX_NOTE] == 3);
    }

    /* Version 7 (stochastic, before matrices): modes and stochastic settings kept, matrices get defaults. */
    {
        enum { M7 = SEQ_TRACKS + 4 * SEQ_TRACKS + SEQ_TRACKS * SEQ_LANES + 5 * SEQ_TRACKS };
        enum { P7 = sizeof(persist_settings_t) + SEQ_TRACKS * PAT3 + SEQ_TRACKS + PROJECT_NAME_LEN + 1 + M7 };
        static uint8_t blob[16 + P7];
        memset(blob, 0, sizeof(blob));
        persist_settings_t ls = S(44);
        memcpy(blob + 16, &ls, sizeof(ls));
        uint8_t *name_at = blob + 16 + sizeof(ls) + SEQ_TRACKS * PAT3 + SEQ_TRACKS;
        memcpy(name_at, "SEVEN", 5);
        uint8_t *modes = name_at + PROJECT_NAME_LEN + 1;
        modes[3] = SEQ_MODE_STOCH;
        uint8_t *stoch = modes + SEQ_TRACKS + 4 * SEQ_TRACKS + SEQ_TRACKS * SEQ_LANES;
        stoch[3 * 5 + 0] = 77;                                  /* track 3 density */
        stoch[3 * 5 + 4] = 11;                                  /* mutate */
        uint32_t h[4] = {0x5153584Fu, 7u, 5u, persist_crc32(blob + 16, P7)};
        memcpy(blob, h, sizeof(h));
        stub_raw(stub_sector(16, 0), blob, sizeof(blob));
        persist_list(info);
        assert(info[16].state == SLOT_USED && !strcmp(info[16].name, "SEVEN"));
        assert(persist_load(16, &b, &got, name) == PERSIST_OK && got.bpm == 44);
        assert(b.track[3].mode == SEQ_MODE_STOCH && b.track[3].stoch.density == 77 && b.track[3].stoch.mutate == 11);
        assert(b.track[2].mx.len[MX_NOTE] == 16 && b.track[2].mx_base == 48);
    }

    /* Version 5 (track modes and chords, before multitrack lanes) keeps its modes; lanes get the defaults. */
    {
        enum { P5 = sizeof(persist_settings_t) + SEQ_TRACKS * PAT3 + SEQ_TRACKS + PROJECT_NAME_LEN + 1 + SEQ_TRACKS + 4 * SEQ_TRACKS };
        static uint8_t blob[16 + P5];
        memset(blob, 0, sizeof(blob));
        persist_settings_t ls = S(55);
        memcpy(blob + 16, &ls, sizeof(ls));
        memcpy(blob + 16 + P5 - SEQ_TRACKS - 4 * SEQ_TRACKS - PROJECT_NAME_LEN - 1, "FIVE", 4);
        uint8_t *modes = blob + 16 + P5 - SEQ_TRACKS - 4 * SEQ_TRACKS;
        modes[2] = SEQ_MODE_CHORD;
        modes[SEQ_TRACKS + 4 * 2 + 0] = 7;                    /* track 2: chord type 7 */
        uint32_t h[4] = {0x5153584Fu, 5u, 4u, persist_crc32(blob + 16, P5)};
        memcpy(blob, h, sizeof(h));
        stub_raw(stub_sector(17, 0), blob, sizeof(blob));
        persist_list(info);
        assert(info[17].state == SLOT_USED && !strcmp(info[17].name, "FIVE"));
        assert(persist_load(17, &b, &got, name) == PERSIST_OK && got.bpm == 55);
        assert(b.track[2].mode == SEQ_MODE_CHORD && b.track[2].chord.type == 7 && b.track[0].mode == SEQ_MODE_MONO);
        assert(b.track[4].lane_note[0] == 36 && b.track[4].lane_note[7] == 49);
    }

    /* Version 4 (named, before track modes) reads back as poly too. */
    {
        enum { P4 = sizeof(persist_settings_t) + SEQ_TRACKS * PAT3 + SEQ_TRACKS + PROJECT_NAME_LEN + 1 };
        uint8_t blob[16 + P4];
        memset(blob, 0, sizeof(blob));
        persist_settings_t ls = S(66);
        memcpy(blob + 16, &ls, sizeof(ls));
        seq_t old;
        seq_init(&old, (seq_io_t){on, off, 0, 0});
        seq_step_toggle(&old.track[1].pat, 2, 50);
        for (int t = 0; t < SEQ_TRACKS; t++) put_pat3(blob + 16 + sizeof(ls) + t * PAT3, &old.track[t].pat);
        memcpy(blob + 16 + P4 - PROJECT_NAME_LEN - 1, "OLDNAMED", 8);
        uint32_t h[4] = {0x5153584Fu, 4u, 3u, persist_crc32(blob + 16, P4)};
        memcpy(blob, h, sizeof(h));
        stub_raw(stub_sector(18, 0), blob, sizeof(blob));
        persist_list(info);
        assert(info[18].state == SLOT_USED && !strcmp(info[18].name, "OLDNAMED"));
        assert(persist_load(18, &b, &got, name) == PERSIST_OK && got.bpm == 66);
        assert(b.track[1].mode == SEQ_MODE_POLY && seq_step_find(&b.track[1].pat.steps[2], 50) >= 0);
    }

    /* Arpeggiator and LFO settings round-trip, per track; hidden notes of non-poly tracks are not kept. */
    {
        seq_t x, y;
        seq_init(&x, (seq_io_t){on, off, 0, 0});
        seq_init(&y, (seq_io_t){on, off, 0, 0});
        x.track[1].arp = (seq_arp_t){1, SEQ_ARP_UPDN, 4, 3, 80, 11};
        x.track[5].arp = (seq_arp_t){0, SEQ_ARP_UP, 2, 2, 60, SEQ_ARP_LEN_NEXT};
        x.track[7].arp = (seq_arp_t){1, SEQ_ARP_DOWN, 1, 4, 100, 0};
        x.track[6].lfo = (seq_lfo_t){1, SEQ_LFO_SAW_DOWN, 6, 35, SEQ_LFO_GATE, 74};
        x.track[3].lfo = (seq_lfo_t){1, SEQ_LFO_RANDOM, 0, 100, SEQ_LFO_CC, 127};
        x.track[0].mode = SEQ_MODE_POLY;
        for (int n = 60; n < 64; n++) seq_step_toggle(&x.track[0].pat, 7, (uint8_t)n);
        x.track[2].mode = SEQ_MODE_MONO;                     /* three hidden notes on step 3 */
        for (int n = 50; n < 53; n++) seq_step_toggle(&x.track[2].pat, 3, (uint8_t)n);
        x.track[2].pat.steps[3].vel = 77;
        x.track[2].pat.steps[3].gate = 33;
        x.track[2].pat.steps[3].prob = 55;
        x.track[4].mode = SEQ_MODE_MULTI;                    /* a multi track keeps all four lanes */
        for (int n = 0; n < 4; n++) seq_step_toggle(&x.track[4].pat, 1, (uint8_t)n);
        assert(persist_save(15, "FX", &x, &set) == PERSIST_OK);
        assert(persist_load(15, &y, &got, name) == PERSIST_OK);
        assert(y.track[1].arp.on && y.track[1].arp.pattern == SEQ_ARP_UPDN && y.track[1].arp.rate == 4 &&
               y.track[1].arp.octaves == 3 && y.track[1].arp.gate == 80 && y.track[1].arp.len == 11);
        assert(y.track[5].arp.len == SEQ_ARP_LEN_NEXT && y.track[5].arp.octaves == 2 && y.track[7].arp.len == 0 && y.track[7].arp.octaves == 4);
        assert(y.track[6].lfo.on && y.track[6].lfo.shape == SEQ_LFO_SAW_DOWN && y.track[6].lfo.rate == 6 &&
               y.track[6].lfo.depth == 35 && y.track[6].lfo.dest == SEQ_LFO_GATE && y.track[6].lfo.cc == 74);
        assert(y.track[3].lfo.cc == 127 && y.track[3].lfo.shape == SEQ_LFO_RANDOM);
        assert(!y.track[0].arp.on && y.track[0].arp.len == 4 && !y.track[5].lfo.on && y.track[5].lfo.depth == 50 && y.track[5].arp.gate == 60);
        for (int n = 0; n < 4; n++) assert(seq_step_find(&y.track[0].pat.steps[7], (uint8_t)(60 + n)) >= 0);
        assert(y.track[2].pat.steps[3].note[0] == 50 && y.track[2].pat.steps[3].note[1] == SEQ_NOTE_NONE);
        assert(y.track[2].pat.steps[3].vel == 77 && y.track[2].pat.steps[3].gate == 33 && y.track[2].pat.steps[3].prob == 55);
        for (int n = 0; n < 4; n++) assert(seq_step_find(&y.track[4].pat.steps[1], (uint8_t)n) >= 0);
        /* The track in memory still has its hidden notes: only the saved copy lost them. */
        assert(seq_step_find(&x.track[2].pat.steps[3], 52) >= 0);
    }

    /* The worst case (every track a full Multi, or a full Poly, or a full Matrix) fits one sector. */
    {
        static const int modes[3] = {SEQ_MODE_POLY, SEQ_MODE_MULTI, SEQ_MODE_MATRIX};
        for (int mi = 0; mi < 3; mi++) {
            seq_t x, y;
            seq_init(&x, (seq_io_t){on, off, 0, 0});
            seq_init(&y, (seq_io_t){on, off, 0, 0});
            for (int t = 0; t < SEQ_TRACKS; t++) {
                x.track[t].mode = (uint8_t)modes[mi];
                x.track[t].pat.length = 64;
                for (int i = 0; i < 64; i++) {
                    for (int n = 0; n < 4; n++) x.track[t].pat.steps[i].note[n] = (uint8_t)(n < 4 ? (modes[mi] == SEQ_MODE_MULTI ? n : 40 + n) : 0);
                    x.track[t].pat.steps[i].vel = (uint8_t)(1 + i);
                }
                x.track[t].arp = (seq_arp_t){1, SEQ_ARP_RANDOM, 5, 4, 100, 17};
                x.track[t].lfo = (seq_lfo_t){1, SEQ_LFO_RANDOM, 7, 100, SEQ_LFO_GATE, 127};
            }
            assert(persist_save(16, "WORST", &x, &set) == PERSIST_OK);
            assert(persist_load(16, &y, &got, name) == PERSIST_OK);
            for (int t = 0; t < SEQ_TRACKS; t++) {
                assert(y.track[t].pat.steps[63].vel == 64 && y.track[t].lfo.cc == 127 && y.track[t].arp.octaves == 4);
                if (modes[mi] != SEQ_MODE_MATRIX) assert(y.track[t].pat.steps[63].note[3] == x.track[t].pat.steps[63].note[3]);
            }
        }
    }

    /* Version 11: division, lane channels, stochastic ranges, the song and the sync options round-trip. */
    {
        seq_t x, y;
        seq_init(&x, (seq_io_t){on, off, 0, 0});
        seq_init(&y, (seq_io_t){on, off, 0, 0});
        x.track[0].div = 1;
        x.track[7].div = 7;
        x.track[3].mode = SEQ_MODE_MULTI;
        for (int l = 0; l < SEQ_LANES; l++) x.track[3].lane_chan[l] = (uint8_t)(l * 2);       /* 0, 2, ... 14 */
        x.track[3].lane_chan[7] = 16;
        x.track[5].mode = SEQ_MODE_STOCH;
        x.track[5].svel_lo = 40; x.track[5].svel_hi = 110; x.track[5].sgate_lo = 3; x.track[5].sgate_hi = 96;
        x.song.on = 1;
        x.song.len = 3;
        x.song.e[0] = (seq_song_entry_t){0x81, 1, 0};
        x.song.e[1] = (seq_song_entry_t){0x00, 32, SEQ_SONG_ALL};
        x.song.e[2] = (seq_song_entry_t){0x7E, 7, 3};
        x.song.e[31] = (seq_song_entry_t){0x55, 9, 2};
        x.opts = (seq_opts_t){4, 2, 0};
        assert(persist_save(13, "EXT", &x, &set) == PERSIST_OK);
        assert(persist_load(13, &y, &got, name) == PERSIST_OK);
        assert(y.track[0].div == 1 && y.track[7].div == 7 && y.track[1].div == SEQ_DIV_DEFAULT);
        for (int l = 0; l < SEQ_LANES; l++) assert(y.track[3].lane_chan[l] == x.track[3].lane_chan[l]);
        assert(y.track[5].svel_lo == 40 && y.track[5].svel_hi == 110 && y.track[5].sgate_lo == 3 && y.track[5].sgate_hi == 96);
        assert(y.song.on == 1 && y.song.len == 3 && memcmp(&y.song, &x.song, sizeof(x.song)) == 0);
        assert(y.song_pos == -1);
        assert(y.opts.clk_out == 4 && y.opts.midi_clock == 2 && y.opts.start_stop == 0);
        /* the worst case still fits when all of it is in use */
        for (int t = 0; t < SEQ_TRACKS; t++) {
            x.track[t].mode = SEQ_MODE_MULTI;
            x.track[t].pat.length = 64;
            for (int i = 0; i < 64; i++) for (int n = 0; n < 4; n++) x.track[t].pat.steps[i].note[n] = (uint8_t)n;
        }
        assert(persist_save(13, "EXT WORST", &x, &set) == PERSIST_OK);
        assert(persist_load(13, &y, &got, name) == PERSIST_OK && y.song.e[31].bars == 9 && y.opts.clk_out == 4);
    }

    /* A project saved by the previous version (10) still loads; the new settings take their defaults. */
    {
        uint8_t img[4096];
        unsigned n = 0;
        persist_settings_t old = S(111);
        memcpy(img + n, &old, sizeof(old)); n += sizeof(old);
        uint8_t muted[SEQ_TRACKS] = {0, 1, 0, 0, 0, 0, 0, 0};
        memcpy(img + n, muted, SEQ_TRACKS); n += SEQ_TRACKS;
        char nm[PROJECT_NAME_LEN + 1] = "V10 PROJECT";
        memcpy(img + n, nm, sizeof(nm)); n += sizeof(nm);
        memset(img + n, SEQ_MODE_MONO, SEQ_TRACKS); n += SEQ_TRACKS;                     /* modes */
        memset(img + n, 0, sizeof(seq_chord_t) * SEQ_TRACKS); n += sizeof(seq_chord_t) * SEQ_TRACKS;
        for (int t = 0; t < SEQ_TRACKS; t++) { seq_stoch_t st = {60, 48, 72, SEQ_W_FLAT, 30}; memcpy(img + n, &st, sizeof(st)); n += sizeof(st); }
        for (int t = 0; t < SEQ_TRACKS; t++) {                                           /* arp: on, pattern, rate, oct|len<<3, gate */
            uint8_t a[5] = {(uint8_t)(t == 1), SEQ_ARP_DOWN, 3, (uint8_t)(2 | 6 << 3), 70};
            memcpy(img + n, a, 5); n += 5;
        }
        for (int t = 0; t < SEQ_TRACKS; t++) { seq_lfo_t l = {(uint8_t)(t == 2), SEQ_LFO_TRI, 5, 40, SEQ_LFO_VEL, 9}; memcpy(img + n, &l, sizeof(l)); n += sizeof(l); }
        for (int t = 0; t < SEQ_TRACKS; t++) {
            img[n++] = 24; img[n++] = SEQ_REV; img[n++] = 99; img[n++] = 11;            /* length, dir, def vel, def gate */
            for (int i = 0; i < 64; i++) {
                img[n++] = (t == 0 && i == 2) ? 55 : SEQ_NOTE_NONE;
                img[n++] = 90; img[n++] = 7; img[n++] = 80;
            }
        }
        uint8_t blob[16 + 4096];
        uint32_t h[4] = {0x5153584Fu, 10u, 90u, persist_crc32(img, n)};
        memcpy(blob, h, 16);
        memcpy(blob + 16, img, n);
        seq_t y;
        seq_init(&y, (seq_io_t){on, off, 0, 0});
        stub_raw(stub_sector(12, 0), blob, 16 + n);
        persist_list(info);
        assert(info[12].state == SLOT_USED && !strcmp(info[12].name, "V10 PROJECT"));
        assert(persist_load(12, &y, &got, name) == PERSIST_OK && got.bpm == 111);
        assert(y.track[0].pat.steps[2].note[0] == 55 && y.track[0].pat.steps[2].vel == 90 && y.track[0].pat.steps[2].gate == 7 &&
               y.track[0].pat.steps[2].prob == 80 && y.track[0].pat.length == 24 && y.track[0].pat.dir == SEQ_REV);
        assert(y.track[1].muted && y.track[1].arp.on && y.track[1].arp.pattern == SEQ_ARP_DOWN && y.track[1].arp.len == 6 && y.track[1].arp.octaves == 2);
        assert(y.track[2].lfo.on && y.track[2].lfo.shape == SEQ_LFO_TRI && y.track[2].lfo.cc == 9);
        assert(y.track[0].div == SEQ_DIV_DEFAULT && y.track[3].lane_chan[0] == 0 && y.track[0].svel_hi == 0);
        assert(y.song.len == 0 && !y.song.on && y.opts.clk_out == 2 && y.opts.midi_clock == 1 && y.opts.start_stop == 1);
    }

    /* Delete: the project goes, nothing else is touched. */
    {
        seq_t x;
        seq_init(&x, (seq_io_t){on, off, 0, 0});
        assert(persist_save(7, "DOOMED", &x, &set) == PERSIST_OK);
        assert(persist_save(7, "DOOMED 2", &x, &set) == PERSIST_OK);        /* both sectors of slot 7 hold a copy */
        assert(persist_save(8, "SURVIVOR", &x, &set) == PERSIST_OK);
        assert(persist_delete(-1) == PERSIST_BAD_SLOT && persist_delete(20) == PERSIST_BAD_SLOT);
        unsigned e0 = stub_erases;
        assert(persist_delete(7) == PERSIST_OK);
        unsigned gone = stub_erases - e0;
        /* the two main sectors, and the spill sector of an earlier test's save in this slot, which is ours and is cleared with it */
        assert(gone >= 2 && gone <= 4);
        persist_list(info);
        assert(info[7].state == SLOT_EMPTY && info[8].state == SLOT_USED && !strcmp(info[8].name, "SURVIVOR"));
        assert(persist_load(7, &x, &got, name) == PERSIST_NOTHING_SAVED);
        assert(persist_delete(7) == PERSIST_NOTHING_SAVED && stub_erases == e0 + gone);        /* an empty slot: no erase */
        assert(persist_save(7, "AGAIN", &x, &set) == PERSIST_OK);               /* and the slot is usable again */
        persist_list(info);
        assert(info[7].state == SLOT_USED && !strcmp(info[7].name, "AGAIN"));
        /* Foreign data: refused, untouched. */
        uint8_t junk[64];
        memset(junk, 0x5A, sizeof(junk));
        stub_raw(stub_sector(6, 1), junk, sizeof(junk));
        e0 = stub_erases;
        assert(persist_save(6, "x", &x, &set) == PERSIST_LOCKED);
        assert(persist_delete(6) == PERSIST_LOCKED && stub_erases == e0);
        /* The erase limit: refused, and the project is still there. */
        stub_refuse_erase = true;
        assert(persist_delete(8) == PERSIST_ERASE_REFUSED);
        stub_refuse_erase = false;
        persist_list(info);
        assert(info[8].state == SLOT_USED && persist_load(8, &x, &got, name) == PERSIST_OK && !strcmp(name, "SURVIVOR"));
        /* A slot with an old copy and a newer one: deleting must not bring the old one back. */
        assert(persist_save(9, "OLD", &x, &set) == PERSIST_OK);
        assert(persist_save(9, "NEW", &x, &set) == PERSIST_OK);
        assert(persist_delete(9) == PERSIST_OK);
        persist_list(info);
        assert(info[9].state == SLOT_EMPTY);
    }

    /* The SDK's erase limit is honoured: nothing written, and it says so. */
    w = stub_writes;
    stub_refuse_erase = true;
    assert(persist_save(9, "x", &a, &set) == PERSIST_ERASE_REFUSED && stub_writes == w);
    stub_refuse_erase = false;

    /* Version 12: ratchets, locks, humanize, swing, CV mode, song extras; a big project spills into a second sector. */
    {
        seq_t big, y;
        seq_init(&big, (seq_io_t){on, off, 0, 0});
        for (int t = 0; t < SEQ_TRACKS; t++) {
            big.track[t].mode = SEQ_MODE_POLY;
            for (int i = 0; i < SEQ_MAX_STEPS; i++) {
                for (int n = 0; n < SEQ_POLY; n++) seq_step_toggle(&big.track[t].pat, i, (uint8_t)(40 + n + t));
                big.track[t].pat.steps[i].rat = SEQ_RAT_MAKE(1 + (i + t) % 4, (i + t) % 3);
                big.track[t].pat.steps[i].lock = (i + t) % 5 == 0 ? SEQ_LOCK_NONE : (uint8_t)((i * 2 + t) & 127);
            }
            big.track[t].pat.length = 64;
            big.track[t].hum_time = (uint8_t)(10 * t);
            big.track[t].hum_vel = (uint8_t)(100 - 10 * t);
            big.track[t].swing = t % 2 ? (uint8_t)(50 + t) : 0;
            big.track[t].cv_mode = (uint8_t)(t % SEQ_CV_MODES);
            big.track[t].lock_cc = (uint8_t)(20 + t);
            big.track[t].bank_msb = (uint8_t)(t % 3 == 0 ? SEQ_PC_OFF : t);
            big.track[t].bank_lsb = (uint8_t)(t % 2 ? SEQ_PC_OFF : 100 + t);
            big.track[t].program = (uint8_t)(127 - t);
        }
        big.song.on = 1; big.song.len = 3; big.song.once = 1;
        big.song.e[0] = (seq_song_entry_t){1, 4, 0, -7, 0};
        big.song.e[1] = (seq_song_entry_t){2, 8, SEQ_SONG_ALL, 12, 3};
        big.song.e[2] = (seq_song_entry_t){4, 1, 2, 0, 1};
        unsigned e0 = stub_erases;
        assert(persist_save(10, "Spills", &big, &set) == PERSIST_OK);
        assert(stub_erases == e0 + 1);                                   /* the first sector (the spill sector was blank: not erased) */
        spill_hdr_t sh;
        int used = -1;
        for (int k = 0; k < 2; k++) {
            storage_read(stub_sector(10, k), &sh, 8);
            if (sh.magic == 0x5153584Fu) used = k;
        }
        assert(used >= 0);
        storage_read(stub_spill(10, used), &sh, sizeof(sh));
        assert(sh.magic == 0x5053584Fu);
        assert(persist_load(10, &y, &got, name) == PERSIST_OK && !strcmp(name, "Spills"));
        for (int t = 0; t < SEQ_TRACKS; t++) {
            assert(memcmp(&y.track[t].pat, &big.track[t].pat, sizeof(seq_pattern_t)) == 0);
            assert(y.track[t].hum_time == big.track[t].hum_time && y.track[t].hum_vel == big.track[t].hum_vel);
            assert(y.track[t].swing == big.track[t].swing && y.track[t].cv_mode == big.track[t].cv_mode);
            assert(y.track[t].lock_cc == big.track[t].lock_cc && y.track[t].lock_val == -1);
            assert(y.track[t].bank_msb == big.track[t].bank_msb && y.track[t].bank_lsb == big.track[t].bank_lsb &&
                   y.track[t].program == big.track[t].program);
        }
        assert(y.song.once == 1 && y.song.len == 3 && y.song.e[0].transpose == -7 && y.song.e[1].transpose == 12 &&
               y.song.e[1].jump == 3 && y.song.e[2].jump == 1 && y.song.e[2].page == 2 && y.song.e[1].bars == 8);
        persist_list(info);
        assert(info[10].state == SLOT_USED && !strcmp(info[10].name, "Spills"));

        /* A second save goes to the other copy, with its own spill sector; the first stays valid until then. */
        big.track[0].pat.steps[0].lock = 5;
        assert(persist_save(10, "Spills 2", &big, &set) == PERSIST_OK);
        assert(persist_load(10, &y, &got, name) == PERSIST_OK && !strcmp(name, "Spills 2") && y.track[0].pat.steps[0].lock == 5);
        /* The newest copy's spill sector rots: the load falls back to the older copy, whole. */
        int newest = -1;
        uint32_t best = 0;
        for (int k = 0; k < 2; k++) {
            uint32_t hh[4];
            storage_read(stub_sector(10, k), hh, sizeof(hh));
            if (hh[2] > best) { best = hh[2]; newest = k; }
        }
        stub_corrupt(stub_spill(10, newest) + 200);
        assert(persist_load(10, &y, &got, name) == PERSIST_OK && !strcmp(name, "Spills"));
        assert(y.track[0].pat.steps[0].lock != 5);

        /* An erase the SDK refuses stops the save before anything is touched in the newest copy. */
        stub_refuse_erase = true;
        assert(persist_save(10, "No", &big, &set) == PERSIST_ERASE_REFUSED);
        stub_refuse_erase = false;
        assert(persist_load(10, &y, &got, name) == PERSIST_OK && !strcmp(name, "Spills"));

        /* A small project needs no spill sector: one erase, and the spill sector stays blank. */
        seq_t small;
        seq_init(&small, (seq_io_t){on, off, 0, 0});
        e0 = stub_erases;
        assert(persist_save(11, "Tiny", &small, &set) == PERSIST_OK && stub_erases == e0 + 1);
        uint8_t blank[16], ff[16];
        memset(ff, 0xFF, sizeof(ff));
        for (int k = 0; k < 2; k++) { storage_read(stub_spill(11, k), blank, 16); assert(!memcmp(blank, ff, 16)); }
        assert(persist_load(11, &y, &got, name) == PERSIST_OK && y.track[3].pat.steps[9].lock == SEQ_LOCK_NONE && y.track[3].lock_cc == 74);

        /* Deleting a project takes its spill sectors too (and only those). */
        assert(persist_save(10, "Spills 3", &big, &set) == PERSIST_OK);
        e0 = stub_erases;
        assert(persist_delete(10) == PERSIST_OK && stub_erases >= e0 + 3);
        for (int k = 0; k < 2; k++) {
            storage_read(stub_spill(10, k), blank, 16);
            assert(!memcmp(blank, ff, 16));
            storage_read(stub_sector(10, k), blank, 16);
            assert(!memcmp(blank, ff, 16));
        }
        persist_list(info);
        assert(info[10].state == SLOT_EMPTY && info[11].state == SLOT_USED);

        /* Foreign data in a spill sector locks the slot just like in the first one: nothing written or erased. */
        uint8_t other[16] = "NOT-OUR-DATA!!!";
        stub_raw(stub_spill(9, 1) + 100, other, sizeof(other));
        e0 = stub_erases; w = stub_writes;
        assert(persist_save(9, "x", &big, &set) == PERSIST_LOCKED && persist_delete(9) == PERSIST_LOCKED);
        assert(stub_erases == e0 && stub_writes == w);
        stub_raw(stub_spill(2, 0), other, sizeof(other));
        persist_list(info);
        assert(info[2].state == SLOT_LOCKED);

        /* A version-11 project (the same image without the version-12 part) still loads, with the new settings at their defaults. */
        seq_t v;
        seq_init(&v, (seq_io_t){on, off, 0, 0});
        seq_step_toggle(&v.track[2].pat, 5, 66);
        v.track[2].div = 2;
        v.song.on = 1; v.song.len = 1; v.song.e[0].bars = 3; v.song.e[0].mutes = 4;
        assert(persist_save(16, "V11", &v, &set) == PERSIST_OK);
        {
            static uint8_t sec[4096];
            int k = 0;
            uint32_t hh[4];
            storage_read(stub_sector(16, 0), hh, sizeof(hh));
            if (hh[0] != 0x5153584Fu) k = 1;
            storage_read(stub_sector(16, k), sec, sizeof(sec));
            memcpy(hh, sec, sizeof(hh));
            assert(hh[1] == 14u);
            unsigned image_len = 0;
            for (unsigned n = 4095; n > 16; n--) if (sec[n] != 0xFF) { image_len = n + 1 - 16; break; }
            (void)image_len;
            /* the image of a version-12 save is [v11 image][X block]: cut the X block off and rewrite the header */
            unsigned x_len = SEQ_TRACKS * SEQ_MAX_STEPS * 2 + SEQ_TRACKS * 5 + SEQ_SONG_MAX * 2 + 1;
            static uint8_t full12[4096];
            memcpy(full12, sec + 16, 4080);
            /* the X block ends the image, which ends where the 0xFF fill begins; the last X byte (song once) is 0, not 0xFF */
            unsigned len12 = 0;
            for (unsigned n = 4079; n > 0; n--) if (full12[n] != 0xFF) { len12 = n + 1; break; }
            /* the final bytes of a small image can legitimately be 0xFF (lock NONE), so find the length from the modes instead */
            (void)len12;
            unsigned len11 = 0;
            {
                /* version 11 length = fixed part + per track records + ext; compute from the mode bytes (all MONO here: 4-byte steps) */
                unsigned fixed10 = sizeof(persist_settings_t) + SEQ_TRACKS + PROJECT_NAME_LEN + 1 + SEQ_TRACKS + 4 * SEQ_TRACKS + 5 * SEQ_TRACKS + 5 * SEQ_TRACKS + 6 * SEQ_TRACKS;
                unsigned tracks = SEQ_TRACKS * (4 + SEQ_MAX_STEPS * 4);
                unsigned ext = SEQ_TRACKS + SEQ_TRACKS * SEQ_LANES + SEQ_TRACKS * 4 + 2 + SEQ_SONG_MAX * 2 + 3;
                len11 = fixed10 + tracks + ext;
            }
            (void)x_len;
            hh[1] = 11u;
            hh[3] = persist_crc32(full12, len11);
            static uint8_t out[4096];
            memset(out, 0xFF, sizeof(out));
            memcpy(out, hh, sizeof(hh));
            memcpy(out + 16, full12, len11);
            stub_raw(stub_sector(17, 0), out, 16 + len11);
            /* the same image as version 12: the version-12 block kept, only the bank and program bytes cut off */
            unsigned len12v = len11 + x_len;
            hh[1] = 12u;
            hh[3] = persist_crc32(full12, len12v);
            memset(out, 0xFF, sizeof(out));
            memcpy(out, hh, sizeof(hh));
            memcpy(out + 16, full12, len12v);
            stub_raw(stub_sector(18, 0), out, 16 + len12v);
        }
        persist_list(info);
        assert(info[17].state == SLOT_USED && !strcmp(info[17].name, "V11"));
        assert(persist_load(17, &y, &got, name) == PERSIST_OK);
        assert(seq_step_find(&y.track[2].pat.steps[5], 66) >= 0 && y.track[2].div == 2 && y.song.on && y.song.e[0].bars == 3 && y.song.e[0].mutes == 4);
        assert(y.track[2].pat.steps[5].rat == 0 && y.track[2].pat.steps[5].lock == SEQ_LOCK_NONE);
        assert(y.track[2].hum_time == 0 && y.track[2].swing == 0 && y.track[2].cv_mode == SEQ_CV_PITCH && y.track[2].lock_cc == 74);
        assert(y.song.e[0].transpose == 0 && y.song.e[0].jump == 0 && y.song.once == 0);
        assert(y.track[2].bank_msb == SEQ_PC_OFF && y.track[2].bank_lsb == SEQ_PC_OFF && y.track[2].program == SEQ_PC_OFF);
        persist_list(info);
        assert(info[18].state == SLOT_USED && !strcmp(info[18].name, "V11"));
        assert(persist_load(18, &y, &got, name) == PERSIST_OK && y.track[2].div == 2 && y.track[2].program == SEQ_PC_OFF);
    }

    /* Version 15: patterns. The other patterns go to the copy's extra sectors; a project without any stays version 14. */
    {
        static seq_bank_t bank_a, bank_b;
        static seq_t pa, pb;
        seq_init(&pa, (seq_io_t){on, off, 0, 0});
        seq_bank_clear(&bank_a);
        pa.bank = &bank_a;
        seq_step_toggle(&pa.track[0].pat, 0, 60);                       /* pattern 1 */
        assert(seq_pattern_select(&pa, 3));                            /* pattern 4: a few notes on every track */
        for (int t = 0; t < SEQ_TRACKS; t++) {
            pa.track[t].mode = t == 6 ? SEQ_MODE_POLY : SEQ_MODE_MONO;
            for (int i = 0; i < 40; i++) seq_step_toggle(&pa.track[t].pat, i, (uint8_t)(40 + (i * 3 + t) % 40));
            pa.track[t].pat.length = 48;
        }
        pa.track[5].pat.steps[7].lock = 99;
        assert(seq_pattern_select(&pa, 9));                            /* pattern 10 */
        seq_step_toggle(&pa.track[2].pat, 5, 77);
        pa.song.on = 1; pa.song.len = 3;
        pa.song.e[0] = (seq_song_entry_t){0, 2, SEQ_SONG_ALL, 0, 0, 1};
        pa.song.e[1] = (seq_song_entry_t){0, 2, SEQ_SONG_ALL, 0, 0, 4};
        pa.song.e[2] = (seq_song_entry_t){0, 2, SEQ_SONG_ALL, 0, 0, 10};
        unsigned e0 = stub_erases;
        assert(persist_save(14, "PATS", &pa, &set) == PERSIST_OK);
        { uint32_t eh[4]; int has = 0;
          for (int k = 0; k < 2; k++) { storage_read(stub_ext(14, k, 0), eh, 16); has |= eh[0] == 0x5050584Fu; }
          assert(has && stub_erases > e0); }                           /* the pool is in the copy's extra sectors */
        seq_init(&pb, (seq_io_t){on, off, 0, 0});
        seq_bank_clear(&bank_b);
        pb.bank = &bank_b;
        assert(persist_load(14, &pb, &got, name) == PERSIST_OK && !strcmp(name, "PATS"));
        assert(pb.pattern == 9 && pb.track[2].pat.steps[5].note[0] == 77 && pb.song.e[1].pat1 == 4 && pb.song.e[2].pat1 == 10 && pb.song.e[0].pat1 == 1);
        assert(seq_pattern_used(&pb, 0) && seq_pattern_used(&pb, 3) && !seq_pattern_used(&pb, 4));
        assert(seq_pattern_select(&pb, 3) && pb.track[5].pat.steps[7].lock == 99 && pb.track[7].pat.length == 48 &&
               pb.track[3].pat.steps[39].note[0] == 40 + (39 * 3 + 3) % 40);
        assert(seq_pattern_select(&pb, 0) && pb.track[0].pat.steps[0].note[0] == 60);
        /* a project with no extra patterns is a version-14 one and does not touch the pool sectors */
        seq_t one;
        seq_init(&one, (seq_io_t){on, off, 0, 0});
        one.bank = &bank_b;
        seq_bank_clear(&bank_b);
        assert(persist_save(15, "ONE", &one, &set) == PERSIST_OK);
        { uint32_t hh[4]; storage_read(stub_sector(15, 0), hh, 16); uint32_t h1[4]; storage_read(stub_sector(15, 1), h1, 16);
          assert((hh[0] == 0x5153584Fu && hh[1] == 14u) || (h1[0] == 0x5153584Fu && h1[1] == 14u)); }
        /* a torn pool (a pool sector rots): that copy counts as unreadable, the older copy is used */
        assert(persist_save(14, "PATS 2", &pa, &set) == PERSIST_OK);
        uint32_t newest_ext = 0;
        { uint32_t best = 0; for (int k = 0; k < 2; k++) { uint32_t hh[4]; storage_read(stub_sector(14, k), hh, 16); if (hh[2] > best) { best = hh[2]; newest_ext = (uint32_t)k; } } }
        stub_corrupt(stub_ext(14, (int)newest_ext, 0) + 300);
        seq_init(&pb, (seq_io_t){on, off, 0, 0});
        pb.bank = &bank_b;
        assert(persist_load(14, &pb, &got, name) == PERSIST_OK && !strcmp(name, "PATS"));
        /* foreign data where the pool would go: refused, nothing written */
        stub_raw(stub_ext(16, 0, 0), "FOREIGN", 8);
        stub_raw(stub_ext(16, 1, 0), "FOREIGN", 8);
        unsigned w0 = stub_writes;
        assert(persist_save(16, "NOPE", &pa, &set) == PERSIST_LOCKED && stub_writes == w0);
        assert(persist_delete(14) == PERSIST_OK);
        for (int k = 0; k < 2; k++) for (int j = 0; j < (int)PROJECT_EXT_SECTORS; j++) {
            uint8_t hdr[16], ff[16]; memset(ff, 0xFF, 16); storage_read(stub_ext(14, k, j), hdr, 16); assert(!memcmp(hdr, ff, 16));
        }
        /* with no pool given, patterns are simply not kept */
        pa.bank = NULL;
        assert(persist_save(13, "NOBANK", &pa, &set) == PERSIST_OK);
    }

    /* Version 16: modulation lanes: routing in the image, the live pattern's values at the end of the pool stream. */
    {
        static seq_bank_t bank_a, bank_b;
        static seq_t la, lb;
        seq_init(&la, (seq_io_t){on, off, 0, 0});
        seq_bank_clear(&bank_a);
        la.bank = &bank_a;
        la.track[1].mroute[2] = (seq_mroute_t){SEQ_MT_BEND, 5, 10, 90, 1, 4, {{SEQ_MD_VEL, -40, 25}, {SEQ_MD_ARP_RATE, 100, 0}}};
        la.track[1].mdata[2].len = 128; la.track[1].mdata[2].div = 2;
        for (int i = 0; i < 128; i++) la.track[1].mdata[2].val[i] = (uint8_t)(i % 128);
        la.track[7].mdata[0].len = 5; la.track[7].mdata[0].val[4] = 77;
        assert(persist_save(12, "LANES", &la, &set) == PERSIST_OK);
        { uint32_t hh[4], h1[4]; storage_read(stub_sector(12, 0), hh, 16); storage_read(stub_sector(12, 1), h1, 16);
          assert((hh[0] == 0x5153584Fu && hh[1] == 16u) || (h1[0] == 0x5153584Fu && h1[1] == 16u)); }
        seq_init(&lb, (seq_io_t){on, off, 0, 0});
        seq_bank_clear(&bank_b);
        lb.bank = &bank_b;
        assert(persist_load(12, &lb, &got, name) == PERSIST_OK && !strcmp(name, "LANES"));
        assert(lb.track[1].mroute[2].type == SEQ_MT_BEND && lb.track[1].mroute[2].min == 10 && lb.track[1].mroute[2].max == 90 &&
               lb.track[1].mroute[2].smooth == 1 && lb.track[1].mroute[2].cv == 4 && lb.track[1].mroute[2].d[0].target == SEQ_MD_VEL &&
               lb.track[1].mroute[2].d[0].amount == -40 && lb.track[1].mroute[2].d[0].offset == 25 && lb.track[1].mroute[2].d[1].target == SEQ_MD_ARP_RATE);
        assert(lb.track[1].mdata[2].len == 128 && lb.track[1].mdata[2].div == 2 && lb.track[1].mdata[2].val[100] == 100 &&
               lb.track[7].mdata[0].len == 5 && lb.track[7].mdata[0].val[4] == 77 && lb.track[0].mdata[0].len == 16);
        assert(lb.track[0].mroute[0].type == SEQ_MT_OFF && lb.track[0].mroute[0].cc == 74 && lb.track[0].mroute[0].max == 127);
        /* with patterns too: each pattern keeps its own lanes, the routing is the project's */
        assert(seq_pattern_select(&la, 2));
        la.track[3].mdata[1].len = 9; la.track[3].mdata[1].val[8] = 120;
        seq_step_toggle(&la.track[0].pat, 1, 62);
        assert(persist_save(12, "LANES 2", &la, &set) == PERSIST_OK);
        seq_init(&lb, (seq_io_t){on, off, 0, 0});
        seq_bank_clear(&bank_b);
        lb.bank = &bank_b;
        assert(persist_load(12, &lb, &got, name) == PERSIST_OK && lb.pattern == 2);
        assert(lb.track[3].mdata[1].len == 9 && lb.track[3].mdata[1].val[8] == 120 && lb.track[1].mdata[2].len == 16);
        assert(lb.track[1].mroute[2].type == SEQ_MT_BEND);
        assert(seq_pattern_select(&lb, 0));
        assert(lb.track[1].mdata[2].len == 128 && lb.track[1].mdata[2].val[100] == 100 && lb.track[3].mdata[1].len == 16);
        /* with no pool given the live lanes still load */
        seq_init(&lb, (seq_io_t){on, off, 0, 0});
        lb.bank = NULL;
        assert(persist_save(11, "NOBANK L", &lb, &set) == PERSIST_OK);
        lb.track[2].mdata[3].len = 3; lb.track[2].mdata[3].val[2] = 9;
        assert(persist_save(11, "NOBANK L", &lb, &set) == PERSIST_OK);
        seq_init(&la, (seq_io_t){on, off, 0, 0});
        assert(persist_load(11, &la, &got, name) == PERSIST_OK && la.track[2].mdata[3].len == 3 && la.track[2].mdata[3].val[2] == 9);
        /* only a route and no values: version 16 as well; a project with neither stays version 14 */
        seq_init(&la, (seq_io_t){on, off, 0, 0});
        la.track[4].mroute[0].type = SEQ_MT_CC;
        assert(persist_save(10, "ROUTE", &la, &set) == PERSIST_OK);
        seq_init(&lb, (seq_io_t){on, off, 0, 0});
        assert(persist_load(10, &lb, &got, name) == PERSIST_OK && lb.track[4].mroute[0].type == SEQ_MT_CC && lb.track[4].mroute[0].cc == 74);
        /* a torn stream (a pool sector rots) falls back to the older copy */
        assert(persist_save(10, "ROUTE 2", &la, &set) == PERSIST_OK);
        assert(persist_delete(10) == PERSIST_OK && persist_delete(11) == PERSIST_OK && persist_delete(12) == PERSIST_OK);
    }

    /* Version 17: a track's harmonizer source (with or without lanes). */
    {
        static seq_t ha, hb;
        seq_init(&ha, (seq_io_t){on, off, 0, 0});
        ha.track[3].harm = 2;
        assert(persist_save(3, "HARM", &ha, &set) == PERSIST_OK);
        seq_init(&hb, (seq_io_t){on, off, 0, 0});
        assert(persist_load(3, &hb, &got, name) == PERSIST_OK && hb.track[3].harm == 2 && hb.track[0].harm == 0);
        assert(hb.track[0].mroute[0].max == 127 && hb.track[0].mroute[0].cc == 74);
        ha.track[3].harm = 0;
        assert(persist_save(3, "HARM", &ha, &set) == PERSIST_OK);
        assert(persist_load(3, &hb, &got, name) == PERSIST_OK && hb.track[3].harm == 0);
        ha.track[1].mroute[1].type = SEQ_MT_CC; ha.track[5].harm = 7;
        assert(persist_save(3, "HARM", &ha, &set) == PERSIST_OK);
        assert(persist_load(3, &hb, &got, name) == PERSIST_OK && hb.track[5].harm == 7 && hb.track[1].mroute[1].type == SEQ_MT_CC);
        assert(persist_delete(3) == PERSIST_OK);
    }

    /* Trig conditions live in the step's probability byte (above 100) and survive a save and a load; a percentage still does too */
    {
        seq_t ca, cb;
        seq_init(&ca, (seq_io_t){on, off, 0, 0});
        seq_init(&cb, (seq_io_t){on, off, 0, 0});
        seq_step_toggle(&ca.track[1].pat, 2, 60); ca.track[1].pat.steps[2].prob = 107;
        seq_step_toggle(&ca.track[1].pat, 3, 62); ca.track[1].pat.steps[3].prob = SEQ_COND_MAX;
        seq_step_toggle(&ca.track[1].pat, 4, 64); ca.track[1].pat.steps[4].prob = 33;
        assert(persist_save(18, "COND", &ca, &set) == PERSIST_OK);
        assert(persist_load(18, &cb, &got, name) == PERSIST_OK);
        assert(cb.track[1].pat.steps[2].prob == 107 && cb.track[1].pat.steps[3].prob == SEQ_COND_MAX && cb.track[1].pat.steps[4].prob == 33);
        assert(persist_delete(18) == PERSIST_OK);
    }

    /* Micro-timing rides in the top bits of the ratchet byte: it survives a save and a load, and needs no new format */
    {
        seq_t oa, ob;
        seq_init(&oa, (seq_io_t){on, off, 0, 0});
        seq_init(&ob, (seq_io_t){on, off, 0, 0});
        seq_step_toggle(&oa.track[2].pat, 5, 64);
        oa.track[2].pat.steps[5].rat = SEQ_RAT_MAKE(3, 1);
        seq_nudge_set(&oa.track[2].pat.steps[5], -6);
        seq_step_toggle(&oa.track[2].pat, 9, 67);
        seq_nudge_set(&oa.track[2].pat.steps[9], 9);
        assert(persist_save(17, "NUDGE", &oa, &set) == PERSIST_OK);
        assert(persist_load(17, &ob, &got, name) == PERSIST_OK);
        assert(seq_nudge_get(&ob.track[2].pat.steps[5]) == -6 && SEQ_RAT_HITS(&ob.track[2].pat.steps[5]) == 3 && SEQ_RAT_RAMP(&ob.track[2].pat.steps[5]) == 1);
        assert(seq_nudge_get(&ob.track[2].pat.steps[9]) == 9 && seq_nudge_get(&ob.track[2].pat.steps[0]) == 0);
        assert(persist_delete(17) == PERSIST_OK);
    }

    /* The CV / gate assignment survives a save and a load; a project on the factory routing keeps its older format */
    {
        seq_t oa, ob;
        seq_init(&oa, (seq_io_t){on, off, 0, 0});
        seq_init(&ob, (seq_io_t){on, off, 0, 0});
        assert(persist_save(17, "FACTORY", &oa, &set) == PERSIST_OK);
        assert(persist_load(17, &ob, &got, name) == PERSIST_OK && seq_out_is_default(&ob.cvo[4], false, 4) && seq_out_is_default(&ob.gto[7], true, 7));
        assert(persist_delete(17) == PERSIST_OK);
        seq_out_default(&oa.cvo[3], false, SEQ_CVM_ENV, 5); oa.cvo[3].a = 42; oa.cvo[3].b = 77;
        seq_out_default(&oa.cvo[6], false, SEQ_CVM_PITCH, 1); oa.cvo[6].a = 2; oa.cvo[6].b = 31; oa.cvo[6].c = 1;
        seq_out_default(&oa.gto[2], true, SEQ_GTM_ACCENT, 7); oa.gto[2].a = 90; oa.gto[2].c = 3;
        seq_out_default(&oa.gto[5], true, SEQ_GTM_CLOCK, 0); oa.gto[5].a = 4;
        assert(persist_save(17, "ROUTED", &oa, &set) == PERSIST_OK);
        assert(persist_load(17, &ob, &got, name) == PERSIST_OK);
        assert(ob.cvo[3].src == 5 && ob.cvo[3].mode == SEQ_CVM_ENV && ob.cvo[3].a == 42 && ob.cvo[3].b == 77);
        assert(ob.cvo[6].src == 1 && ob.cvo[6].a == 2 && ob.cvo[6].b == 31 && ob.cvo[6].c == 1);
        assert(ob.gto[2].src == 7 && ob.gto[2].mode == SEQ_GTM_ACCENT && ob.gto[2].a == 90 && ob.gto[2].c == 3);
        assert(ob.gto[5].mode == SEQ_GTM_CLOCK && ob.gto[5].a == 4 && seq_out_is_default(&ob.cvo[0], false, 0));
        assert(persist_delete(17) == PERSIST_OK);
    }

    /* A trig condition in a PROB cell survives a save and a load; a project without one keeps its older format */
    {
        seq_t qa, qb;
        seq_init(&qa, (seq_io_t){on, off, 0, 0});
        seq_init(&qb, (seq_io_t){on, off, 0, 0});
        qa.track[3].mode = SEQ_MODE_MATRIX;
        seq_matrix_default(&qa.track[3].mx);
        qa.track[3].mx.cell[MX_PROB][2] = 4;
        assert(persist_save(16, "PLAIN", &qa, &set) == PERSIST_OK);
        assert(persist_load(16, &qb, &got, name) == PERSIST_OK && qb.track[3].mx.cell[MX_PROB][2] == 4);
        assert(persist_delete(16) == PERSIST_OK);
        qa.track[3].mx.cell[MX_PROB][2] = 101;
        qa.track[3].mx.cell[MX_PROB][5] = SEQ_COND_MAX;
        qa.track[3].mx.cell[MX_PROB][6] = 6;
        qa.track[6].mode = SEQ_MODE_MATRIX;
        seq_matrix_default(&qa.track[6].mx);
        qa.track[6].mx.cell[MX_PROB][0] = SEQ_COND_1ST + 6;
        assert(persist_save(16, "CONDS", &qa, &set) == PERSIST_OK);
        assert(persist_load(16, &qb, &got, name) == PERSIST_OK);
        assert(qb.track[3].mx.cell[MX_PROB][2] == 101 && qb.track[3].mx.cell[MX_PROB][5] == SEQ_COND_MAX && qb.track[3].mx.cell[MX_PROB][6] == 6);
        assert(qb.track[6].mx.cell[MX_PROB][0] == SEQ_COND_1ST + 6 && qb.track[6].mode == SEQ_MODE_MATRIX);
        assert(persist_delete(16) == PERSIST_OK);
    }

    /* Steps with more than 4 notes (Poly chords, all 8 Multi lanes) survive a save and a load, and a pattern pack */
    {
        seq_t ha, hb;
        seq_init(&ha, (seq_io_t){on, off, 0, 0});
        seq_init(&hb, (seq_io_t){on, off, 0, 0});
        ha.track[1].mode = SEQ_MODE_POLY;
        for (int n = 0; n < 6; n++) seq_step_toggle(&ha.track[1].pat, 2, (uint8_t)(60 + n));
        ha.track[5].mode = SEQ_MODE_MULTI;
        for (int l = 0; l < SEQ_LANES; l++) seq_step_toggle(&ha.track[5].pat, 7, (uint8_t)l);
        seq_step_toggle(&ha.track[5].pat, 8, 3);
        assert(persist_save(15, "WIDE", &ha, &set) == PERSIST_OK);
        assert(persist_load(15, &hb, &got, name) == PERSIST_OK);
        for (int n = 0; n < 6; n++) assert(seq_step_find(&hb.track[1].pat.steps[2], (uint8_t)(60 + n)) >= 0);
        for (int l = 0; l < SEQ_LANES; l++) assert(seq_step_find(&hb.track[5].pat.steps[7], (uint8_t)l) >= 0);
        assert(seq_step_find(&hb.track[5].pat.steps[8], 3) >= 0 && seq_step_find(&hb.track[5].pat.steps[8], 4) < 0);
        assert(persist_delete(15) == PERSIST_OK);
        /* loading an older project over a wide one leaves no stale notes 5-8 */
        assert(persist_save(15, "NARROW", &hb, &set) == PERSIST_OK);
        seq_t hc;
        seq_init(&hc, (seq_io_t){on, off, 0, 0});
        hc.track[1].mode = SEQ_MODE_POLY;
        for (int n = 0; n < 8; n++) seq_step_toggle(&hc.track[1].pat, 5, (uint8_t)(40 + n));
        assert(persist_load(15, &hc, &got, name) == PERSIST_OK);
        assert(seq_step_empty(&hc.track[1].pat.steps[5]));
        assert(persist_delete(15) == PERSIST_OK);
        static uint8_t pk[SEQ_PAT_MAX];
        unsigned pn = seq_pattern_pack(&ha, pk);
        assert(seq_pattern_unpack(&hb, pk, pn));
        for (int l = 0; l < SEQ_LANES; l++) assert(seq_step_find(&hb.track[5].pat.steps[7], (uint8_t)l) >= 0);
        for (int n = 0; n < 6; n++) assert(seq_step_find(&hb.track[1].pat.steps[2], (uint8_t)(60 + n)) >= 0);
    }

    /* Repeat and accumulator: saved with the main pattern and with the others */
    {
        static seq_t ha, hb;
        seq_io_t io = {0};
        seq_init(&ha, io);
        seq_init(&hb, io);
        ha.track[2].pat.steps[63].note[0] = 60;
        ha.track[2].pat.steps[63].rep = SEQ_REP_MAKE(5, 3, 2);
        ha.track[2].pat.steps[63].acc = -7;
        ha.track[2].accum = (seq_accum_t){5, -9, SEQ_ACC_BOUNCE, SEQ_ACC_REPS};
        persist_settings_t set = {0}, got;
        char name[PROJECT_NAME_LEN + 1];
        assert(persist_save(15, "ACC", &ha, &set) == PERSIST_OK);
        hb.track[4].pat.steps[1].acc = 3;           /* must not survive a load */
        assert(persist_load(15, &hb, &got, name) == PERSIST_OK);
        assert(hb.track[2].pat.steps[63].rep == SEQ_REP_MAKE(5, 3, 2) && hb.track[2].pat.steps[63].acc == -7);
        assert(memcmp(&hb.track[2].accum, &ha.track[2].accum, sizeof(seq_accum_t)) == 0);
        assert(hb.track[4].pat.steps[1].acc == 0);
        static uint8_t pk[SEQ_PAT_MAX];
        unsigned pn = seq_pattern_pack(&ha, pk);
        seq_init(&hb, io);
        assert(seq_pattern_unpack(&hb, pk, pn));
        assert(hb.track[2].pat.steps[63].rep == SEQ_REP_MAKE(5, 3, 2) && hb.track[2].pat.steps[63].acc == -7);
        assert(persist_delete(15) == PERSIST_OK);
    }

    /* Lane lengths and levels of Multi tracks */
    {
        static seq_t ha, hb;
        seq_io_t io = {0};
        seq_init(&ha, io);
        seq_init(&hb, io);
        ha.track[6].mode = SEQ_MODE_MULTI;
        ha.track[6].lane_len[2] = 7;
        ha.track[6].lane_trim[7] = -35;
        hb.track[1].lane_len[0] = 5;                /* must not survive a load */
        persist_settings_t set = {0}, got;
        char name[PROJECT_NAME_LEN + 1];
        assert(persist_save(15, "LANES", &ha, &set) == PERSIST_OK);
        assert(persist_load(15, &hb, &got, name) == PERSIST_OK);
        assert(hb.track[6].lane_len[2] == 7 && hb.track[6].lane_trim[7] == -35 && hb.track[1].lane_len[0] == 0);
        assert(persist_delete(15) == PERSIST_OK);
    }

    /* Domino tracks: trigger marks, notes and the note length come back */
    {
        static seq_t ha, hb;
        seq_io_t io = {0};
        seq_init(&ha, io);
        seq_init(&hb, io);
        ha.track[2].mode = SEQ_MODE_DOMINO;
        seq_dom_toggle_trig(&ha.track[2].pat, 45);
        seq_dom_toggle_note(&ha.track[2].pat, 3, 67);
        ha.track[2].lane_len[0] = 7;
        persist_settings_t set = {0}, got;
        char name[PROJECT_NAME_LEN + 1];
        assert(persist_save(15, "DOMINO", &ha, &set) == PERSIST_OK);
        assert(persist_load(15, &hb, &got, name) == PERSIST_OK);
        assert(hb.track[2].mode == SEQ_MODE_DOMINO && seq_dom_trig(&hb.track[2].pat.steps[45]));
        assert(hb.track[2].pat.steps[3].note[0] == 67 && !seq_dom_trig(&hb.track[2].pat.steps[3]) && hb.track[2].lane_len[0] == 7);
        assert(persist_delete(15) == PERSIST_OK);
    }

    /* Saga tracks: stages with their durations, random range and mutes come back */
    {
        static seq_t ha, hb;
        seq_io_t io = {0};
        seq_init(&ha, io);
        seq_init(&hb, io);
        ha.track[3].mode = SEQ_MODE_SAGA;
        seq_saga_add(&ha.track[3].pat, 63);
        seq_saga_set_dur(&ha.track[3].pat.steps[63], 100);
        seq_saga_set_rand(&ha.track[3].pat.steps[63], 7);
        seq_saga_mute(&ha.track[3].pat, 63);
        persist_settings_t set = {0}, got;
        char name[PROJECT_NAME_LEN + 1];
        assert(persist_save(15, "SAGA", &ha, &set) == PERSIST_OK);
        assert(persist_load(15, &hb, &got, name) == PERSIST_OK);
        const seq_step_t *st = &hb.track[3].pat.steps[63];
        assert(hb.track[3].mode == SEQ_MODE_SAGA && seq_saga_on(st) && seq_saga_muted(st));
        assert(seq_saga_dur(st) == 100 && seq_saga_rand(st) == 7 && st->gate == 50);
        assert(persist_delete(15) == PERSIST_OK);
    }

    /* Drift settings come back */
    {
        static seq_t ha, hb;
        seq_io_t io = {0};
        seq_init(&ha, io);
        seq_init(&hb, io);
        ha.track[4].mode = SEQ_MODE_DRIFT;
        seq_dlane_t l = {SEQ_DRIFT_MELODY, 12, 4, 70, 1, 17, 21, 20, SEQ_DRIFT_SCALE, 3, 16, 11}, back;
        seq_drift_lane_set(&ha.track[4].pat, 7, &l);
        seq_drift_t g;
        seq_drift_get(&ha.track[4].pat, &g);
        g.seed = 99;
        g.frozen = 1;
        g.frozen_bar = 300;
        seq_drift_set(&ha.track[4].pat, &g);
        persist_settings_t set = {0}, got;
        char name[PROJECT_NAME_LEN + 1];
        assert(persist_save(15, "DRIFT", &ha, &set) == PERSIST_OK);
        assert(persist_load(15, &hb, &got, name) == PERSIST_OK);
        seq_drift_lane_get(&hb.track[4].pat, 7, &back);
        seq_drift_get(&hb.track[4].pat, &g);
        assert(hb.track[4].mode == SEQ_MODE_DRIFT && back.chan == 12 && back.octave == 4 && back.level == 70 && back.on);
        assert(back.rate == 17 && back.chance == 21 && back.len == 20 && back.notes == SEQ_DRIFT_SCALE && back.range == 3 && back.phrase == 16 && back.vary == 11);
        assert(g.seed == 99 && g.frozen && g.frozen_bar == 300);
        assert(persist_delete(15) == PERSIST_OK);
    }

    /* Everything stayed inside the project area: 160 KB at 0x4C0000 and the same again for spill sectors, nowhere else
     * (the official firmware's data is below 0x240000 and in a few sectors near the end of the 8 MB). */
    assert(stub_lowest_touched >= 0x4C0000u && stub_highest_touched <= 0x4C0000u + 80 * 4096 + PROJECT_EXT_SIZE);
    puts("persist tests passed");
    return 0;
}

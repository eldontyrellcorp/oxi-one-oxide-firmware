/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of ratchets, parameter locks, humanize, per-track swing, CV modulation and the song's transpose, jump and once. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "seq.h"

typedef struct { int tick, track, note, vel, on; } ev_t;
static ev_t ev[16384];
static int nev, now;
typedef struct { int tick, track, cc, val; } cc_t;
static cc_t ccs[256];
static int ncc;

static void on(void *c, int t, uint8_t n, uint8_t v) { (void)c; ev[nev++] = (ev_t){now, t, n, v, 1}; }
static void off(void *c, int t, uint8_t n) { (void)c; ev[nev++] = (ev_t){now, t, n, 0, 0}; }
static void cc(void *c, int t, uint8_t n, uint8_t v) { (void)c; ccs[ncc++] = (cc_t){now, t, n, v}; }

static void run(seq_t *s, int ticks)
{
    for (int i = 0; i < ticks; i++, now++) {
        seq_tick(s);
    }
}

static void fresh(seq_t *s)
{
    nev = now = ncc = 0;
    seq_init(s, (seq_io_t){on, off, 0, cc});
}

static int nth_on(int track, int nth)
{
    for (int i = 0; i < nev; i++) {
        if (ev[i].on && ev[i].track == track && nth-- == 0) {
            return i;
        }
    }
    return -1;
}

static int count_on(int track, int from, int to)
{
    int n = 0;
    for (int i = 0; i < nev; i++) {
        n += ev[i].on && ev[i].track == track && ev[i].tick >= from && ev[i].tick < to;
    }
    return n;
}

int main(void)
{
    seq_t s;

    /* ---- defaults ---- */
    fresh(&s);
    assert(s.track[0].pat.steps[0].rat == 0 && s.track[0].pat.steps[0].lock == SEQ_LOCK_NONE);
    assert(s.track[0].lock_cc == 74 && s.track[0].cv_mode == SEQ_CV_PITCH && s.track[0].swing == 0);
    assert(SEQ_RAT_HITS(&s.track[0].pat.steps[0]) == 1);

    /* ---- ratchet: 3 hits in a step, evenly spaced ---- */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].rat = SEQ_RAT_MAKE(3, 0);
    s.track[0].pat.steps[0].gate = 24;
    run(&s, 24);
    assert(count_on(0, 0, 24) == 3);
    assert(ev[nth_on(0, 0)].tick == 0 && ev[nth_on(0, 1)].tick == 8 && ev[nth_on(0, 2)].tick == 16);
    assert(ev[nth_on(0, 0)].vel == ev[nth_on(0, 2)].vel);              /* flat */
    run(&s, 24 * 15);                                                  /* the loop comes round again: still 3 a step */
    assert(count_on(0, 0, 24 * 16) == 3);

    /* ramps */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].rat = SEQ_RAT_MAKE(4, 1);
    run(&s, 24);
    assert(count_on(0, 0, 24) == 4);
    int v0 = ev[nth_on(0, 0)].vel, v3 = ev[nth_on(0, 3)].vel;
    assert(v0 < v3 && v3 == 100);
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].rat = SEQ_RAT_MAKE(4, 2);
    run(&s, 24);
    assert(ev[nth_on(0, 0)].vel == 100 && ev[nth_on(0, 3)].vel < 100);

    /* a ratcheted step is cut by the next step, and nothing is left sounding */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    seq_step_toggle(&s.track[0].pat, 1, 62);
    s.track[0].pat.steps[0].rat = SEQ_RAT_MAKE(4, 0);
    s.track[0].pat.steps[0].gate = 96;
    run(&s, 48);
    int sounding = 0;
    for (int i = 0; i < nev; i++) { sounding += ev[i].on ? 1 : -1; }
    assert(sounding == 0 && count_on(0, 0, 48) == 5);                 /* 4 hits, then the second step; all ended */

    /* the track's division sets the spacing; too fast to ratchet plays once */
    fresh(&s);
    s.track[0].div = 3;                                                /* 1/8T: 32 ticks a step */
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].rat = SEQ_RAT_MAKE(4, 0);
    run(&s, 32);
    assert(count_on(0, 0, 32) == 4 && ev[nth_on(0, 1)].tick == 8);
    fresh(&s);
    s.track[0].div = 7;                                                /* 1/32T: 8 ticks: 4 hits would be 2 ticks, 2 is the floor */
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].rat = SEQ_RAT_MAKE(4, 0);
    run(&s, 8);
    assert(count_on(0, 0, 8) == 4);
    fresh(&s);
    s.track[0].div = 7;
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].rat = SEQ_RAT_MAKE(4, 0);
    s.track[0].pat.length = 1;
    run(&s, 8);
    assert(count_on(0, 0, 8) == 4);

    /* chord ratchets retrigger the whole chord */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_CHORD;
    seq_step_toggle_mode(&s.track[0].pat, SEQ_MODE_CHORD, 0, 60);
    s.track[0].pat.steps[0].rat = SEQ_RAT_MAKE(2, 0);
    run(&s, 24);
    assert(count_on(0, 0, 24) == 6);                                   /* a major triad, twice */

    /* an arp ignores ratchets */
    fresh(&s);
    s.track[0].arp.on = 1;
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].rat = SEQ_RAT_MAKE(4, 0);
    run(&s, 24);
    assert(count_on(0, 0, 24) < 4);

    /* muting stops a ratchet in progress */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].rat = SEQ_RAT_MAKE(4, 0);
    run(&s, 2);
    s.track[0].muted = true;
    run(&s, 22);
    assert(count_on(0, 0, 24) == 1);

    /* ---- parameter locks ---- */
    fresh(&s);
    s.track[1].lock_cc = 20;
    s.track[1].pat.steps[2].lock = 100;                                /* an empty step still sends it */
    seq_step_toggle(&s.track[1].pat, 4, 64);
    s.track[1].pat.steps[4].lock = 7;
    run(&s, 24 * 6);
    assert(ncc == 2);
    assert(ccs[0].tick == 48 && ccs[0].track == 1 && ccs[0].cc == 20 && ccs[0].val == 100);
    assert(ccs[1].tick == 96 && ccs[1].val == 7);
    assert(count_on(1, 0, 24 * 6) == 1);
    assert(s.track[1].lock_val == 7);

    /* CV modulation values */
    fresh(&s);
    s.track[0].cv_mode = SEQ_CV_LOCK;
    assert(seq_cv_mod(&s, 0) == 0);
    s.track[0].pat.steps[0].lock = 127;
    run(&s, 1);
    assert(seq_cv_mod(&s, 0) == 1000);
    s.track[0].pat.steps[0].lock = 0;
    s.track[0].lock_val = 0;
    assert(seq_cv_mod(&s, 0) == 0);
    s.track[0].cv_mode = SEQ_CV_LFO;
    assert(seq_cv_mod(&s, 0) == 0);                                    /* LFO off */
    s.track[0].lfo.on = 1;
    s.track[0].lfo.depth = 100;
    int lo = 2000, hi = -1;
    for (int i = 0; i < 400; i++) {
        run(&s, 1);
        int v = seq_cv_mod(&s, 0);
        assert(v >= 0 && v <= 1000);
        lo = v < lo ? v : lo;
        hi = v > hi ? v : hi;
    }
    assert(lo < 100 && hi > 900);
    s.track[0].cv_mode = SEQ_CV_PITCH;
    assert(seq_cv_mod(&s, 0) == 0);

    /* ---- humanize ---- */
    fresh(&s);
    for (int i = 0; i < 16; i++) { seq_step_toggle(&s.track[0].pat, i, 60); }
    run(&s, 24 * 32);
    for (int i = 0; i < nev; i++) {
        if (ev[i].on) { assert(ev[i].tick % 24 == 0 && ev[i].vel == 100); }
    }
    fresh(&s);
    s.track[0].hum_time = 100;
    s.track[0].hum_vel = 100;
    for (int i = 0; i < 16; i++) { seq_step_toggle(&s.track[0].pat, i, 60); }
    run(&s, 24 * 64);
    int late = 0, vmin = 200, vmax = 0;
    for (int i = 0; i < nev; i++) {
        if (ev[i].on) {
            int d = ev[i].tick % 24;
            assert(d <= 8);
            late += d > 0;
            vmin = ev[i].vel < vmin ? ev[i].vel : vmin;
            vmax = ev[i].vel > vmax ? ev[i].vel : vmax;
            assert(ev[i].vel >= 70 && ev[i].vel <= 127);
        }
    }
    assert(late > 20 && vmin < 90 && vmax > 110);
    assert(count_on(0, 0, 24 * 64) == 64);                             /* nothing lost or doubled */

    /* ---- a track's own swing ---- */
    fresh(&s);
    s.track[0].swing = 75;                                             /* the global swing stays 50 */
    for (int i = 0; i < 4; i++) { seq_step_toggle(&s.track[0].pat, i, 60); seq_step_toggle(&s.track[1].pat, i, 60); }
    run(&s, 24 * 4);
    assert(ev[nth_on(0, 1)].tick == 24 + 12);
    assert(ev[nth_on(1, 1)].tick == 24);
    fresh(&s);
    s.swing = 60;                                                      /* 0 = follow the global */
    seq_step_toggle(&s.track[0].pat, 1, 60);
    run(&s, 48);
    assert(ev[nth_on(0, 0)].tick == 24 + 4);

    /* ---- song: transpose, jump, once ---- */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[1].mode = SEQ_MODE_MULTI;
    seq_step_toggle(&s.track[1].pat, 0, 0);                            /* lane 0 = kick 36 */
    s.song.on = 1;
    s.song.len = 2;
    s.song.e[0] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, 5, 0};
    s.song.e[1] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, -12, 0};
    run(&s, 384 * 2);
    int first = nth_on(0, 0), sec = -1;
    for (int i = 0; i < nev; i++) {
        if (ev[i].on && ev[i].track == 0 && ev[i].tick >= 384) { sec = i; break; }
    }
    assert(ev[first].note == 65 && ev[sec].note == 48);
    for (int i = 0; i < nev; i++) {
        if (ev[i].on && ev[i].track == 1) { assert(ev[i].note == 36); }   /* drums keep their notes */
    }
    /* notes pushed out of range are dropped, not wrapped */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 125);
    s.song.on = 1; s.song.len = 1;
    s.song.e[0] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, 12, 0};
    run(&s, 100);
    assert(count_on(0, 0, 100) == 0);

    /* jump: A B C, B jumps back to section 1 -> A B A B ... */
    fresh(&s);
    s.song.on = 1; s.song.len = 3;
    for (int i = 0; i < 3; i++) { s.song.e[i] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, 0, 0}; }
    s.song.e[1].jump = 1;
    int seen[8];
    for (int bar = 0; bar < 6; bar++) {
        run(&s, bar == 0 ? 1 : 384);
        seen[bar] = s.song_pos;
    }
    assert(seen[0] == 0 && seen[1] == 1 && seen[2] == 0 && seen[3] == 1 && seen[4] == 0 && seen[5] == 1);
    /* a jump to itself holds the section */
    fresh(&s);
    s.song.on = 1; s.song.len = 2;
    s.song.e[0] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, 0, 0};
    s.song.e[1] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, 0, 2};
    for (int bar = 0; bar < 6; bar++) {
        run(&s, bar == 0 ? 1 : 384);
        assert(s.song_pos == (bar == 0 ? 0 : 1));
    }
    /* a jump past the end is ignored */
    fresh(&s);
    s.song.on = 1; s.song.len = 2;
    s.song.e[0] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, 0, 9};
    run(&s, 1); run(&s, 384);
    assert(s.song_pos == 1);

    /* once: the song ends after its last section instead of looping */
    fresh(&s);
    s.song.on = 1; s.song.len = 2; s.song.once = 1;
    s.song.e[0] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, 0, 0};
    s.song.e[1] = (seq_song_entry_t){0, 2, SEQ_SONG_ALL, 0, 0};
    run(&s, 384 * 3);
    assert(!s.song_end);
    run(&s, 384 + 1);
    assert(s.song_end && s.song_pos == 1);
    seq_reset(&s);
    assert(!s.song_end);
    /* looping song: no end flag */
    fresh(&s);
    s.song.on = 1; s.song.len = 1;
    s.song.e[0] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, 0, 0};
    run(&s, 384 * 5);
    assert(!s.song_end);

    /* ---- matrix NOTE cell ratchets ---- */
    fresh(&s);
    {
        seq_track_t *xt = &s.track[0];
        xt->mode = SEQ_MODE_MATRIX;
        memset(&xt->mx, 0, sizeof(xt->mx));
        for (int k = 0; k < SEQ_MX; k++) { xt->mx.len[k] = 2; xt->mx.speed[k] = 3; }      /* x1: one event per 24 ticks */
        for (int i = 0; i < 2; i++) { xt->mx.cell[MX_INTERVAL][i] = 3; xt->mx.cell[MX_VELOCITY][i] = 6; xt->mx.cell[MX_GATE][i] = 4; xt->mx.cell[MX_PROB][i] = 7; }
        xt->mx.cell[MX_NOTE][0] = (uint8_t)(3 << 5);          /* 4X, flat */
        xt->mx.cell[MX_NOTE][1] = (uint8_t)(4 << 5);          /* 2X louder */
        assert(!strcmp(seq_mx_rat_name(3), "4X") && !strcmp(seq_mx_rat_name(7), "4X-"));
        assert(SEQ_MX_RAT(seq_mx_clean(MX_NOTE, (uint8_t)(5 << 5 | 2 << 3 | 4))) == 5 && SEQ_MX_RAT(seq_mx_clean(MX_VELOCITY, (uint8_t)(5 << 5)) ) == 0);
        run(&s, 48);
        assert(count_on(0, 0, 24) == 4 && count_on(0, 24, 48) == 2);
        int a0 = nth_on(0, 0), a1 = nth_on(0, 1), a3 = nth_on(0, 3), b0 = nth_on(0, 4), b1 = nth_on(0, 5);
        assert(ev[a0].tick == 0 && ev[a1].tick == 6 && ev[a3].tick == 18 && ev[a0].vel == ev[a1].vel);
        assert(ev[b0].tick == 24 && ev[b1].tick == 36 && ev[b1].vel > ev[b0].vel);      /* 2X louder */
        /* a cell that is too fast to split plays once */
        fresh(&s);
        xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX;
        memset(&xt->mx, 0, sizeof(xt->mx));
        for (int k = 0; k < SEQ_MX; k++) { xt->mx.len[k] = 1; xt->mx.speed[k] = 7; }      /* x4: 6 ticks, 4X would be 1.5 */
        xt->mx.cell[MX_NOTE][0] = (uint8_t)(3 << 5);
        xt->mx.cell[MX_PROB][0] = 7; xt->mx.cell[MX_GATE][0] = 2;
        run(&s, 12);
        assert(count_on(0, 0, 12) == 2);
    }

    /* ---- long gates: 1-96 ticks, then whole steps up to 128 ---- */
    {
        char tx[9];
        assert(seq_gate_ticks(24, 24) == 24 && seq_gate_ticks(96, 24) == 96 && seq_gate_ticks(97, 24) == 5 * 24);
        assert(seq_gate_ticks(SEQ_GATE_MAX, 24) == 128 * 24 && seq_gate_ticks(SEQ_GATE_MAX, 48) == 128 * 48);
        seq_gate_text(18, tx); assert(!strcmp(tx, "18"));
        seq_gate_text(97, tx); assert(!strcmp(tx, "5ST"));
        seq_gate_text(SEQ_GATE_MAX, tx); assert(!strcmp(tx, "128ST"));
        assert(seq_gate_step(94, 1, false) == 96 && seq_gate_step(96, 1, false) == 97 && seq_gate_step(97, -1, false) == 96);
        assert(seq_gate_step(SEQ_GATE_MAX, 5, false) == SEQ_GATE_MAX && seq_gate_step(1, -3, false) == 1);
        assert(seq_gate_step(100, 1, true) == 108 && seq_gate_step(100, -1, true) == 97 && seq_gate_step(10, 1, true) == 18);
        assert(seq_gate_from_ticks(40, 24) == 40 && seq_gate_from_ticks(24 * 16, 24) == 92 + 16 && seq_gate_from_ticks(24 * 500, 24) == SEQ_GATE_MAX);
        /* a 16-step note on a 16-step track holds until the loop, then retriggers */
        fresh(&s);
        seq_pattern_t *p = &s.track[0].pat;
        p->length = 16;
        seq_step_toggle(p, 0, 60);
        p->steps[0].gate = (uint8_t)(92 + 16);
        run(&s, 24 * 15 + 12);
        assert(count_on(0, 0, 24 * 15 + 12) == 1);
        for (int i = 0; i < nev; i++) assert(ev[i].on);                  /* no note-off yet: it is still sounding at step 15.5 */
        /* a 40-step note on a 16-step track is cut by the next loop's note, never left hanging */
        fresh(&s);
        p = &s.track[0].pat;
        p->length = 16;
        seq_step_toggle(p, 0, 60);
        p->steps[0].gate = (uint8_t)(92 + 40);
        run(&s, 24 * 16 + 2);
        assert(count_on(0, 0, 24 * 16 + 2) == 2);
        run(&s, 24 * 16 * 4);
        int ons = 0, offs = 0;
        for (int i = 0; i < nev; i++) { ons += ev[i].on; offs += !ev[i].on; }
        assert(ons - offs <= 1);
        /* a division of 1/8: steps are 48 ticks, so 5 steps = 240 ticks */
        fresh(&s);
        s.track[0].div = SEQ_DIV_DEFAULT;
        assert(seq_gate_ticks(97, seq_div_period(s.track[0].div)) == 5 * seq_div_period(SEQ_DIV_DEFAULT));
    }

    /* ---- patterns ---- */
    {
        static seq_bank_t bank;
        fresh(&s);
        seq_bank_clear(&bank);
        s.bank = &bank;
        seq_pattern_t *p = &s.track[0].pat;
        seq_step_toggle(p, 0, 60); seq_step_toggle(p, 4, 64); p->steps[4].lock = 33; p->steps[4].rat = SEQ_RAT_MAKE(3, 1);
        p->length = 32;
        s.track[3].mode = SEQ_MODE_POLY;
        seq_step_toggle(&s.track[3].pat, 2, 50); seq_step_toggle(&s.track[3].pat, 2, 54);
        s.track[5].mode = SEQ_MODE_MATRIX;
        s.track[5].mx.cell[MX_NOTE][3] = (uint8_t)(5 | 1 << 3 | 6 << 5);
        assert(s.pattern == 0 && seq_pattern_used(&s, 0) && !seq_pattern_used(&s, 1));
        /* to an empty pattern: fresh tracks; pattern 1 is still there */
        assert(seq_pattern_select(&s, 1) && s.pattern == 1 && !seq_pattern_used(&s, 1) && seq_pattern_used(&s, 0));
        assert(s.track[0].pat.length == 16 && s.track[0].pat.steps[0].note[0] == SEQ_NOTE_NONE);
        assert(s.track[5].mx.cell[MX_NOTE][3] != (uint8_t)(5 | 1 << 3 | 6 << 5));
        seq_step_toggle(&s.track[1].pat, 7, 70);
        /* and back: everything of pattern 0 as it was */
        assert(seq_pattern_select(&s, 0) && s.pattern == 0);
        p = &s.track[0].pat;
        assert(p->length == 32 && p->steps[0].note[0] == 60 && p->steps[4].note[0] == 64 && p->steps[4].lock == 33 && p->steps[4].rat == SEQ_RAT_MAKE(3, 1));
        assert(s.track[3].pat.steps[2].note[0] == 50 && s.track[3].pat.steps[2].note[1] == 54);
        assert(s.track[5].mx.cell[MX_NOTE][3] == (uint8_t)(5 | 1 << 3 | 6 << 5));
        assert(seq_pattern_select(&s, 1) && s.track[1].pat.steps[7].note[0] == 70);
        assert(seq_bank_valid(&bank));
        /* copy: 1 -> 5 (stored), then 0 -> the live one */
        assert(seq_pattern_copy(&s, 1, 5) && seq_pattern_used(&s, 5));
        assert(seq_pattern_copy(&s, 0, 1) && s.track[0].pat.steps[4].note[0] == 64 && s.track[1].pat.steps[7].note[0] == SEQ_NOTE_NONE);
        assert(seq_pattern_select(&s, 5) && s.track[1].pat.steps[7].note[0] == 70);
        assert(seq_pattern_wipe(&s, 0) && !seq_pattern_used(&s, 0));
        assert(seq_pattern_wipe(&s, 5) && !seq_pattern_used(&s, 5) && s.track[1].pat.steps[7].note[0] == SEQ_NOTE_NONE);
        assert(seq_pattern_select(&s, 1) && s.track[0].pat.steps[4].note[0] == 64 && seq_bank_valid(&bank));
        /* a pool that is too full refuses the switch and changes nothing */
        bank.used = SEQ_BANK_POOL - 10;
        bank.off[9] = 0; bank.len[9] = 0;
        uint8_t keep = s.track[0].pat.steps[4].note[0];
        assert(!seq_pattern_select(&s, 9) && s.pattern == 1 && s.track[0].pat.steps[4].note[0] == keep);
        assert(!seq_pattern_select(&s, 16) && !seq_pattern_select(&s, -1));
        s.bank = NULL;
        assert(!seq_pattern_select(&s, 2) && seq_pattern_select(&s, 1));
        /* the song picks the pattern of its sections */
        seq_bank_clear(&bank);
        s.bank = &bank;
        fresh(&s);
        s.bank = &bank;
        seq_step_toggle(&s.track[0].pat, 0, 60);
        s.song.on = 1; s.song.len = 3;
        s.song.e[0] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, 0, 0, 0};          /* keeps the pattern */
        s.song.e[1] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, 0, 0, 3};          /* pattern 3 (empty) */
        s.song.e[2] = (seq_song_entry_t){0, 1, SEQ_SONG_ALL, 0, 0, 1};          /* back to pattern 1 */
        run(&s, 384 * 1 + 2);
        assert(s.pattern == 2 && s.track[0].pat.steps[0].note[0] == SEQ_NOTE_NONE);
        run(&s, 384);
        assert(s.pattern == 0 && s.track[0].pat.steps[0].note[0] == 60 && s.pattern_gen >= 2);
    }

    printf("perf tests passed\n");
    return 0;
}

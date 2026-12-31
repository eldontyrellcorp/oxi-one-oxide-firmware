/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of the micro-timing: gcc -Wall -Isrc test/test_nudge.c src/seq.c -o test/test_nudge */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "seq.h"

typedef struct { int tick, track, note; } ev_t;
static ev_t ev[16384];
static int nev, now;

static void on(void *c, int t, uint8_t n, uint8_t v) { (void)c; (void)v; ev[nev++] = (ev_t){now, t, n}; }
static void off(void *c, int t, uint8_t n) { (void)c; (void)t; (void)n; }
static void run(seq_t *s, int ticks) { for (int i = 0; i < ticks; i++, now++) seq_tick(s); }
static void fresh(seq_t *s)
{
    nev = now = 0;
    seq_init(s, (seq_io_t){on, off, 0, 0, 0});
}
/* A track of 4 steps (one pass = 96 ticks): step i plays note 60 + i. */
static void line(seq_t *s, int t)
{
    s->track[t].pat.length = 4;
    for (int i = 0; i < 4; i++) { seq_step_toggle(&s->track[t].pat, i, (uint8_t)(60 + i)); s->track[t].pat.steps[i].gate = 6; }
}
static int tick_of(int track, int note, int nth)
{
    for (int i = 0; i < nev; i++) if (ev[i].track == track && ev[i].note == note && nth-- == 0) return ev[i].tick;
    return -1;
}

int main(void)
{
    seq_t s;
    seq_step_t st;
    char name[9];

    /* the list: 0, then 1 2 3 4 6 9 12 later and earlier; a click moves one along it */
    memset(&st, 0, sizeof(st));
    assert(seq_nudge_get(&st) == 0);
    seq_nudge_set(&st, 4);  assert(seq_nudge_get(&st) == 4 && (st.rat >> 4) == 4);
    seq_nudge_set(&st, -9); assert(seq_nudge_get(&st) == -9);
    seq_nudge_set(&st, 5);  assert(seq_nudge_get(&st) == 4 || seq_nudge_get(&st) == 6);     /* snaps to the list */
    seq_nudge_set(&st, 99); assert(seq_nudge_get(&st) == 12);
    seq_nudge_set(&st, -99); assert(seq_nudge_get(&st) == -12);
    assert(seq_nudge_step(0, 1) == 1 && seq_nudge_step(0, -1) == -1 && seq_nudge_step(4, 1) == 6 && seq_nudge_step(12, 1) == 12 && seq_nudge_step(-12, -1) == -12);
    assert(seq_nudge_step(1, -1) == 0 && seq_nudge_step(-1, 1) == 0 && seq_nudge_step(-4, -1) == -6);
    int v = 0;
    for (int i = 0; i < 30; i++) { int w = seq_nudge_step(v, -1); assert(w <= v); v = w; }
    assert(v == -12);
    for (int i = 0; i < 30; i++) { int w = seq_nudge_step(v, 1); assert(w >= v); v = w; }
    assert(v == 12);
    seq_nudge_name(0, name); assert(!strcmp(name, "OFF"));
    seq_nudge_name(4, name); assert(!strcmp(name, "+4"));
    seq_nudge_name(-12, name); assert(!strcmp(name, "-12"));
    st.rat = SEQ_RAT_MAKE(3, 2);                                        /* the ratchet bits are not touched */
    seq_nudge_set(&st, -3);
    assert(SEQ_RAT_HITS(&st) == 3 && SEQ_RAT_RAMP(&st) == 2 && seq_nudge_get(&st) == -3);
    assert(seq_rat_clean(0xF5) == 0x05 && seq_rat_clean(0xE5) == 0xE5);

    /* no nudge: the steps are on the grid, 24 ticks apart, the first on tick 0 */
    fresh(&s); line(&s, 0);
    run(&s, 192);
    for (int i = 0; i < 4; i++) assert(tick_of(0, 60 + i, 0) == 24 * i && tick_of(0, 60 + i, 1) == 96 + 24 * i);
    assert(s.track[0].ppos >= 0 && s.track[0].ppos < 4);

    /* later and earlier, on every step but the first (nothing comes before the first step of a pass) */
    fresh(&s); line(&s, 0);
    seq_nudge_set(&s.track[0].pat.steps[1], 4);
    seq_nudge_set(&s.track[0].pat.steps[2], -6);
    seq_nudge_set(&s.track[0].pat.steps[3], -12);
    run(&s, 288);
    for (int pass = 0; pass < 3; pass++) {
        assert(tick_of(0, 60, pass) == 96 * pass);
        assert(tick_of(0, 61, pass) == 96 * pass + 24 + 4);
        assert(tick_of(0, 62, pass) == 96 * pass + 48 - 6);
        assert(tick_of(0, 63, pass) == 96 * pass + 72 - 12);
    }

    /* the first step of the loop can go early once it is looping (it is the step after the last one) */
    fresh(&s); line(&s, 0);
    seq_nudge_set(&s.track[0].pat.steps[0], -9);
    run(&s, 288);
    assert(tick_of(0, 60, 0) == 0 && tick_of(0, 60, 1) == 96 - 9 && tick_of(0, 60, 2) == 192 - 9);

    /* a late nudge of 12 (a half step) still plays, once, before the next step */
    fresh(&s); line(&s, 0);
    seq_nudge_set(&s.track[0].pat.steps[1], 12);
    run(&s, 192);
    assert(tick_of(0, 61, 0) == 36 && tick_of(0, 61, 1) == 96 + 36 && tick_of(0, 62, 0) == 48);
    int count = 0;
    for (int i = 0; i < nev; i++) count++;
    assert(count == 8);

    /* swing and micro-timing add up, and together stay within half a step */
    fresh(&s); line(&s, 0);
    s.swing = 58;                                                       /* (58 - 50) x 24 / 50 = 3 ticks on the odd steps */
    seq_nudge_set(&s.track[0].pat.steps[1], 3);
    run(&s, 96);
    assert(tick_of(0, 61, 0) == 24 + 3 + 3 && tick_of(0, 63, 0) == 72 + 3);
    fresh(&s); line(&s, 0);
    s.swing = 75;                                                       /* 12 ticks of swing */
    seq_nudge_set(&s.track[0].pat.steps[1], 12);
    run(&s, 96);
    assert(tick_of(0, 61, 0) == 36 && tick_of(0, 62, 0) == 48);        /* capped at half a step: not lost, not doubled */
    assert(tick_of(0, 61, 1) == -1);

    /* the playhead follows what sounds, not the step that was decided early */
    fresh(&s); line(&s, 0);
    run(&s, 14);
    assert(s.track[0].pos == 1 && s.track[0].ppos == 0);               /* step 1 is decided 12 ticks ahead */
    run(&s, 11);
    assert(s.track[0].ppos == 1);

    /* a pattern change on a bar starts its first step on the bar, once */
    fresh(&s); line(&s, 0);
    s.track[0].pat.steps[0].prob = 100;
    run(&s, 380);
    s.track[0].restart = true;
    int before = nev;
    run(&s, 8);
    int firsts = 0;
    for (int i = before; i < nev; i++) if (ev[i].note == 60) firsts++;
    assert(firsts <= 1);

    /* a track at double speed: the lead is half of its 12-tick step, early nudges are cut to fit */
    fresh(&s); line(&s, 0);
    for (int d = 0; d < SEQ_DIVS; d++) if (seq_div_period(d) == 12) s.track[0].div = (uint8_t)d;
    assert(seq_div_period(s.track[0].div) == 12);
    seq_nudge_set(&s.track[0].pat.steps[2], -12);
    run(&s, 96);
    int n = 0;
    for (int i = 0; i < nev; i++) if (ev[i].track == 0) n++;
    assert(n == 8 && tick_of(0, 62, 0) == 24 - 6 && tick_of(0, 62, 1) == 48 + 24 - 6);     /* 12 ticks a step, so a nudge reaches at most 6 early */

    puts("test_nudge: ok");
    return 0;
}

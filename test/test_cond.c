/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of the trig conditions: gcc -Wall -Isrc test/test_cond.c src/seq.c -o test/test_cond */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "seq.h"

typedef struct { int tick, track, note, on; } ev_t;
static ev_t ev[16384];
static int nev, now;

static void on(void *c, int t, uint8_t n, uint8_t v) { (void)c; (void)v; ev[nev++] = (ev_t){now, t, n, 1}; }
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
/* The ticks at which a note of a track started. */
static int ticks_of(int track, int note, int out[64])
{
    int n = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].track == track && ev[i].note == note && n < 64) out[n++] = ev[i].tick;
    return n;
}

int main(void)
{
    seq_t s;
    int tk[64], n;
    char name[9];

    /* the list the encoder walks: 22 percentages, 35 ratios, 10 conditions */
    assert(seq_cond_count() == 67);
    assert(seq_cond_value(0) == 1 && seq_cond_value(10) == 50 && seq_cond_value(21) == 100 && seq_cond_value(22) == 101 && seq_cond_value(66) == SEQ_COND_MAX);
    assert(seq_cond_index(50) == 10 && seq_cond_index(100) == 21 && seq_cond_index(5) == 2 && seq_cond_index(0) == 0 && seq_cond_index(120) == 22 + 19);
    assert(seq_cond_index(200) == 21);
    seq_cond_name(33, name);  assert(!strcmp(name, "33%"));
    seq_cond_name(101, name); assert(!strcmp(name, "1:2"));
    seq_cond_name(102, name); assert(!strcmp(name, "2:2"));
    seq_cond_name(103, name); assert(!strcmp(name, "1:3"));
    seq_cond_name(135, name); assert(!strcmp(name, "8:8"));
    seq_cond_name(136, name); assert(!strcmp(name, "1ST"));
    seq_cond_name(139, name); assert(!strcmp(name, "!LST"));
    seq_cond_name(145, name); assert(!strcmp(name, "!FILL"));
    for (int i = 0; i < seq_cond_count(); i++) assert(seq_cond_index(seq_cond_value(i)) == i);   /* every choice maps back to itself */

    /* A:B ratios: 1:2 plays on passes 0, 2, 4 (every 192 ticks), 2:2 on 1, 3, 5 */
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 101;
    run(&s, 96 * 6);
    n = ticks_of(0, 60, tk);
    assert(n == 3 && tk[0] == 0 && tk[1] == 192 && tk[2] == 384);
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 102;
    run(&s, 96 * 6);
    n = ticks_of(0, 60, tk);
    assert(n == 3 && tk[0] == 96 && tk[1] == 288 && tk[2] == 480);
    /* 1:3 and 3:3 */
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 103;
    run(&s, 96 * 7);
    n = ticks_of(0, 60, tk);
    assert(n == 3 && tk[0] == 0 && tk[1] == 288 && tk[2] == 576);
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 105;     /* 3:3 */
    run(&s, 96 * 7);
    n = ticks_of(0, 60, tk);
    assert(n == 2 && tk[0] == 192 && tk[1] == 480);
    /* 8:8: only on the 8th pass */
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 135;
    run(&s, 96 * 17);
    n = ticks_of(0, 60, tk);
    assert(n == 2 && tk[0] == 96 * 7 && tk[1] == 96 * 15);

    /* 1ST: only the first pass; !1ST: all the others */
    fresh(&s); line(&s, 0); s.track[0].pat.steps[1].prob = 136;
    run(&s, 96 * 4);
    n = ticks_of(0, 61, tk);
    assert(n == 1 && tk[0] == 24);
    fresh(&s); line(&s, 0); s.track[0].pat.steps[1].prob = 137;
    run(&s, 96 * 4);
    n = ticks_of(0, 61, tk);
    assert(n == 3 && tk[0] == 96 + 24);
    /* the first pass comes back after Stop and Play */
    fresh(&s); line(&s, 0); s.track[0].pat.steps[1].prob = 136;
    run(&s, 96 * 3);
    seq_reset(&s);
    nev = 0; now = 0;
    run(&s, 96 * 3);
    assert(ticks_of(0, 61, tk) == 1 && tk[0] == 24);

    /* PRE: the step after a 1:2 step plays only when that one did; !PRE the other way round */
    fresh(&s); line(&s, 0);
    s.track[0].pat.steps[0].prob = 101; s.track[0].pat.steps[1].prob = 140;
    run(&s, 96 * 6);
    n = ticks_of(0, 61, tk);
    assert(n == 3 && tk[0] == 24 && tk[1] == 192 + 24);
    fresh(&s); line(&s, 0);
    s.track[0].pat.steps[0].prob = 101; s.track[0].pat.steps[1].prob = 141;
    run(&s, 96 * 6);
    n = ticks_of(0, 61, tk);
    assert(n == 3 && tk[0] == 96 + 24 && tk[1] == 288 + 24);

    /* NEI: track 2 follows what track 1 just evaluated */
    fresh(&s); line(&s, 0); line(&s, 1);
    s.track[0].pat.steps[0].prob = 101; s.track[1].pat.steps[0].prob = 142;
    run(&s, 96 * 6);
    n = ticks_of(1, 60, tk);
    assert(n == 3 && tk[0] == 0 && tk[1] == 192);
    fresh(&s); line(&s, 0); line(&s, 1);
    s.track[0].pat.steps[0].prob = 101; s.track[1].pat.steps[0].prob = 143;
    run(&s, 96 * 6);
    n = ticks_of(1, 60, tk);
    assert(n == 3 && tk[0] == 96);
    /* track 1 has no neighbour: NEI never passes, !NEI always does */
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 142;
    run(&s, 96 * 3);
    assert(ticks_of(0, 60, tk) == 0);
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 143;
    run(&s, 96 * 3);
    assert(ticks_of(0, 60, tk) == 3);

    /* a rolled percentage counts as an evaluated condition: at 100 % nothing is recorded, at 1 % PRE mostly fails */
    fresh(&s); line(&s, 0);
    s.track[0].pat.steps[0].prob = 1; s.track[0].pat.steps[1].prob = 140;
    run(&s, 96 * 100);
    assert(ticks_of(0, 61, tk) == ticks_of(0, 60, tk));          /* the PRE step plays exactly when the 1 % step did */

    /* FILL / !FILL follow the Perform page's pad */
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 144; s.track[0].pat.steps[1].prob = 145;
    run(&s, 96 * 2);
    assert(ticks_of(0, 60, tk) == 0 && ticks_of(0, 61, tk) == 2);
    s.perf.fx2 = SEQ_PF2_FILL;
    assert(!seq_perf_neutral(&s));
    run(&s, 96 * 2);
    assert(ticks_of(0, 60, tk) == 2 && ticks_of(0, 61, tk) == 2);

    /* LST: with a pattern queued for the next bar, only the last pass before it passes (bar = 384 ticks, pass = 96) */
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 138;
    run(&s, 1);
    s.perf.queued = 3;
    run(&s, 96 * 4 - 1);
    n = ticks_of(0, 60, tk);
    assert(n == 1 && tk[0] == 288);
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 139;
    run(&s, 1);
    s.perf.queued = 3;
    run(&s, 96 * 4 - 1);
    n = ticks_of(0, 60, tk);
    assert(n == 3);
    /* and without any change coming, LST never passes and !LST always does */
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 138;
    run(&s, 96 * 8);
    assert(ticks_of(0, 60, tk) == 0);

    /* ALL ignores conditions, DENS 0 silences them, a condition is not changed by the modulation lanes' PROB */
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 135; s.perf.fx = SEQ_PF_ALL;
    run(&s, 96 * 3);
    assert(ticks_of(0, 60, tk) == 3);
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].prob = 137; s.perf.m_dens = 0;
    run(&s, 96 * 3);
    assert(ticks_of(0, 60, tk) == 0);

    /* a pass of a 2-step track counts its own length, and a 4-step track beside it keeps its own count */
    fresh(&s); line(&s, 0); line(&s, 1);
    s.track[1].pat.length = 2; s.track[1].pat.steps[0].prob = 101;
    run(&s, 48 * 6);
    n = ticks_of(1, 60, tk);
    assert(n == 3 && tk[0] == 0 && tk[1] == 96 && tk[2] == 192);

    /* ping-pong: a pass is 2n-2 steps (4 steps -> 6) */
    fresh(&s); line(&s, 0); s.track[0].pat.dir = SEQ_PINGPONG; s.track[0].pat.steps[0].prob = 136;
    run(&s, 24 * 14);
    assert(ticks_of(0, 60, tk) == 1);

    puts("test_cond: ok");
    return 0;
}

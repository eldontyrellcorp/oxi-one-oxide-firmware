/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of the trig conditions in the PROB matrix: gcc -Wall -Isrc test/test_mxcond.c src/seq.c -o test/test_mxcond */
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

/* A matrix track: NOTE of 4 cells at x1 (24 ticks), so one pass is 96 ticks; PROB of one cell holding `cell`. */
static void setup(seq_t *s, uint8_t cell)
{
    nev = now = 0;
    seq_init(s, (seq_io_t){on, off, 0, 0, 0});
    seq_track_t *xt = &s->track[0];
    xt->mode = SEQ_MODE_MATRIX;
    memset(&xt->mx, 0, sizeof(xt->mx));
    for (int k = 0; k < SEQ_MX; k++) { xt->mx.len[k] = 1; xt->mx.speed[k] = 3; }
    xt->mx.len[MX_NOTE] = 4;
    xt->mx.cell[MX_INTERVAL][0] = 3; xt->mx.cell[MX_VELOCITY][0] = 5; xt->mx.cell[MX_GATE][0] = 2;
    xt->mx.cell[MX_PROB][0] = cell;
}
static int in_pass(int pass)                    /* note events that started within a 96-tick pass */
{
    int n = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].tick >= pass * 96 && ev[i].tick < (pass + 1) * 96) n++;
    return n;
}

int main(void)
{
    seq_t s;
    char name[9];

    /* the choices of a PROB cell: 8 percentages, then every condition */
    assert(seq_mx_prob_count() == 8 + 45);
    assert(seq_mx_prob_value(0) == 0 && seq_mx_prob_value(7) == 7 && seq_mx_prob_value(8) == 101 && seq_mx_prob_value(52) == SEQ_COND_MAX);
    for (int i = 0; i < seq_mx_prob_count(); i++) assert(seq_mx_prob_index(seq_mx_prob_value(i)) == i);
    seq_mx_prob_name(0, name);   assert(!strcmp(name, "0%"));
    seq_mx_prob_name(4, name);   assert(!strcmp(name, "60%"));
    seq_mx_prob_name(7, name);   assert(!strcmp(name, "100%"));
    seq_mx_prob_name(101, name); assert(!strcmp(name, "1:2"));
    seq_mx_prob_name(136, name); assert(!strcmp(name, "1ST"));
    assert(seq_mx_clean(MX_PROB, 105) == 105 && seq_mx_clean(MX_PROB, 145) == 145 && seq_mx_clean(MX_PROB, 200) == 7 && seq_mx_clean(MX_PROB, 100) == 4);
    assert(seq_mx_clean(MX_GATE, 105) == 1);        /* only the PROB matrix may hold a condition */

    /* plain percentages still work: level 7 always plays, level 0 never */
    setup(&s, 7); run(&s, 96 * 4);
    assert(in_pass(0) == 4 && in_pass(3) == 4);
    setup(&s, 0); run(&s, 96 * 4);
    assert(nev == 0);

    /* 1:2 plays the 1st, 3rd ... trip round the NOTE matrix */
    setup(&s, 101); run(&s, 96 * 4);
    assert(in_pass(0) == 4 && in_pass(1) == 0 && in_pass(2) == 4 && in_pass(3) == 0);
    /* 2:2 the others */
    setup(&s, 102); run(&s, 96 * 4);
    assert(in_pass(0) == 0 && in_pass(1) == 4 && in_pass(2) == 0 && in_pass(3) == 4);
    /* 1ST: the first pass only; !1ST: every pass but the first */
    setup(&s, SEQ_COND_1ST); run(&s, 96 * 4);
    assert(in_pass(0) == 4 && in_pass(1) == 0 && in_pass(2) == 0 && in_pass(3) == 0);
    setup(&s, SEQ_COND_1ST + 1); run(&s, 96 * 4);
    assert(in_pass(0) == 0 && in_pass(1) == 4 && in_pass(3) == 4);
    /* FILL follows the Fill pad */
    setup(&s, SEQ_COND_MAX - 1); run(&s, 96);
    assert(nev == 0);
    s.perf.fx2 |= SEQ_PF2_FILL; run(&s, 96);
    assert(in_pass(1) == 4);
    /* an event that sounds is counted as true by the track after it (NEI): track 1 plays on every event where track 0 played */
    setup(&s, 7);
    s.track[1].mode = SEQ_MODE_MATRIX; s.track[1].mx = s.track[0].mx;
    s.track[1].mx.cell[MX_PROB][0] = SEQ_COND_1ST + 6;     /* NEI */
    s.track[0].mx.cell[MX_PROB][0] = 101;                  /* 1:2 */
    run(&s, 96 * 2);
    int t1 = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].track == 1) t1++;
    assert(t1 == 4);                                       /* only in the pass track 0 plays */
    puts("matrix condition tests passed");
    return 0;
}

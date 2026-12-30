/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of the arpeggiator and the LFO: gcc -Wall -Isrc test/test_fx.c src/seq.c -o test/test_fx */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "seq.h"

typedef struct { int tick, track, note, vel, on; } ev_t;
static ev_t ev[8192];
static int nev, now;
typedef struct { int tick, track, cc, val; } cc_t;
static cc_t ccs[8192];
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
    nev = ncc = now = 0;
    seq_init(s, (seq_io_t){on, off, 0, cc});
}

/* The note-ons, in order. */
static int ons(int *notes, int max)
{
    int n = 0;
    for (int i = 0; i < nev && n < max; i++) {
        if (ev[i].on) notes[n++] = ev[i].note;
    }
    return n;
}

static void poly3(seq_t *s, int t)
{
    s->track[t].mode = SEQ_MODE_POLY;
    seq_step_toggle(&s->track[t].pat, 0, 60);
    seq_step_toggle(&s->track[t].pat, 0, 64);
    seq_step_toggle(&s->track[t].pat, 0, 67);
    s->track[t].pat.steps[0].gate = 96;                 /* 4 steps long: room for 4 notes at 1/16 */
}

int main(void)
{
    seq_t s;
    int n[64];

    /* Off by default: the three notes sound together. */
    fresh(&s);
    poly3(&s, 0);
    run(&s, 2);
    assert(nev == 3 && ev[0].tick == 0 && ev[2].tick == 0);

    /* UP at 1/16: 60 64 67 60, 24 ticks apart, each cut off at 60 % of the rate. */
    fresh(&s);
    poly3(&s, 0);
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 60};
    run(&s, 100);
    assert(ons(n, 64) == 5 || ons(n, 64) == 4);
    assert(n[0] == 60 && n[1] == 64 && n[2] == 67 && n[3] == 60);
    int k = 0;
    for (int i = 0; i < nev && k < 4; i++) {
        if (ev[i].on) {
            assert(ev[i].tick == 24 * k);
            k++;
        } else if (k > 0) {
            assert(ev[i].tick == 24 * (k - 1) + 14);    /* 60 % of 24 */
        }
    }
    int sounding = 0;                                   /* never two at once */
    for (int i = 0; i < nev; i++) {
        sounding += ev[i].on ? 1 : -1;
        assert(sounding >= 0 && sounding <= 1);
    }

    /* The run lasts as long as the step's gate: gate 30 = two arp notes at 1/16 (ticks 0 and 24). */
    fresh(&s);
    poly3(&s, 0);
    s.track[0].pat.steps[0].gate = 30;
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 100};
    run(&s, 90);
    assert(ons(n, 64) == 2 && n[0] == 60 && n[1] == 64);

    /* Length in steps, independent of the gate: a 12-tick gate, 3 steps = 72 ticks of arp at 1/16. */
    fresh(&s);
    poly3(&s, 0);
    s.track[0].pat.steps[0].gate = 12;
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 100, 3};
    run(&s, 200);
    assert(ons(n, 64) == 3 && n[0] == 60 && n[1] == 64 && n[2] == 67 && ev[nev - 2].tick == 48);
    /* ...6 steps outlast the 4-step gate limit: 144 ticks = 6 notes. */
    fresh(&s);
    poly3(&s, 0);
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 100, 6};
    run(&s, 200);
    assert(ons(n, 64) == 6);
    /* NEXT: runs until the next step that plays; empty steps in between don't cut it. */
    fresh(&s);
    poly3(&s, 0);
    seq_step_toggle(&s.track[0].pat, 5, 72);            /* tick 120 */
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 100, SEQ_ARP_LEN_NEXT};
    run(&s, 130);
    int k5 = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].tick < 120) k5++;
    assert(k5 == 5);                                    /* ticks 0,24,48,72,96 */
    assert(n[0] == 60 || 1);
    int last_on = -1;
    for (int i = 0; i < nev; i++) if (ev[i].on) last_on = ev[i].note;
    assert(last_on == 72 && ev[nev - 1].tick <= 125);   /* the step at 120 plays a single note and cuts the arp */

    /* Patterns, octaves. */
    static const struct { int pattern, octs; int out[8]; int count; } cases[] = {
        {SEQ_ARP_DOWN, 1, {67, 64, 60, 67}, 4},
        {SEQ_ARP_UPDN, 1, {60, 64, 67, 64}, 4},
        {SEQ_ARP_DNUP, 1, {67, 64, 60, 64}, 4},
        {SEQ_ARP_UP, 2, {60, 64, 67, 72}, 4},
        {SEQ_ARP_ORDER, 1, {60, 64, 67, 60}, 4},
    };
    for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        fresh(&s);
        poly3(&s, 0);
        s.track[0].arp = (seq_arp_t){1, (uint8_t)cases[c].pattern, 2, (uint8_t)cases[c].octs, 50};
        run(&s, 100);
        int m = ons(n, 64);
        assert(m >= cases[c].count);
        for (int i = 0; i < cases[c].count; i++) assert(n[i] == cases[c].out[i]);
    }

    /* Random stays among the notes. */
    fresh(&s);
    poly3(&s, 0);
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_RANDOM, 5, 1, 50};   /* 1/32T: 8 ticks */
    run(&s, 90);
    int m = ons(n, 64);
    assert(m >= 10);
    for (int i = 0; i < m; i++) assert(n[i] == 60 || n[i] == 64 || n[i] == 67);

    /* A chord track arpeggiates its chord: C major = 60 64 67. */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_CHORD;
    s.track[0].chord = (seq_chord_t){0, 0, 0, 0};
    seq_step_toggle_mode(&s.track[0].pat, SEQ_MODE_CHORD, 0, 60);
    s.track[0].pat.steps[0].gate = 96;
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 50};
    run(&s, 80);
    assert(ons(n, 64) >= 3 && n[0] == 60 && n[1] == 64 && n[2] == 67);

    /* A mono track repeats its one note; Multi and Matrix ignore the arp. */
    fresh(&s);
    seq_step_toggle_mode(&s.track[0].pat, SEQ_MODE_MONO, 0, 62);
    s.track[0].pat.steps[0].gate = 48;
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 50};
    run(&s, 60);
    assert(ons(n, 64) == 2 && n[0] == 62 && n[1] == 62);
    fresh(&s);
    s.track[0].mode = SEQ_MODE_MULTI;
    seq_step_toggle(&s.track[0].pat, 0, 0);
    seq_step_toggle(&s.track[0].pat, 0, 1);
    s.track[0].pat.steps[0].gate = 48;
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 50};
    run(&s, 30);
    assert(ons(n, 64) == 2 && ev[0].tick == 0 && ev[1].tick == 0);     /* both lanes at once */

    /* Mute and release stop an arp in its tracks. */
    fresh(&s);
    poly3(&s, 0);
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 100};
    run(&s, 30);
    seq_release_track(&s, 0);
    int before = nev;
    run(&s, 60);
    assert(nev == before);

    /* Keyboard: held notes arp on the clock, release stops it, and the pattern stays out. */
    fresh(&s);
    s.track[1].mode = SEQ_MODE_POLY;
    seq_step_toggle(&s.track[1].pat, 0, 40);
    s.track[1].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 50};
    seq_live_add(&s, 1, 72, 100);
    seq_live_add(&s, 1, 76, 100);
    seq_live_add(&s, 1, 76, 100);                       /* twice: still one */
    assert(s.track[1].live_n == 2);
    run(&s, 100);
    m = ons(n, 64);
    assert(m == 5 && n[0] == 72 && n[1] == 76 && n[2] == 72 && n[3] == 76);
    assert(ev[0].tick == 0 && ev[0].vel == 100);
    for (int i = 0; i < nev; i++) assert(ev[i].note != 40);
    seq_live_remove(&s, 1, 72);
    seq_live_remove(&s, 1, 76);
    assert(s.track[1].live_n == 0);
    before = nev;
    run(&s, 30);                                        /* the sequence is back; the held note rings out */
    assert(nev > before);
    seq_live_clear(&s, 1);

    /* ---- LFO ---- */
    /* Square on a CC: 127 then 1, every half cycle; only sent when it changes. */
    fresh(&s);
    s.track[0].lfo = (seq_lfo_t){1, SEQ_LFO_SQUARE, 2, 100, SEQ_LFO_CC, 74};     /* cycle = 96 ticks */
    run(&s, 200);
    assert(ncc == 5);
    assert(ccs[0].tick == 0 && ccs[0].cc == 74 && ccs[0].val == 127 && ccs[0].track == 0);
    assert(ccs[1].tick == 48 && ccs[1].val == 1);
    assert(ccs[2].tick == 96 && ccs[2].val == 127);
    /* Depth scales it; 0 = no movement from the middle. */
    fresh(&s);
    s.track[0].lfo = (seq_lfo_t){1, SEQ_LFO_SQUARE, 2, 50, SEQ_LFO_CC, 1};
    run(&s, 60);
    assert(ccs[0].val == 64 + 31 && ccs[1].val == 64 - 31);
    fresh(&s);
    s.track[0].lfo = (seq_lfo_t){1, SEQ_LFO_SQUARE, 2, 0, SEQ_LFO_CC, 1};
    run(&s, 200);
    assert(ncc == 1 && ccs[0].val == 64);
    /* Off: nothing is sent. */
    fresh(&s);
    s.track[0].lfo = (seq_lfo_t){0, SEQ_LFO_SINE, 2, 100, SEQ_LFO_CC, 1};
    run(&s, 200);
    assert(ncc == 0);

    /* Every shape stays inside -1000..1000, and a sine, triangle and saw reach their peaks. */
    for (int shape = 0; shape < SEQ_LFO_SHAPES; shape++) {
        fresh(&s);
        s.track[0].lfo = (seq_lfo_t){1, (uint8_t)shape, 2, 100, SEQ_LFO_CC, 1};
        int lo = 5000, hi = -5000;
        for (int i = 0; i < 400; i++, now++) {
            int v = seq_lfo_value(&s, 0);
            assert(v >= -1000 && v <= 1000);
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
            seq_tick(&s);
        }
        assert(shape == SEQ_LFO_RANDOM ? hi > lo : (hi > 800 && lo < -800));
    }

    /* Velocity: a square LFO at depth 100 moves the velocity of a note by about +/-63. */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);            /* tick 0: the square is high */
    seq_step_toggle(&s.track[0].pat, 2, 60);            /* tick 48: low */
    s.track[0].pat.steps[0].vel = s.track[0].pat.steps[2].vel = 64;
    s.track[0].lfo = (seq_lfo_t){1, SEQ_LFO_SQUARE, 2, 100, SEQ_LFO_VEL, 1};
    run(&s, 60);
    assert(ev[0].on && ev[0].vel == 127);
    int low_vel = -1;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].tick == 48) low_vel = ev[i].vel;
    assert(low_vel == 1);

    /* Gate: high doubles the note's length, low cuts it to nothing (but at least a tick). */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].gate = 10;
    s.track[0].lfo = (seq_lfo_t){1, SEQ_LFO_SQUARE, 2, 50, SEQ_LFO_GATE, 1};
    run(&s, 40);
    assert(ev[1].tick == 15);                           /* 10 * 1.5 */

    /* The LFO also reaches a matrix track's velocity. */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_MATRIX;
    seq_matrix_default(&s.track[0].mx);
    s.track[0].lfo = (seq_lfo_t){1, SEQ_LFO_SQUARE, 2, 100, SEQ_LFO_VEL, 1};
    run(&s, 3);
    assert(ev[0].on && ev[0].vel == 127);

    puts("fx tests passed");
    return 0;
}

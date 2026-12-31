/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of clock division, the song, stochastic ranges, record helpers and the new LFO targets. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "seq.h"

typedef struct { int tick, track, note, vel, on; } ev_t;
static ev_t ev[16384];
static int nev, now;

static void on(void *c, int t, uint8_t n, uint8_t v) { (void)c; ev[nev++] = (ev_t){now, t, n, v, 1}; }
static void off(void *c, int t, uint8_t n) { (void)c; ev[nev++] = (ev_t){now, t, n, 0, 0}; }

static void run(seq_t *s, int ticks)
{
    for (int i = 0; i < ticks; i++, now++) {
        seq_tick(s);
    }
}

static void fresh(seq_t *s)
{
    nev = now = 0;
    seq_init(s, (seq_io_t){on, off, 0, 0});
}

/* The tick of the n-th note-on of a track (-1 if there is none). */
static int on_tick(int track, int nth)
{
    for (int i = 0; i < nev; i++) {
        if (ev[i].on && ev[i].track == track && nth-- == 0) {
            return ev[i].tick;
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

    /* ---- clock division ---- */
    assert(seq_div_period(SEQ_DIV_DEFAULT) == 24 && !strcmp(seq_div_name(SEQ_DIV_DEFAULT), "1/16"));
    static const struct { int div, period; } divs[SEQ_DIVS] = {
        {0, 192}, {1, 96}, {2, 48}, {3, 32}, {4, 24}, {5, 16}, {6, 12}, {7, 8}};
    for (int i = 0; i < SEQ_DIVS; i++) {
        fresh(&s);
        s.track[0].div = (uint8_t)divs[i].div;
        seq_step_toggle(&s.track[0].pat, 0, 60);
        seq_step_toggle(&s.track[0].pat, 1, 62);
        run(&s, 2 * divs[i].period + 2);
        assert(on_tick(0, 0) == 0 && on_tick(0, 1) == divs[i].period);
    }
    /* Two tracks, two speeds, one clock: the fast one plays twice for each of the slow one. */
    fresh(&s);
    s.track[0].div = 3 - 1;                                 /* 1/8 */
    for (int i = 0; i < 16; i++) { seq_step_toggle(&s.track[0].pat, i, 60); seq_step_toggle(&s.track[1].pat, i, 64); }
    run(&s, 384);
    assert(count_on(1, 0, 384) == 16 && count_on(0, 0, 384) == 8);
    /* Swing follows the track's own step: 1/8 steps, 66 %: odd steps (48 ticks) are late by 15. */
    fresh(&s);
    s.swing = 66;
    s.track[0].div = 2;
    seq_step_toggle(&s.track[0].pat, 1, 60);
    run(&s, 100);
    assert(on_tick(0, 0) == 48 + 16 * 48 / 50 - 0 && on_tick(0, 0) == 63);
    /* A pattern that is 16 steps of 1/2 notes takes 16 * 192 ticks to come round. */
    fresh(&s);
    s.track[0].div = 0;
    seq_step_toggle(&s.track[0].pat, 0, 60);
    run(&s, 16 * 192 + 1);
    assert(count_on(0, 0, 100000) == 2 && on_tick(0, 1) == 16 * 192);
    /* The arp's length counts the track's steps. */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_POLY;
    s.track[0].div = 2;                                     /* 48 ticks a step */
    seq_step_toggle(&s.track[0].pat, 0, 60);
    seq_step_toggle(&s.track[0].pat, 0, 64);
    s.track[0].pat.steps[0].gate = 1;
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 100, 2, };
    run(&s, 90);                                            /* 2 steps = 96 ticks of 1/16 arp: 4 notes, 3 seen by tick 90 */
    assert(count_on(0, 0, 90) == 4);

    /* ---- song ---- */
    fresh(&s);
    for (int t = 0; t < 2; t++) {
        s.track[t].pat.length = 32;
        seq_step_toggle(&s.track[t].pat, 0, (uint8_t)(60 + t));
        seq_step_toggle(&s.track[t].pat, 16, (uint8_t)(70 + t));
    }
    s.song.len = 2;
    s.song.e[0] = (seq_song_entry_t){0x02, 1, 0};           /* page 1, track 2 muted, 1 bar */
    s.song.e[1] = (seq_song_entry_t){0x00, 1, 1};           /* page 2, nothing muted */
    run(&s, 400);
    assert(s.song.on == 0 && count_on(1, 0, 400) > 0);      /* song off: everything plays as before */
    fresh(&s);
    s.song.on = 1;
    for (int t = 0; t < 2; t++) {
        s.track[t].pat.length = 32;
        seq_step_toggle(&s.track[t].pat, 0, (uint8_t)(60 + t));
        seq_step_toggle(&s.track[t].pat, 16, (uint8_t)(70 + t));
    }
    s.song.len = 2;
    s.song.e[0] = (seq_song_entry_t){0x02, 1, 0};
    s.song.e[1] = (seq_song_entry_t){0x00, 1, 1};
    run(&s, 384 * 3);
    assert(s.song_pos == 0 && s.song_left == 0);            /* the third bar is the first section again */
    assert(on_tick(0, 0) == 0 && ev[0].note == 60);         /* bar 1: page 1 of track 1 */
    assert(on_tick(1, 0) == 384 && count_on(1, 0, 384) == 0);   /* track 2 was muted, and plays from bar 2 */
    int p2 = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].tick == 384) p2 += ev[i].note == 70 || ev[i].note == 71;
    assert(p2 == 2);                                        /* bar 2: both tracks play page 2 */
    for (int i = 0; i < nev; i++) assert(!(ev[i].on && ev[i].tick >= 384 && ev[i].tick < 768 && (ev[i].note == 60 || ev[i].note == 61)));
    assert(count_on(1, 768, 1152) == 0 && count_on(0, 768, 1152) > 0);   /* loops: muted again, restarts on page 1 */
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].tick == 768 && ev[i].track == 0) assert(ev[i].note == 60);
    assert(s.track[1].muted);                               /* the mute flag follows the section */
    /* Restart from the top: the first bar again. */
    seq_song_restart(&s);
    assert(s.song_pos == -1 && s.song_left == 0);
    /* Bars: a section of 3 bars lasts 3 bars. */
    fresh(&s);
    s.song.on = 1; s.song.len = 2;
    s.song.e[0] = (seq_song_entry_t){0x00, 3, SEQ_SONG_ALL};
    s.song.e[1] = (seq_song_entry_t){0x01, 1, SEQ_SONG_ALL};
    seq_step_toggle(&s.track[0].pat, 0, 60);
    run(&s, 384 * 3 + 1);
    assert(s.song_pos == 1 && s.track[0].muted);
    run(&s, 384);
    assert(s.song_pos == 0 && !s.track[0].muted);
    /* A page the track doesn't have leaves it playing its own pattern. */
    fresh(&s);
    s.song.on = 1; s.song.len = 1;
    s.song.e[0] = (seq_song_entry_t){0x00, 1, 3};
    seq_step_toggle(&s.track[0].pat, 5, 60);
    run(&s, 384);
    assert(count_on(0, 0, 384) == 1);
    /* Window with a reverse pattern: it plays its page backwards. */
    fresh(&s);
    s.song.on = 1; s.song.len = 1;
    s.song.e[0] = (seq_song_entry_t){0x00, 4, 1};
    s.track[0].pat.length = 32;
    s.track[0].pat.dir = SEQ_REV;
    seq_step_toggle(&s.track[0].pat, 16, 60);
    seq_step_toggle(&s.track[0].pat, 31, 61);
    run(&s, 400);
    assert(ev[0].note == 61 && on_tick(0, 1) == 15 * 24);
    /* A pingpong pattern stays inside its page. */
    fresh(&s);
    s.song.on = 1; s.song.len = 1;
    s.song.e[0] = (seq_song_entry_t){0x00, 8, 1};
    s.track[0].pat.length = 48;
    s.track[0].pat.dir = SEQ_PINGPONG;
    for (int i = 0; i < 48; i++) seq_step_toggle(&s.track[0].pat, i, (uint8_t)(30 + i));
    run(&s, 24 * 40);
    for (int i = 0; i < nev; i++) assert(!ev[i].on || (ev[i].note >= 30 + 16 && ev[i].note <= 30 + 31));

    /* ---- stochastic velocity and gate ranges ---- */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_STOCH;
    s.track[0].stoch = (seq_stoch_t){100, 48, 72, SEQ_W_FLAT, 0};
    s.scale_mask = 0xFFF;
    s.track[0].svel_lo = 30; s.track[0].svel_hi = 40;
    s.track[0].sgate_lo = 5; s.track[0].sgate_hi = 7;
    seq_stoch_fill(&s, 0);
    int seen_v[128] = {0};
    for (int i = 0; i < 16; i++) {
        const seq_step_t *st = &s.track[0].pat.steps[i];
        assert(st->vel >= 30 && st->vel <= 40 && st->gate >= 5 && st->gate <= 7);
        seen_v[st->vel] = 1;
    }
    int distinct = 0;
    for (int v = 30; v <= 40; v++) distinct += seen_v[v];
    assert(distinct >= 3);
    s.track[0].svel_lo = 90; s.track[0].svel_hi = 60;       /* either order */
    seq_stoch_fill(&s, 0);
    for (int i = 0; i < 16; i++) assert(s.track[0].pat.steps[i].vel >= 60 && s.track[0].pat.steps[i].vel <= 90);
    s.track[0].svel_hi = 0; s.track[0].sgate_hi = 0;        /* off: the main screen's values */
    s.track[0].pat.def_vel = 77; s.track[0].pat.def_gate = 9;
    for (int i = 0; i < 16; i++) seq_step_toggle(&s.track[0].pat, i, 0);
    seq_pattern_clear(&s.track[0].pat); s.track[0].pat.length = 16; s.track[0].pat.def_vel = 77; s.track[0].pat.def_gate = 9;
    seq_stoch_fill(&s, 0);
    for (int i = 0; i < 16; i++) if (!seq_step_empty(&s.track[0].pat.steps[i])) assert(s.track[0].pat.steps[i].vel == 77 && s.track[0].pat.steps[i].gate == 9);

    /* ---- record helper ---- */
    fresh(&s);
    seq_pattern_t *p = &s.track[0].pat;
    assert(seq_step_put(p, SEQ_MODE_MONO, 3, 60) == 1 && p->steps[3].note[0] == 60);
    assert(seq_step_put(p, SEQ_MODE_MONO, 3, 60) == 0 && p->steps[3].note[0] == 60);     /* again: not cleared */
    assert(seq_step_put(p, SEQ_MODE_MONO, 3, 62) == 1 && p->steps[3].note[0] == 62 && p->steps[3].note[1] == SEQ_NOTE_NONE);
    assert(seq_step_put(p, SEQ_MODE_POLY, 4, 60) == 1 && seq_step_put(p, SEQ_MODE_POLY, 4, 60) == 0);
    for (int n = 61; n < 68; n++) assert(seq_step_put(p, SEQ_MODE_POLY, 4, (uint8_t)n) == 1);
    assert(seq_step_put(p, SEQ_MODE_POLY, 4, 70) == 0);                                  /* full */
    assert(seq_step_put(p, SEQ_MODE_POLY, 99, 70) == 0 && seq_step_put(p, SEQ_MODE_POLY, -1, 70) == 0);
    assert(p->steps[3].vel == p->def_vel && p->steps[3].gate == p->def_gate && p->steps[3].prob == 100);

    /* ---- LFO on a chord's strum ---- */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_CHORD;
    seq_step_toggle_mode(&s.track[0].pat, SEQ_MODE_CHORD, 0, 60);
    seq_step_toggle_mode(&s.track[0].pat, SEQ_MODE_CHORD, 5, 60);     /* tick 120: the square is low */
    s.track[0].lfo = (seq_lfo_t){1, SEQ_LFO_SQUARE, 3, 100, SEQ_LFO_STRUM, 1};      /* a 192-tick cycle */
    run(&s, 200);
    int first[4], k = 0;
    for (int i = 0; i < nev && k < 3; i++) if (ev[i].on) first[k++] = ev[i].tick;
    assert(first[0] == 0 && first[1] == 12 && first[2] == 24);       /* high half: a 12-tick strum */
    k = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].tick >= 120) k++;
    assert(k == 3);
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].tick >= 120) assert(ev[i].tick == 120);  /* low half: all at once */

    /* ---- LFO on the arp's rate ---- */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_POLY;
    seq_step_toggle(&s.track[0].pat, 0, 60);
    seq_step_toggle(&s.track[0].pat, 0, 64);
    s.track[0].pat.steps[0].gate = 96;
    s.track[0].arp = (seq_arp_t){1, SEQ_ARP_UP, 2, 1, 100, 4};
    s.track[0].lfo = (seq_lfo_t){1, SEQ_LFO_SQUARE, 2, 100, SEQ_LFO_ARP, 1};         /* 96-tick cycle */
    run(&s, 96);
    static const int want[] = {0, 12, 24, 36, 48, 84};
    for (int i = 0; i < 6; i++) assert(on_tick(0, i) == want[i]);
    assert(on_tick(0, 6) == -1);

    puts("ext tests passed");
    return 0;
}

/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of the Perform layer (seq_perf_t): gcc -Wall -Isrc test/test_perform.c src/seq.c -o test/test_perform */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "seq.h"

typedef struct { int tick, track, note, on, vel; } ev_t;
static ev_t ev[8192];
static int nev, now;
static seq_bank_t bank;

static void on(void *c, int t, uint8_t n, uint8_t v) { (void)c; ev[nev++] = (ev_t){now, t, n, 1, v}; }
static void off(void *c, int t, uint8_t n) { (void)c; ev[nev++] = (ev_t){now, t, n, 0, 0}; }
static void run(seq_t *s, int ticks) { for (int i = 0; i < ticks; i++, now++) seq_tick(s); }
static void fresh(seq_t *s)
{
    nev = now = 0;
    seq_init(s, (seq_io_t){on, off, 0, 0, 0});
}
static int count_on(int track)
{
    int n = 0;
    for (int i = 0; i < nev; i++) n += ev[i].on && (track < 0 || ev[i].track == track);
    return n;
}
static int nth_on(int track, int k)
{
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].track == track && k-- == 0) return i;
    return -1;
}
static void line(seq_t *s, int t)
{
    static const int n[4] = {60, 62, 64, 65};
    s->track[t].pat.length = 4;
    for (int i = 0; i < 4; i++) { seq_step_toggle(&s->track[t].pat, i, (uint8_t)n[i]); s->track[t].pat.steps[i].gate = 12; }
}

int main(void)
{
    seq_t s;

    /* neutral after init and after a reset */
    fresh(&s);
    assert(seq_perf_neutral(&s));
    s.perf.mute = 1; s.perf.m_gate = 50;
    assert(!seq_perf_neutral(&s));
    seq_perf_reset(&s);
    assert(seq_perf_neutral(&s) && s.perf.queued == -1 && s.perf.m_gate == 100 && s.perf.m_dens == 100);

    /* a performance mute silences the track, the others keep playing; the Mute button state is untouched */
    fresh(&s); line(&s, 0); line(&s, 1);
    s.perf.mute = 1;
    run(&s, 96);
    assert(count_on(0) == 0 && count_on(1) == 4 && !s.track[0].muted);
    /* solo: only that track */
    fresh(&s); line(&s, 0); line(&s, 1);
    s.perf.solo = 2;
    run(&s, 96);
    assert(count_on(0) == 0 && count_on(1) == 4);
    /* mute beats solo on the same track */
    s.perf.mute = 2;
    nev = 0; run(&s, 96);
    assert(count_on(1) == 0);

    /* reverse flips a forward track */
    fresh(&s); line(&s, 0);
    s.perf.fx = SEQ_PF_REVERSE;
    run(&s, 96);
    assert(ev[nth_on(0, 0)].note == 65 && ev[nth_on(0, 1)].note == 64 && ev[nth_on(0, 3)].note == 60);

    /* half speed: the second note comes after 48 ticks, double: after 12 */
    fresh(&s); line(&s, 0); s.perf.fx = SEQ_PF_HALF;
    run(&s, 100);
    assert(ev[nth_on(0, 1)].tick == 48);
    fresh(&s); line(&s, 0); s.perf.fx = SEQ_PF_DOUBLE;
    run(&s, 100);
    assert(ev[nth_on(0, 1)].tick == 12);

    /* transpose: pad and macro add up; drums (Multi) keep their notes */
    fresh(&s); line(&s, 0); s.perf.transpose = 5; s.perf.m_transpose = -2;
    run(&s, 30);
    assert(ev[nth_on(0, 0)].note == 63);

    /* gate macro */
    fresh(&s); line(&s, 0);
    run(&s, 30);
    int base_off = -1;
    for (int i = 0; i < nev; i++) if (!ev[i].on) { base_off = ev[i].tick; break; }
    fresh(&s); line(&s, 0); s.perf.m_gate = 50;
    run(&s, 30);
    int half_off = -1;
    for (int i = 0; i < nev; i++) if (!ev[i].on) { half_off = ev[i].tick; break; }
    assert(base_off == 12 && half_off == 6);

    /* density 0 plays nothing; ALL ignores a step's own probability */
    fresh(&s); line(&s, 0); s.perf.m_dens = 0;
    run(&s, 96);
    assert(count_on(0) == 0);
    fresh(&s); line(&s, 0);
    for (int i = 0; i < 4; i++) s.track[0].pat.steps[i].prob = 0;
    run(&s, 96);
    assert(count_on(0) == 0);
    fresh(&s); line(&s, 0);
    for (int i = 0; i < 4; i++) s.track[0].pat.steps[i].prob = 0;
    s.perf.fx = SEQ_PF_ALL;
    run(&s, 96);
    assert(count_on(0) == 4);

    /* retrigger: a held pad repeats the last notes every 12 ticks */
    fresh(&s); line(&s, 0);
    s.track[0].pat.length = 16;
    for (int i = 1; i < 4; i++) { s.track[0].pat.steps[i].note[0] = SEQ_NOTE_NONE; }
    run(&s, 2);
    s.perf.retrig[0] = 12;
    run(&s, 94);
    assert(count_on(0) >= 8);
    s.perf.retrig[0] = 0;
    int before = count_on(0);
    run(&s, 24);
    assert(count_on(0) <= before + 1);

    /* a queued pattern starts on the next bar, not before */
    fresh(&s);
    seq_bank_clear(&bank);
    s.bank = &bank;
    seq_step_toggle(&s.track[0].pat, 0, 60);
    assert(seq_pattern_select(&s, 1));
    seq_step_toggle(&s.track[0].pat, 0, 72);
    assert(seq_pattern_select(&s, 0));
    run(&s, 10);
    s.perf.queued = 1;
    run(&s, 300);
    assert(s.pattern == 0 && s.perf.queued == 1);
    run(&s, 100);                                   /* crosses tick 384 */
    assert(s.pattern == 1 && s.perf.queued == -1);
    int last = -1;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].tick == 384) last = ev[i].note;
    assert(last == 72);

    /* Matrix tracks follow half / double speed and the repeat pads too */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_MATRIX;
    run(&s, 192);
    int mx_norm = count_on(0);
    assert(mx_norm >= 4);
    fresh(&s); s.track[0].mode = SEQ_MODE_MATRIX; s.perf.fx = SEQ_PF_HALF;
    run(&s, 192);
    assert(count_on(0) * 2 <= mx_norm + 1 && count_on(0) >= mx_norm / 2 - 1);
    fresh(&s); s.track[0].mode = SEQ_MODE_MATRIX; s.perf.fx = SEQ_PF_DOUBLE;
    run(&s, 192);
    assert(count_on(0) >= mx_norm * 2 - 2);
    fresh(&s); s.track[0].mode = SEQ_MODE_MATRIX;
    run(&s, 30);
    s.perf.retrig[0] = 6;
    int b4 = count_on(0);
    run(&s, 48);
    assert(count_on(0) >= b4 + 6);

    /* Kill silences everything while on; the tracks play again after it */
    fresh(&s); line(&s, 0); line(&s, 1);
    s.perf.fx = SEQ_PF_KILL;
    run(&s, 96);
    assert(count_on(-1) == 0);
    assert(seq_perf_muted(&s, 0) && seq_perf_muted(&s, 5));
    s.perf.fx = 0;
    run(&s, 96);
    assert(count_on(0) > 0 && count_on(1) > 0);

    /* Accent x1.5 (to 127), Fade x0.5 */
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].vel = 60;
    run(&s, 5);
    assert(ev[nth_on(0, 0)].vel == 60);
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].vel = 60; s.perf.fx = SEQ_PF_ACCENT;
    run(&s, 5);
    assert(ev[nth_on(0, 0)].vel == 90);
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].vel = 100; s.perf.fx = SEQ_PF_ACCENT;
    run(&s, 5);
    assert(ev[nth_on(0, 0)].vel == 127);
    fresh(&s); line(&s, 0); s.track[0].pat.steps[0].vel = 60; s.perf.fx = SEQ_PF_FADE;
    run(&s, 5);
    assert(ev[nth_on(0, 0)].vel == 30);

    /* Matrix and ratchets follow accent too */
    fresh(&s); s.track[0].mode = SEQ_MODE_MATRIX; run(&s, 96);
    int vmax = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].vel > vmax) vmax = ev[i].vel;
    fresh(&s); s.track[0].mode = SEQ_MODE_MATRIX; s.perf.fx = SEQ_PF_FADE; run(&s, 96);
    int fmax = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].vel > fmax) fmax = ev[i].vel;
    assert(vmax > 0 && fmax <= vmax / 2 + 1);

    /* Scatter: notes land on the original pitch or an octave away, and some do move */
    fresh(&s); line(&s, 0); s.perf.fx = SEQ_PF_SCATTER;
    run(&s, 96 * 16);
    int moved = 0, kept = 0;
    static const int base[4] = {60, 62, 64, 65};
    for (int i = 0; i < nev; i++) {
        if (!ev[i].on) continue;
        int d = ev[i].note - base[0];
        int ok = 0;
        for (int k = 0; k < 4; k++) {
            int dd = ev[i].note - base[k];
            if (dd == 0) { kept++; ok = 1; }
            if (dd == 12 || dd == -12) { moved++; ok = 1; }
        }
        (void)d;
        assert(ok);
    }
    assert(moved > 5 && kept > 5);
    /* a drum lane keeps its note under Scatter */
    fresh(&s); line(&s, 0); s.track[0].mode = SEQ_MODE_MULTI; s.perf.fx = SEQ_PF_SCATTER;
    run(&s, 96 * 4);
    for (int i = 0; i < nev; i++) if (ev[i].on) assert(ev[i].note == s.track[0].lane_note[0] || ev[i].note == s.track[0].lane_note[1] || ev[i].note == s.track[0].lane_note[2] || ev[i].note == s.track[0].lane_note[3]);

    /* Swing pad: the odd steps land later (swing 50 -> 62: 12 % of 24 ticks = 6 ticks late at the default period) */
    fresh(&s); line(&s, 0); run(&s, 60);
    int plain2 = ev[nth_on(0, 1)].tick;
    fresh(&s); line(&s, 0); s.perf.fx2 = SEQ_PF2_SWING; run(&s, 60);
    int swung2 = ev[nth_on(0, 1)].tick;
    assert(plain2 == 24 && swung2 > plain2 && swung2 <= 24 + 12);
    assert(!seq_perf_neutral(&s));

    /* Play/stop cycle: 2 beats play, 1 beat stop (unit = 1 beat) */
    fresh(&s); line(&s, 0); line(&s, 1);
    s.perf.cyc_unit = 3;
    seq_cycle_set(&s, 0, 2);
    assert(!seq_perf_neutral(&s));
    run(&s, 480);
    int in_stop = 0, in_play = 0, other = 0;
    for (int i = 0; i < nev; i++) {
        if (!ev[i].on) continue;
        if (ev[i].track == 1) { other++; continue; }
        int ph = ev[i].tick % 288;
        if (ph >= 192) in_stop++; else in_play++;
    }
    assert(in_stop == 0 && in_play >= 14 && other >= 18);
    /* switched on mid-way it starts at the next unit boundary and plays first */
    fresh(&s); line(&s, 0); s.perf.cyc_unit = 3;
    run(&s, 50);
    seq_cycle_set(&s, 0, 4);                    /* 1 play, 2 stop: starts at tick 96 */
    assert(s.perf.cyc_start[0] == 96 && !seq_perf_muted(&s, 0));
    run(&s, 46 + 90);                           /* tick 186: still in the play unit (96-191) */
    assert(!seq_perf_muted(&s, 0));
    run(&s, 10);
    assert(seq_perf_muted(&s, 0));
    seq_cycle_set(&s, 0, 0);
    assert(!seq_perf_muted(&s, 0) && seq_perf_neutral(&s));
    { int p, q; seq_cycle_ratio(3, &p, &q); assert(p == 3 && q == 1); seq_cycle_ratio(5, &p, &q); assert(p == 1 && q == 3); }
    assert(seq_cycle_unit_ticks(5) == 384 && seq_cycle_unit_ticks(3) == 96 && seq_cycle_unit_ticks(0) == 12 && seq_cycle_unit_ticks(7) == 1536);
    /* the fastest cycle: 1 step plays, 1 step stops (unit = 24 ticks): notes only in the even steps */
    fresh(&s); line(&s, 0); s.perf.cyc_unit = 1;
    seq_cycle_set(&s, 0, 1);
    run(&s, 192);
    for (int i = 0; i < nev; i++) if (ev[i].on) assert(ev[i].tick % 48 < 24);
    assert(count_on(0) >= 3);

    /* Random play: the rhythm stays, notes come from the scale and the range */
    fresh(&s); line(&s, 0); s.perf.rnd[0] = 4; s.perf.rnd_range = 0;
    assert(!seq_perf_neutral(&s));
    run(&s, 96 * 32);
    int distinct[128] = {0}, nd = 0, total = count_on(0);
    for (int i = 0; i < nev; i++) {
        if (!ev[i].on) continue;
        int n = ev[i].note;
        assert(n >= 57 && n <= 70);            /* the pattern's 60..65, widened to at least a fifth */
        assert(s.scale_mask == 0 || (s.scale_mask & (1u << (n % 12))));
        if (!distinct[n]++) nd++;
    }
    assert(total >= 120 && nd >= 4);
    fresh(&s); line(&s, 0); run(&s, 96 * 32);
    assert(count_on(0) == total);               /* same number of notes: only the pitches change */
    /* amount 25 %: most notes stay as written */
    fresh(&s); line(&s, 0); s.perf.rnd[0] = 1;
    run(&s, 96 * 64);
    int same = 0, all = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on) { all++; same += ev[i].note == 60 || ev[i].note == 62 || ev[i].note == 64 || ev[i].note == 65; }
    assert(same * 100 / all >= 60);
    /* wide range uses the stochastic LOW..HIGH note range */
    fresh(&s); line(&s, 0); s.perf.rnd[0] = 4; s.perf.rnd_range = 2; s.track[0].stoch.low = 30; s.track[0].stoch.high = 40;
    run(&s, 96 * 8);
    for (int i = 0; i < nev; i++) if (ev[i].on) assert(ev[i].note >= 30 && ev[i].note <= 40);
    /* drum lanes: random lanes, same count */
    fresh(&s); line(&s, 0); s.track[0].mode = SEQ_MODE_MULTI; s.perf.rnd[0] = 4;
    run(&s, 96 * 8);
    assert(count_on(0) > 0);
    /* Matrix tracks draw random notes too */
    fresh(&s); s.track[0].mode = SEQ_MODE_MATRIX; s.perf.rnd[0] = 4; s.perf.rnd_range = 2;
    s.track[0].stoch.low = 80; s.track[0].stoch.high = 90;
    run(&s, 96 * 4);
    assert(count_on(0) > 0);
    for (int i = 0; i < nev; i++) if (ev[i].on) assert(ev[i].note >= 80 && ev[i].note <= 90);
    seq_perf_reset(&s);
    assert(seq_perf_neutral(&s));

    /* a running cycle survives stop and play: the transport restarts from tick 0 and the cycle with it */
    fresh(&s); line(&s, 0); s.perf.cyc_unit = 3;
    run(&s, 200);
    seq_cycle_set(&s, 0, 4);                    /* 1 beat plays, 2 beats stop; starts at tick 288 */
    run(&s, 500);
    seq_reset(&s);                              /* stop, then play again */
    assert(s.slot == 0 && s.perf.cyc_start[0] == 0 && s.perf.cyc[0] == 4);
    nev = 0; now = 0;
    run(&s, 480);
    int a_play = 0, a_stop = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on) { if (ev[i].tick % 288 < 96) a_play++; else a_stop++; }
    assert(a_play >= 3 && a_stop == 0);
    assert(seq_perf_muted(&s, 0) == (480 % 288 >= 96));

    /* Latch makes the page non-neutral so leaving it resets */
    fresh(&s); s.perf.latch = 1;
    assert(!seq_perf_neutral(&s));
    seq_perf_reset(&s);
    assert(seq_perf_neutral(&s) && !s.perf.latch);

    puts("test_perform: ok");
    return 0;
}

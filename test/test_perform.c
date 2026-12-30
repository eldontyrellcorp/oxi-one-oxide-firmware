/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of the Perform layer (seq_perf_t): gcc -Wall -Isrc test/test_perform.c src/seq.c -o test/test_perform */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "seq.h"

typedef struct { int tick, track, note, on; } ev_t;
static ev_t ev[8192];
static int nev, now;
static seq_bank_t bank;

static void on(void *c, int t, uint8_t n, uint8_t v) { (void)c; (void)v; ev[nev++] = (ev_t){now, t, n, 1}; }
static void off(void *c, int t, uint8_t n) { (void)c; ev[nev++] = (ev_t){now, t, n, 0}; }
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

    puts("test_perform: ok");
    return 0;
}

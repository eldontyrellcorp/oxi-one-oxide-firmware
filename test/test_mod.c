/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of the modulation lanes: outputs, scaling, polymetry, internal targets, CV and per-pattern data. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "seq.h"

typedef struct { int tick, track, note, vel, on; } ev_t;
static ev_t ev[8192];
static int nev, now;
typedef struct { int tick, track, kind, a, b; } msg_t;     /* kind: 100 + cc number for a control change, else seq_io msg kinds */
static msg_t msgs[8192];
static int nmsg;

static void on(void *c, int t, uint8_t n, uint8_t v) { (void)c; ev[nev++] = (ev_t){now, t, n, v, 1}; }
static void off(void *c, int t, uint8_t n) { (void)c; ev[nev++] = (ev_t){now, t, n, 0, 0}; }
static void cc(void *c, int t, uint8_t n, uint8_t v) { (void)c; msgs[nmsg++] = (msg_t){now, t, 100 + n, v, 0}; }
static void msg(void *c, int t, uint8_t k, uint8_t a, uint8_t b) { (void)c; msgs[nmsg++] = (msg_t){now, t, k, a, b}; }

static void run(seq_t *s, int ticks) { for (int i = 0; i < ticks; i++, now++) seq_tick(s); }
static void fresh(seq_t *s) { nev = now = nmsg = 0; seq_init(s, (seq_io_t){on, off, 0, cc, msg}); }

static int count_msg(int kind) { int n = 0; for (int i = 0; i < nmsg; i++) n += msgs[i].kind == kind; return n; }
static int nth_msg(int kind, int nth) { for (int i = 0; i < nmsg; i++) if (msgs[i].kind == kind && nth-- == 0) return i; return -1; }

int main(void)
{
    static seq_t s;

    /* ---- defaults: nothing is sent ---- */
    fresh(&s);
    run(&s, 400);
    assert(nmsg == 0 && s.track[0].mdata[0].len == 16 && s.track[0].mroute[0].min == 0 && s.track[0].mroute[0].max == 127);
    assert(seq_mod_cv(&s, 0) == -1);

    /* ---- a CC lane: stepped, each step 1/16 long, scaled into min..max ---- */
    fresh(&s);
    s.track[2].mroute[1] = (seq_mroute_t){SEQ_MT_CC, 21, 20, 100, 0, 0, {{0, 100, 0}, {0, 100, 0}}};
    s.track[2].mdata[1].len = 4;
    for (int i = 0; i < 4; i++) s.track[2].mdata[1].val[i] = (uint8_t)(i == 0 ? 0 : i == 1 ? 127 : i == 2 ? 64 : 127);
    run(&s, 24 * 4 * 2);
    for (int i = 0; i < nmsg; i++) printf("%d:%d:%d ", msgs[i].tick, msgs[i].kind, msgs[i].a); printf("\n");
    int i0 = nth_msg(121, 0), i1 = nth_msg(121, 1), i2 = nth_msg(121, 2);
    assert(msgs[i0].a == 20 && msgs[i0].tick == 0 && msgs[i0].track == 2);
    assert(msgs[i1].a == 100 && msgs[i1].tick == 24);
    assert(msgs[i2].a >= 59 && msgs[i2].a <= 61 && msgs[i2].tick == 48);   /* 20 + 80 * 64/127 = 60 */
    /* max below min inverts */
    fresh(&s);
    s.track[0].mroute[0] = (seq_mroute_t){SEQ_MT_CC, 7, 100, 0, 0, 0, {{0, 100, 0}, {0, 100, 0}}};
    s.track[0].mdata[0].len = 2; s.track[0].mdata[0].val[1] = 127;
    run(&s, 30);
    assert(msgs[nth_msg(107, 0)].a == 100 && msgs[nth_msg(107, 1)].a == 0);

    /* ---- smooth: a glide between steps, many small changes ---- */
    fresh(&s);
    s.track[0].mroute[0] = (seq_mroute_t){SEQ_MT_CC, 74, 0, 127, 1, 0, {{0, 100, 0}, {0, 100, 0}}};
    s.track[0].mdata[0].len = 2; s.track[0].mdata[0].val[1] = 127;
    run(&s, 24);
    assert(count_msg(174) > 10 && msgs[nth_msg(174, 0)].a == 0);
    int prev = -1, mono = 1;
    for (int i = 0; i < nmsg; i++) { if (msgs[i].a < prev) mono = 0; prev = msgs[i].a; }
    assert(mono && prev >= 120);

    /* ---- other message types ---- */
    fresh(&s);
    s.track[1].mroute[0] = (seq_mroute_t){SEQ_MT_BEND, 0, 0, 127, 0, 0, {{0, 100, 0}, {0, 100, 0}}};
    s.track[1].mroute[1] = (seq_mroute_t){SEQ_MT_AFTER, 0, 0, 127, 0, 0, {{0, 100, 0}, {0, 100, 0}}};
    s.track[1].mroute[2] = (seq_mroute_t){SEQ_MT_PROG, 0, 0, 127, 1, 0, {{0, 100, 0}, {0, 100, 0}}};   /* smoothing is ignored for program changes */
    for (int l = 0; l < 3; l++) { s.track[1].mdata[l].len = 2; s.track[1].mdata[l].val[0] = 10; s.track[1].mdata[l].val[1] = 127; }
    run(&s, 48);
    int b1 = nth_msg(0, 1), a1 = nth_msg(1, 1), p0 = nth_msg(2, 0), p1 = nth_msg(2, 1);
    assert(b1 >= 0 && msgs[b1].a == 127 && msgs[b1].b == 127);        /* 16383 = 127 | 127 << 7 */
    assert(a1 >= 0 && msgs[a1].a == 127);
    assert(msgs[p0].a == 10 && msgs[p1].a == 127 && count_msg(2) == 2);

    /* ---- polymetry: a 5-step lane over a 16-step pattern, at its own division ---- */
    fresh(&s);
    s.track[0].mroute[0] = (seq_mroute_t){SEQ_MT_CC, 1, 0, 127, 0, 0, {{0, 100, 0}, {0, 100, 0}}};
    s.track[0].mdata[0].len = 5;
    for (int i = 0; i < 5; i++) s.track[0].mdata[0].val[i] = (uint8_t)(i * 10 + 1);
    s.track[0].mdata[0].div = 3;                                      /* its own speed */
    int P = seq_div_period(3);
    run(&s, P * 11);
    assert(msgs[nth_msg(101, 0)].tick == 0 && msgs[nth_msg(101, 1)].tick == P && msgs[nth_msg(101, 5)].tick == 5 * P && msgs[nth_msg(101, 5)].a == 1);
    assert(seq_mod_pos(&s, 0, 0) == 1 && seq_mod_value(&s, 0, 0) == 11 * 1000 / 127);

    /* ---- internal targets ---- */
    /* velocity: a lane at full value, amount +50 % of 127 */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].vel = 50;
    s.track[0].mroute[0] = (seq_mroute_t){SEQ_MT_OFF, 0, 0, 127, 0, 0, {{SEQ_MD_VEL, 50, 0}, {0, 100, 0}}};
    s.track[0].mdata[0].val[0] = 127;
    run(&s, 2);
    assert(ev[0].vel >= 112 && ev[0].vel <= 114);                      /* 50 + 63 */
    /* a lane at 0 with an offset of -20 % */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].vel = 100;
    s.track[0].mroute[0] = (seq_mroute_t){SEQ_MT_OFF, 0, 0, 127, 0, 0, {{0, 100, 0}, {SEQ_MD_VEL, 0, -20}}};
    run(&s, 2);
    assert(ev[0].vel >= 74 && ev[0].vel <= 76);                        /* 100 - 25 */
    /* transpose: +12 semitones at full value (24 range, 50 %) */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].mroute[2] = (seq_mroute_t){SEQ_MT_OFF, 0, 0, 127, 0, 0, {{SEQ_MD_TRANSPOSE, 50, 0}, {0, 100, 0}}};
    s.track[0].mdata[2].val[0] = 127;
    run(&s, 2);
    assert(ev[0].note == 72);
    /* probability: -100 % at full value silences the step */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].mroute[0] = (seq_mroute_t){SEQ_MT_OFF, 0, 0, 127, 0, 0, {{SEQ_MD_PROB, -100, 0}, {0, 100, 0}}};
    s.track[0].mdata[0].val[0] = 127;
    run(&s, 400);
    assert(nev == 0);
    /* arp octaves and chord type are moved too */
    fresh(&s);
    s.track[0].arp.on = 1; s.track[0].arp.octaves = 1; s.track[0].arp.pattern = SEQ_ARP_UP; s.track[0].arp.rate = 3;
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].gate = 96;
    s.track[0].mroute[0] = (seq_mroute_t){SEQ_MT_OFF, 0, 0, 127, 0, 0, {{SEQ_MD_ARP_OCT, 100, 0}, {0, 100, 0}}};
    s.track[0].mdata[0].len = 1;
    s.track[0].mdata[0].val[0] = 127;
    run(&s, 96);
    int hi = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].note > hi) hi = ev[i].note;
    assert(hi >= 60 + 36);                                              /* four octaves up the arp */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_CHORD;
    s.track[0].chord.type = 0;
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].mroute[0] = (seq_mroute_t){SEQ_MT_OFF, 0, 0, 127, 0, 0, {{SEQ_MD_CHORD, 100, 0}, {0, 100, 0}}};
    s.track[0].mdata[0].val[0] = 127;
    run(&s, 2);
    int on1 = 0; for (int i = 0; i < nev; i++) on1 += ev[i].on;
    uint8_t cn[SEQ_POLY]; seq_chord_t last = s.track[0].chord; last.type = SEQ_CHORD_TYPES - 1;
    int lastn = seq_chord_notes(60, &last, cn);
    assert(on1 == lastn);                                               /* the last chord type */

    /* ---- CV output mapping ---- */
    fresh(&s);
    s.track[3].mroute[0] = (seq_mroute_t){SEQ_MT_OFF, 0, 0, 127, 0, 6, {{0, 100, 0}, {0, 100, 0}}};     /* to CV 6 */
    s.track[3].mdata[0].val[0] = 127;
    run(&s, 2);
    assert(seq_mod_cv(&s, 5) == 1000 && seq_mod_cv(&s, 0) == -1);
    s.track[3].mmuted[0] = true;
    run(&s, 2);
    assert(seq_mod_cv(&s, 5) == -1);

    /* ---- mute and live (macro) values ---- */
    fresh(&s);
    s.track[0].mroute[0] = (seq_mroute_t){SEQ_MT_CC, 5, 0, 127, 0, 0, {{0, 100, 0}, {0, 100, 0}}};
    s.track[0].mdata[0].len = 4;
    s.track[0].mmuted[0] = true;
    run(&s, 100);
    assert(nmsg == 0);
    s.track[0].mmuted[0] = false;
    run(&s, 2);
    assert(count_msg(105) == 1);
    seq_mod_live(&s, 0, 0, 100);                                        /* a macro knob: holds until the lane reaches the next step */
    run(&s, 2);
    assert(msgs[nmsg - 1].a == 100);
    int before = nmsg;
    run(&s, 2000);
    assert(nmsg > before && s.track[0].mlive_step[0] >= 0);

    /* ---- lanes belong to the pattern: another pattern has its own, the lane routing stays ---- */
    static seq_bank_t bank;
    fresh(&s);
    seq_bank_clear(&bank);
    s.bank = &bank;
    s.track[0].mroute[0].type = SEQ_MT_CC;
    s.track[0].mdata[0].len = 7; s.track[0].mdata[0].div = 2; s.track[0].mdata[0].val[3] = 99; s.track[0].mdata[0].val[6] = 12;
    s.track[5].mdata[3].len = 128; s.track[5].mdata[3].val[127] = 55;
    assert(seq_pattern_used(&s, 0));
    assert(seq_pattern_select(&s, 1));
    assert(s.track[0].mdata[0].len == 16 && s.track[0].mdata[0].val[3] == 0 && s.track[0].mroute[0].type == SEQ_MT_CC);
    assert(!seq_pattern_used(&s, 1) && seq_pattern_used(&s, 0));
    s.track[0].mdata[0].val[1] = 33;
    assert(seq_pattern_select(&s, 0) && seq_bank_valid(&bank));
    assert(s.track[0].mdata[0].len == 7 && s.track[0].mdata[0].div == 2 && s.track[0].mdata[0].val[3] == 99 && s.track[0].mdata[0].val[6] == 12);
    assert(s.track[5].mdata[3].len == 128 && s.track[5].mdata[3].val[127] == 55);
    assert(seq_pattern_select(&s, 1) && s.track[0].mdata[0].val[1] == 33);
    assert(seq_pattern_wipe(&s, 1) && s.track[0].mdata[0].val[1] == 0 && s.track[0].mdata[0].len == 16);

    /* ---- harmonizer: a track's notes snap to the chord another track played last ---- */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_CHORD;                                   /* default chord type: major */
    seq_step_toggle(&s.track[0].pat, 1, 60);                            /* the chord sounds on step 2 (tick 24) */
    s.track[1].harm = 1;
    seq_step_toggle(&s.track[1].pat, 0, 63);                            /* before any chord: plays as written */
    seq_step_toggle(&s.track[1].pat, 2, 61);
    seq_step_toggle(&s.track[1].pat, 3, 63);
    seq_step_toggle(&s.track[1].pat, 4, 66);
    seq_step_toggle(&s.track[1].pat, 5, 62);                            /* D: a tie between C and E goes down */
    run(&s, 24 * 6);
    int got1[6], ng = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on && ev[i].track == 1) got1[ng++] = ev[i].note;
    assert(ng == 5 && got1[0] == 63 && got1[1] == 60 && got1[2] == 64 && got1[3] == 67 && got1[4] == 60);
    /* it cannot follow itself, and a drum (Multi) track is left alone */
    fresh(&s);
    s.track[2].harm = 3;
    seq_step_toggle(&s.track[2].pat, 0, 61);
    run(&s, 2);
    assert(ev[0].note == 61);

    printf("mod tests passed\n");
    return 0;
}

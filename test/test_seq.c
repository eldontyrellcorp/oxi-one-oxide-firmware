/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of the sequencer engine: gcc -Wall -Isrc test/test_seq.c src/seq.c && ./a.out */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "seq.h"

typedef struct { int tick, track, note, on; } ev_t;
static ev_t ev[65536];
static int nev, now;

static void on(void *c, int t, uint8_t n, uint8_t v) { (void)c; (void)v; ev[nev++] = (ev_t){now, t, n, 1}; }
static void off(void *c, int t, uint8_t n) { (void)c; ev[nev++] = (ev_t){now, t, n, 0}; }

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

int main(void)
{
    seq_t s;

    /* A note on step 0 and 4 of track 0: on at tick 0 and 96, off after the gate. */
    fresh(&s);
    assert(seq_step_toggle(&s.track[0].pat, 0, 60) == 1);
    assert(seq_step_toggle(&s.track[0].pat, 4, 64) == 1);
    run(&s, 200);
    assert(nev == 4);
    assert(ev[0].tick == 0 && ev[0].on && ev[0].note == 60);
    assert(ev[1].tick == 12 && !ev[1].on && ev[1].note == 60);
    assert(ev[2].tick == 96 && ev[2].on && ev[2].note == 64);
    assert(ev[3].tick == 108 && !ev[3].on);

    /* The pattern loops after its length (16 steps = 384 ticks). */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    run(&s, 385);
    assert(nev == 3 && ev[2].tick == 384 && ev[2].on);

    /* A chord of 8 notes (all sound together), and a 9th is refused. */
    fresh(&s);
    s.track[1].mode = SEQ_MODE_POLY;
    for (int n = 60; n < 68; n++) assert(seq_step_toggle(&s.track[1].pat, 0, n) == 1);
    assert(seq_step_toggle(&s.track[1].pat, 0, 70) == 0);
    run(&s, 1);
    assert(nev == 8);
    assert(seq_step_toggle(&s.track[1].pat, 0, 61) == -1);
    /* a Multi step hits all 8 lanes at once */
    fresh(&s);
    s.track[1].mode = SEQ_MODE_MULTI;
    for (int l = 0; l < SEQ_LANES; l++) assert(seq_step_toggle(&s.track[1].pat, 0, (uint8_t)l) == 1);
    run(&s, 1);
    assert(nev == 8);
    for (int l = 0; l < SEQ_LANES; l++) { int hit = 0; for (int i = 0; i < nev; i++) hit |= ev[i].note == s.track[1].lane_note[l]; assert(hit); }

    /* Swing 66 %: odd steps start 7 ticks late. */
    fresh(&s);
    s.swing = 66;
    seq_step_toggle(&s.track[0].pat, 1, 60);
    run(&s, 40);
    assert(ev[0].tick == 24 + 7);

    /* A tied gate (96) is cut by the next trigger, never stacked. */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    seq_step_toggle(&s.track[0].pat, 1, 62);
    s.track[0].pat.steps[0].gate = 96;
    run(&s, 30);
    assert(nev == 3 && !ev[1].on && ev[1].tick == 24 && ev[2].on && ev[2].note == 62);

    /* Mute silences, and release stops hanging notes. */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].muted = true;
    run(&s, 30);
    assert(nev == 0);
    s.track[0].muted = false;
    seq_reset(&s);
    run(&s, 1);
    assert(nev == 1);
    seq_release_all(&s);
    assert(nev == 2 && !ev[1].on);

    /* Reverse starts on the last step; ping-pong bounces without repeating the ends. */
    fresh(&s);
    s.track[0].pat.dir = SEQ_REV;
    s.track[0].pat.length = 4;
    seq_step_toggle(&s.track[0].pat, 3, 60);
    run(&s, 1);
    assert(nev == 1);
    fresh(&s);
    s.track[0].pat.dir = SEQ_PINGPONG;
    s.track[0].pat.length = 4;
    int seen[10], k = 0;
    for (int i = 0; i < 10; i++) {
        seq_tick(&s);
        seen[k++] = s.track[0].pos;
        for (int j = 1; j < SEQ_STEP_TICKS; j++) seq_tick(&s);
    }
    int want[10] = {0, 1, 2, 3, 2, 1, 0, 1, 2, 3};
    assert(memcmp(seen, want, sizeof(want)) == 0);

    /* Probability 0 never plays; random direction stays inside the track. */
    fresh(&s);
    seq_step_toggle(&s.track[0].pat, 0, 60);
    s.track[0].pat.steps[0].prob = 0;
    run(&s, 400);
    assert(nev == 0);
    s.track[0].pat.dir = SEQ_RANDOM;
    s.track[0].pat.length = 3;
    for (int i = 0; i < 200; i++) {
        run(&s, SEQ_STEP_TICKS);
        assert(s.track[0].pos >= 0 && s.track[0].pos < 3);
    }

    /* All 8 tracks play independently with their own lengths. */
    fresh(&s);
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_step_toggle(&s.track[t].pat, 0, (uint8_t)(40 + t));
        s.track[t].pat.length = (uint8_t)(t + 1);
    }
    run(&s, 1);
    assert(nev == 8 && ev[7].track == 7 && ev[7].note == 47);
    run(&s, 24 * 8);                /* track 7 (length 8) loops once, track 0 (length 1) 8 times */
    int count[SEQ_TRACKS] = {0};
    for (int i = 0; i < nev; i++) if (ev[i].on) count[ev[i].track]++;
    assert(count[0] == 9 && count[7] == 2);

    /* Pages: copy, paste elsewhere, duplicate with the track growing to fit. */
    fresh(&s);
    seq_pattern_t *pp = &s.track[0].pat;
    pp->length = 32;
    seq_step_toggle(pp, 0, 60);
    seq_step_toggle(pp, 5, 64);
    pp->steps[5].vel = 33;
    assert(seq_page_has_notes(pp, 0) && !seq_page_has_notes(pp, 1));
    seq_page_t clip;
    seq_page_copy(pp, 0, &clip);
    seq_page_paste(pp, 1, &clip);
    assert(pp->length == 32 && seq_step_find(&pp->steps[16], 60) >= 0);
    assert(seq_step_find(&pp->steps[21], 64) >= 0 && pp->steps[21].vel == 33);
    seq_step_toggle(pp, 0, 67);                         /* the copy is independent of the source */
    assert(seq_step_find(&pp->steps[16], 67) < 0);

    pp->length = 16;
    assert(seq_page_duplicate(pp, 0) && pp->length == 32);
    assert(seq_page_duplicate(pp, 1) && pp->length == 48);
    assert(seq_step_find(&pp->steps[32], 67) >= 0 && seq_step_find(&pp->steps[37], 64) >= 0);
    assert(seq_page_duplicate(pp, 2) && pp->length == 64);
    assert(!seq_page_duplicate(pp, 3) && pp->length == 64);     /* no page after the last */
    pp->length = 48;
    assert(seq_page_duplicate(pp, 0) && pp->length == 48);      /* never shortens */

    /* Transpose: chords move together, params stay, out-of-range changes nothing, and it reverses. */
    fresh(&s);
    pp = &s.track[0].pat;
    seq_step_toggle(pp, 0, 60);
    seq_step_toggle(pp, 0, 64);
    seq_step_toggle(pp, 40, 67);                        /* a step beyond the visible length counts too */
    pp->steps[0].vel = 55;
    assert(seq_pattern_transpose(pp, 2));
    assert(seq_step_find(&pp->steps[0], 62) >= 0 && seq_step_find(&pp->steps[0], 66) >= 0);
    assert(seq_step_find(&pp->steps[40], 69) >= 0 && pp->steps[0].vel == 55);
    assert(seq_pattern_transpose(pp, -2));
    assert(seq_step_find(&pp->steps[0], 60) >= 0 && seq_step_find(&pp->steps[0], 64) >= 0);
    assert(seq_pattern_transpose(pp, 12) && seq_pattern_transpose(pp, -12));
    seq_step_toggle(pp, 3, 125);
    seq_pattern_t before = *pp;
    assert(!seq_pattern_transpose(pp, 12));             /* 125 + 12 > 127 */
    assert(memcmp(&before, pp, sizeof(before)) == 0);
    seq_step_toggle(pp, 4, 2);
    assert(!seq_pattern_transpose(pp, -12));            /* 2 - 12 < 0 */
    assert(seq_pattern_transpose(pp, 0));

    /* Range fill: steps 0..7 get the note, in either order, params kept, polyphony respected. */
    fresh(&s);
    pp = &s.track[0].pat;
    bool removed;
    seq_step_toggle(pp, 0, 60);
    seq_step_toggle(pp, 7, 60);
    pp->steps[3].vel = 11;                                      /* a step that is already in use */
    seq_step_toggle(pp, 3, 70);
    pp->steps[3].vel = 11;
    pp->def_vel = 90;
    /* both ends already have 60 -> this is an erase; first test the fill path on a fresh note */
    assert(seq_range_fill(pp, 7, 0, 64, &removed) == 8 && !removed);
    for (int i = 0; i < 8; i++) assert(seq_step_find(&pp->steps[i], 64) >= 0);
    assert(pp->steps[3].vel == 11 && seq_step_find(&pp->steps[3], 70) >= 0);   /* existing step untouched */
    assert(pp->steps[5].vel == 90);                                              /* new step gets the default */
    assert(seq_step_find(&pp->steps[8], 64) < 0);                                /* nothing outside the range */
    assert(seq_range_fill(pp, 2, 6, 64, &removed) == 5 && removed);              /* both ends have it: erase */
    assert(seq_step_find(&pp->steps[1], 64) >= 0 && seq_step_find(&pp->steps[2], 64) < 0);
    assert(seq_step_find(&pp->steps[3], 70) >= 0);                               /* other notes survive */
    /* A full step is skipped, not corrupted. */
    seq_pattern_clear(pp);
    for (int n = 50; n < 58; n++) seq_step_toggle(pp, 4, (uint8_t)n);
    assert(seq_range_fill(pp, 3, 5, 64, &removed) == 2 && !removed);
    assert(seq_step_find(&pp->steps[4], 64) < 0 && seq_step_find(&pp->steps[4], 50) >= 0);
    /* The same step twice is a one-step fill. */
    assert(seq_range_fill(pp, 9, 9, 64, &removed) == 1);

    /* Page transpose touches only that page. */
    fresh(&s);
    pp = &s.track[0].pat;
    seq_step_toggle(pp, 2, 60);        /* page 0 */
    seq_step_toggle(pp, 18, 60);       /* page 1 */
    seq_step_toggle(pp, 18, 64);
    assert(seq_page_transpose(pp, 1, 5));
    assert(seq_step_find(&pp->steps[18], 65) >= 0 && seq_step_find(&pp->steps[18], 69) >= 0);
    assert(seq_step_find(&pp->steps[2], 60) >= 0);                 /* page 0 untouched */
    seq_step_toggle(pp, 20, 126);
    seq_pattern_t keep = *pp;
    assert(!seq_page_transpose(pp, 1, 12) && memcmp(&keep, pp, sizeof(keep)) == 0);
    assert(seq_page_transpose(pp, 0, 12));                         /* page 0 has room even though page 1 does not */
    assert(!seq_page_transpose(pp, 4, 1) && !seq_page_transpose(pp, -1, 1));

    /* ---- track modes ---- */
    fresh(&s);
    assert(s.track[0].mode == SEQ_MODE_MONO);                        /* mono is the default */
    seq_pattern_t *mp = &s.track[0].pat;
    assert(seq_step_toggle_mode(mp, SEQ_MODE_MONO, 0, 60) == 1);
    assert(seq_step_toggle_mode(mp, SEQ_MODE_MONO, 0, 64) == 1);     /* replaces */
    assert(seq_step_find(&mp->steps[0], 60) < 0 && seq_step_find(&mp->steps[0], 64) >= 0);
    assert(seq_step_toggle_mode(mp, SEQ_MODE_MONO, 0, 64) == -1 && seq_step_empty(&mp->steps[0]));
    /* Mono plays only the first stored note; the others stay stored for Poly. */
    seq_step_toggle(mp, 0, 60);
    seq_step_toggle(mp, 0, 67);
    run(&s, 30);
    assert(nev == 2 && ev[0].note == 60);
    assert(seq_step_find(&mp->steps[0], 67) >= 0);
    s.track[0].mode = SEQ_MODE_POLY;
    seq_reset(&s); nev = now = 0;
    run(&s, 5);
    assert(nev == 2 && ev[0].note == 60 && ev[1].note == 67);

    /* Chords: notes, inversions, spread, range. */
    uint8_t cn[SEQ_POLY];
    seq_chord_t ch = {0, 0, 0, 0};
    assert(seq_chord_notes(60, &ch, cn) == 3 && cn[0] == 60 && cn[1] == 64 && cn[2] == 67);
    ch.type = 1;
    assert(seq_chord_notes(60, &ch, cn) == 3 && cn[1] == 63);
    ch.type = 8; ch.voicing = 1;                                      /* dom7, 1st inversion */
    assert(seq_chord_notes(60, &ch, cn) == 4 && cn[0] == 64 && cn[3] == 72);
    ch.voicing = 0; ch.spread = 3;
    assert(seq_chord_notes(60, &ch, cn) == 4 && cn[1] == 76 && cn[2] == 91 && cn[3] == 106);
    ch.type = 0; ch.spread = 0; ch.voicing = 0;
    assert(seq_chord_notes(126, &ch, cn) == 1 && cn[0] == 126);       /* nothing above 127 */
    assert(strcmp(seq_chord_name(0), "MAJ") == 0 && strcmp(seq_chord_name(99), "MAJ") == 0);

    /* A chord step plays the whole chord, strummed if asked; the cut-off ends late notes cleanly. */
    fresh(&s);
    s.track[1].mode = SEQ_MODE_CHORD;
    seq_step_toggle_mode(&s.track[1].pat, SEQ_MODE_CHORD, 0, 60);
    run(&s, 30);
    assert(nev == 6);
    int ons = 0;
    for (int i = 0; i < nev; i++) ons += ev[i].on && ev[i].tick == 0;
    assert(ons == 3);
    fresh(&s);
    s.track[1].mode = SEQ_MODE_CHORD;
    s.track[1].chord.strum = 4;
    seq_step_toggle_mode(&s.track[1].pat, SEQ_MODE_CHORD, 0, 60);
    run(&s, 30);
    assert(nev == 6 && ev[0].tick == 0 && ev[1].tick == 4 && ev[2].tick == 8);
    /* Releasing during a strum cancels notes that haven't started. */
    fresh(&s);
    s.track[1].mode = SEQ_MODE_CHORD;
    s.track[1].chord.strum = 10;
    seq_step_toggle_mode(&s.track[1].pat, SEQ_MODE_CHORD, 0, 60);
    run(&s, 3);
    seq_release_track(&s, 1);
    int ons_before = nev;
    run(&s, 40);
    assert(nev == ons_before);

    /* Range fill in mono keeps one note per step. */
    fresh(&s);
    seq_step_toggle_mode(&s.track[0].pat, SEQ_MODE_MONO, 3, 70);
    bool rm;
    assert(seq_range_fill_mode(&s.track[0].pat, SEQ_MODE_MONO, 1, 5, 64, &rm) == 5 && !rm);
    for (int i = 1; i <= 5; i++) {
        uint8_t q[SEQ_POLY];
        assert(seq_step_notes(&s.track[0].pat.steps[i], SEQ_MODE_MONO, q) == 1 && q[0] == 64);
    }

    /* ---- multitrack ---- */
    fresh(&s);
    seq_track_t *mt = &s.track[3];
    mt->mode = SEQ_MODE_MULTI;
    assert(mt->lane_note[0] == 36 && mt->lane_note[1] == 38);
    /* steps hold lane numbers; several lanes can hit at once, up to 4 */
    assert(seq_step_toggle_mode(&mt->pat, SEQ_MODE_MULTI, 0, 0) == 1);
    assert(seq_step_toggle_mode(&mt->pat, SEQ_MODE_MULTI, 0, 2) == 1);
    assert(seq_step_toggle_mode(&mt->pat, SEQ_MODE_MULTI, 4, 1) == 1);
    run(&s, 100);
    int hit0 = 0, hit4 = 0;
    for (int i = 0; i < nev; i++) {
        if (!ev[i].on || ev[i].track != 3) continue;
        if (ev[i].tick == 0) hit0 |= ev[i].note == 36 ? 1 : ev[i].note == 42 ? 2 : 4;
        if (ev[i].tick == 96) hit4 |= ev[i].note == 38 ? 1 : 4;
    }
    assert(hit0 == 3 && hit4 == 1);
    /* retargeting a lane re-pitches what is on it */
    fresh(&s);
    s.track[3].mode = SEQ_MODE_MULTI;
    s.track[3].lane_note[0] = 40;
    seq_step_toggle_mode(&s.track[3].pat, SEQ_MODE_MULTI, 0, 0);
    run(&s, 2);
    assert(nev == 1 && ev[0].note == 40);
    /* a stored value that is not a lane never sounds */
    fresh(&s);
    s.track[3].mode = SEQ_MODE_MULTI;
    seq_step_toggle(&s.track[3].pat, 0, 60);
    run(&s, 30);
    assert(nev == 0);
    /* range fill works on lanes */
    fresh(&s);
    assert(seq_range_fill_mode(&s.track[3].pat, SEQ_MODE_MULTI, 0, 7, 1, &rm) == 8 && !rm);

    /* ---- stochastic ---- */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_STOCH;
    assert(s.track[0].stoch.density == 60 && s.track[0].stoch.mutate == 30);
    s.track[0].stoch = (seq_stoch_t){100, 60, 72, SEQ_W_FLAT, 100};     /* C4-C5, every step new, no rests */
    s.scale_mask = 0xAB5; s.scale_root = 0;                             /* C major */
    run(&s, 96 * 40);
    int hist[128] = {0}, total = 0;
    for (int i = 0; i < nev; i++) {
        if (!ev[i].on || ev[i].track != 0) continue;
        assert(ev[i].note >= 60 && ev[i].note <= 72);
        assert((0xAB5 >> (ev[i].note % 12)) & 1);                       /* only C major tones */
        hist[ev[i].note]++; total++;
    }
    assert(total > 100);
    assert(hist[61] == 0 && hist[63] == 0 && hist[66] == 0 && hist[68] == 0 && hist[70] == 0);
    assert(hist[60] > 0 && hist[64] > 0 && hist[67] > 0 && hist[72] > 0);
    /* the scale follows root and mask */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_STOCH;
    s.track[0].stoch = (seq_stoch_t){100, 48, 59, SEQ_W_FLAT, 100};
    s.scale_mask = 0x5AD; s.scale_root = 2;     /* a mask passes pitch classes as they are: D minor pentatonic-ish */
    run(&s, 96 * 20);
    for (int i = 0; i < nev; i++) if (ev[i].on) assert((0x5AD >> (ev[i].note % 12)) & 1);
    /* density 0 is silence */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_STOCH;
    s.track[0].stoch = (seq_stoch_t){0, 48, 72, SEQ_W_FLAT, 100};
    run(&s, 96 * 10);
    assert(nev == 0);
    /* mutate 0 keeps the pattern exactly as edited */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_STOCH;
    s.track[0].stoch = (seq_stoch_t){100, 48, 72, SEQ_W_FLAT, 0};
    seq_step_toggle_mode(&s.track[0].pat, SEQ_MODE_STOCH, 0, 50);
    seq_pattern_t snap = s.track[0].pat;
    run(&s, 96 * 20);
    assert(memcmp(&snap, &s.track[0].pat, sizeof(snap)) == 0);
    for (int i = 0; i < nev; i++) if (ev[i].on) assert(ev[i].note == 50);
    /* a partial mutate changes some steps but not all */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_STOCH;
    s.track[0].stoch = (seq_stoch_t){100, 48, 72, SEQ_W_FLAT, 30};
    seq_stoch_fill(&s, 0);
    snap = s.track[0].pat;
    run(&s, 96 * 4);                           /* one pass over 16 steps */
    int changed = 0;
    for (int i = 0; i < 16; i++) changed += memcmp(&snap.steps[i], &s.track[0].pat.steps[i], sizeof(seq_step_t)) != 0;
    assert(changed > 0 && changed < 16);
    /* a range with no scale tone gives nothing, not a crash */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_STOCH;
    s.scale_mask = 0x001;                       /* only C */
    s.track[0].stoch = (seq_stoch_t){100, 61, 71, SEQ_W_FLAT, 100};
    run(&s, 96 * 4);
    assert(nev == 0);
    /* low above high is swapped */
    fresh(&s);
    s.track[0].mode = SEQ_MODE_STOCH;
    s.track[0].stoch = (seq_stoch_t){100, 72, 60, SEQ_W_FLAT, 100};
    run(&s, 96 * 4);
    assert(nev > 0);
    for (int i = 0; i < nev; i++) if (ev[i].on) assert(ev[i].note >= 60 && ev[i].note <= 72);
    /* ROOT weights favour the root; WALK stays close to the last note */
    int roots[2] = {0, 0};
    for (int w = 0; w < 2; w++) {
        fresh(&s);
        s.track[0].mode = SEQ_MODE_STOCH;
        s.track[0].stoch = (seq_stoch_t){100, 60, 71, w ? SEQ_W_ROOT : SEQ_W_FLAT, 100};
        run(&s, 96 * 100);
        for (int i = 0; i < nev; i++) roots[w] += ev[i].on && ev[i].note == 60;
    }
    assert(roots[1] > roots[0] * 2);
    fresh(&s);
    s.track[0].mode = SEQ_MODE_STOCH;
    s.track[0].stoch = (seq_stoch_t){100, 36, 84, SEQ_W_WALK, 100};
    s.track[0].stoch_last = 60;
    run(&s, 96 * 50);
    long jump = 0; int prev = -1, cnt = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on) { if (prev >= 0) { jump += ev[i].note > prev ? ev[i].note - prev : prev - ev[i].note; cnt++; } prev = ev[i].note; }
    assert(cnt > 100 && jump / cnt < 12);           /* flat over 48 semitones would average ~16 */
    /* other modes never change their pattern */
    fresh(&s);
    seq_step_toggle_mode(&s.track[0].pat, SEQ_MODE_MONO, 2, 64);
    snap = s.track[0].pat;
    run(&s, 96 * 8);
    assert(memcmp(&snap, &s.track[0].pat, sizeof(snap)) == 0);

    /* ---- matriceal ---- */
    fresh(&s);
    seq_track_t *xt = &s.track[0];
    xt->mode = SEQ_MODE_MATRIX;
    s.scale_mask = 0xAB5; s.scale_root = 0;                         /* C major, base C3 */
    seq_matrix_default(&xt->mx);
    run(&s, 24 * 4);
    int n_on = 0, first[8];
    for (int i = 0; i < nev; i++) if (ev[i].on) { if (n_on < 8) first[n_on] = ev[i].note; n_on++; }
    assert(n_on == 4 && first[0] == 48 && first[1] == 52 && first[2] == 55 && first[3] == 52);   /* degrees 0 2 4 2 */
    assert(ev[0].tick == 0 && ev[1].tick == 12 && ev[2].tick == 24);            /* gate level 2 = 12 ticks */
    /* velocity and gate levels */
    fresh(&s);
    xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX;
    memset(&xt->mx, 0, sizeof(xt->mx));
    for (int k = 0; k < SEQ_MX; k++) { xt->mx.len[k] = 1; xt->mx.speed[k] = 3; }
    xt->mx.cell[MX_INTERVAL][0] = 3; xt->mx.cell[MX_VELOCITY][0] = 7; xt->mx.cell[MX_GATE][0] = 3; xt->mx.cell[MX_PROB][0] = 7;
    uint8_t seen_vel = 0;
    run(&s, 2);
    (void)seen_vel;
    assert(nev == 1 && ev[0].note == 48);
    run(&s, 40);
    assert(nev == 3 && ev[1].tick == 18 && !ev[1].on && ev[2].tick == 24 && ev[2].on);               /* gate level 3 = 18 ticks */
    /* polyrhythm: NOTE len 3 against INTERVAL len 2 repeats every 6 events */
    fresh(&s);
    xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX;
    seq_matrix_default(&xt->mx);
    xt->mx.len[MX_NOTE] = 3; xt->mx.cell[MX_NOTE][0] = 0; xt->mx.cell[MX_NOTE][1] = 1; xt->mx.cell[MX_NOTE][2] = 2;
    xt->mx.len[MX_INTERVAL] = 2; xt->mx.cell[MX_INTERVAL][0] = 3; xt->mx.cell[MX_INTERVAL][1] = 4;
    run(&s, 24 * 12);
    int expect[12] = {48, 52, 52, 50, 50, 53, 48, 52, 52, 50, 50, 53};
    int kk = 0;
    for (int i = 0; i < nev; i++) if (ev[i].on) assert(kk < 12 && ev[i].note == expect[kk++]);
    assert(kk == 12);
    /* negative shifts go below the base, in scale */
    fresh(&s);
    xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX;
    seq_matrix_default(&xt->mx);
    xt->mx.cell[MX_NOTE][0] = 0; xt->mx.cell[MX_INTERVAL][0] = 2; xt->mx.len[MX_INTERVAL] = 16;   /* degree -1 */
    run(&s, 2);
    assert(ev[0].note == 47);                                        /* B below C3 */
    /* speed: x2 doubles the events, /2 halves them */
    for (int sp = 0; sp < 2; sp++) {
        fresh(&s);
        xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX;
        seq_matrix_default(&xt->mx);
        xt->mx.speed[MX_NOTE] = sp ? 2 : 5;
        run(&s, 96);
        int c = 0;
        for (int i = 0; i < nev; i++) c += ev[i].on;
        assert(c == (sp ? 2 : 8));
    }
    /* the scale and the root are followed */
    fresh(&s);
    xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX;
    seq_matrix_default(&xt->mx);
    s.scale_mask = 0x2A5; s.scale_root = 2;                          /* D minor pentatonic: D F G A C */
    xt->mx.cell[MX_NOTE][0] = 2;                                     /* degree 2 = G */
    xt->mx.len[MX_NOTE] = 1;
    run(&s, 2);
    assert(ev[0].note == 43);                                        /* base 48: the root D at or below it is D2 (38), degree 2 = G = 38+5 */
    assert(seq_mx_root_note(&s, 0) == 38);
    /* prob 0 is silence; muted is silence */
    fresh(&s);
    xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX;
    seq_matrix_default(&xt->mx);
    for (int i = 0; i < 16; i++) xt->mx.cell[MX_PROB][i] = 0;
    run(&s, 96 * 8);
    assert(nev == 0);
    fresh(&s);
    xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX; xt->muted = true;
    run(&s, 96);
    assert(nev == 0);
    /* a middle probability sounds some of the time */
    fresh(&s);
    xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX;
    seq_matrix_default(&xt->mx);
    for (int i = 0; i < 16; i++) xt->mx.cell[MX_PROB][i] = 4;        /* 60 % */
    run(&s, 24 * 400);
    int sounded = 0;
    for (int i = 0; i < nev; i++) sounded += ev[i].on;
    assert(sounded > 160 && sounded < 320);
    /* the index helper follows length and speed */
    fresh(&s);
    xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX;
    seq_matrix_default(&xt->mx);
    xt->mx.len[MX_VELOCITY] = 4; xt->mx.speed[MX_VELOCITY] = 2;      /* /2: a cell every 48 ticks */
    run(&s, 48 * 5);
    assert(seq_mx_index(&s, 0, MX_VELOCITY) == 1 && seq_mx_index(&s, 0, MX_NOTE) == (48 * 5 / 24) % 16);
    /* Random fill: density, notes per step and velocity follow the settings */
    {
        static const uint8_t pool[8] = {0, 1, 2, 3, 4, 5, 6, 7};
        seq_pattern_t p = s.track[0].pat;
        p.length = 64;
        seq_rnd_t r = {0, 8, 90, 100};
        seq_random_fill(&s, &p, &r, pool, 8);
        for (int i = 0; i < 64; i++) {
            assert(seq_step_empty(&p.steps[i]));
        }
        r.density = 100;
        int most = 0;
        for (int roll = 0; roll < 20; roll++) {
            seq_random_fill(&s, &p, &r, pool, 8);
            for (int i = 0; i < 64; i++) {
                int count = 0;
                unsigned seen = 0;
                for (int k = 0; k < SEQ_POLY; k++) {
                    uint8_t v = p.steps[i].note[k];
                    if (v != SEQ_NOTE_NONE) {
                        assert(v < 8 && !(seen & (1u << v)));
                        seen |= 1u << v;
                        count++;
                    }
                }
                assert(count >= 1 && p.steps[i].vel >= 90 && p.steps[i].vel <= 100);
                most = count > most ? count : most;
            }
        }
        assert(most == 8);
    }

    /* A lane rhythm rewrites its own lane only */
    {
        seq_pattern_t p = s.track[0].pat;
        seq_pattern_clear(&p);
        p.length = 16;
        seq_step_toggle(&p, 0, 2);              /* another lane */
        seq_step_toggle(&p, 1, 0);              /* a hit that the rhythm drops */
        bool hits[4] = {true, false, false, false};
        seq_lane_rhythm(&p, 0, hits, 4);
        for (int i = 0; i < 16; i++) {
            int lane0 = 0, lane2 = 0;
            for (int k = 0; k < SEQ_POLY; k++) {
                lane0 += p.steps[i].note[k] == 0;
                lane2 += p.steps[i].note[k] == 2;
            }
            assert(lane0 == (i % 4 == 0) && lane2 == (i == 0));
        }
    }

    /* Repeat: hits spread over the length, the track waits; accumulator: the notes climb the scale */
    {
        static seq_t a;
        fresh(&a);
        seq_pattern_t *p = &a.track[0].pat;
        p->length = 2;
        seq_step_toggle(p, 0, 60);
        seq_step_toggle(p, 1, 72);
        p->steps[0].rep = SEQ_REP_MAKE(4, 2, 0);
        p->steps[0].acc = 1;
        a.track[0].accum = (seq_accum_t){2, -2, SEQ_ACC_WRAP, SEQ_ACC_ALL};
        static const int want[10] = {60, 62, 64, 57, 72, 59, 60, 62, 64, 72};
        static const int when[10] = {0, 12, 24, 36, 48, 72, 84, 96, 108, 120};
        run(&a, 144);
        int k = 0;
        for (int i = 0; i < nev; i++) {
            if (ev[i].on) {
                assert(k < 10 && ev[i].note == want[k] && ev[i].tick == when[k]);
                k++;
            }
        }
        assert(k == 10);
        /* the other modes of the limit */
        static const struct { uint8_t mode; int8_t total[6]; } lim[] = {
            {SEQ_ACC_WRAP, {2, -1, 1, -2, 0, 2}}, {SEQ_ACC_CLIP, {2, -2, 0, 2, -2, 0}},
            {SEQ_ACC_BOUNCE, {2, 0, -2, 0, 2, 0}}, {SEQ_ACC_HOLD, {2, 2, 2, 2, 2, 2}},
        };
        for (int m = 0; m < 4; m++) {
            p->length = 1;
            p->steps[0].rep = 0;
            p->steps[0].acc = 2;
            a.track[0].accum = (seq_accum_t){2, -2, lim[m].mode, SEQ_ACC_ALL};
            seq_reset(&a);
            for (int k = 0; k < 6; k++) {
                for (int e = 0; e < SEQ_STEP_TICKS; e++) {
                    seq_tick(&a);
                }
                assert(a.track[0].acc_total[0] == lim[m].total[k]);
            }
        }
    }

    /* A muted Multi lane is silent; the others play */
    {
        static seq_t a;
        fresh(&a);
        a.track[0].mode = SEQ_MODE_MULTI;
        seq_step_toggle(&a.track[0].pat, 0, 0);
        seq_step_toggle(&a.track[0].pat, 0, 2);
        a.track[0].lane_mute = 1;
        run(&a, 1);
        assert(nev == 1 && ev[0].note == a.track[0].lane_note[2]);
    }

    /* Lanes of their own length, solo, and level */
    {
        static seq_t a;
        fresh(&a);
        a.track[0].mode = SEQ_MODE_MULTI;
        a.track[0].pat.length = 4;
        seq_step_toggle(&a.track[0].pat, 0, 0);     /* lane 0 on step 0, loops every 4 */
        seq_step_toggle(&a.track[0].pat, 0, 1);     /* lane 1 on step 0, loops every 3 */
        a.track[0].lane_len[1] = 3;
        a.track[0].lane_trim[1] = -50;
        run(&a, 12 * SEQ_STEP_TICKS);
        int n0 = a.track[0].lane_note[0], n1 = a.track[0].lane_note[1], c0 = 0, c1 = 0;
        for (int i = 0; i < nev; i++) {
            if (!ev[i].on) {
                continue;
            }
            int step = ev[i].tick / SEQ_STEP_TICKS;
            if (ev[i].note == n0) { assert(step % 4 == 0); c0++; }
            if (ev[i].note == n1) { assert(step % 3 == 0); c1++; }
        }
        assert(c0 == 3 && c1 == 4);
        a.track[0].lane_solo = 2;
        seq_reset(&a);
        nev = now = 0;
        run(&a, 1);
        assert(nev >= 1);
        for (int i = 0; i < nev; i++) {
            assert(!ev[i].on || ev[i].note == n1);
        }
        assert(a.track[0].voice[0].vel == 50);
    }

    /* Domino: each trigger, and each repeat of one, moves the note sequence on; ratchets do not */
    {
        static seq_t d;
        fresh(&d);
        seq_track_t *tk = &d.track[0];
        tk->mode = SEQ_MODE_DOMINO;
        tk->pat.length = 4;
        seq_dom_toggle_trig(&tk->pat, 0);
        seq_dom_toggle_trig(&tk->pat, 2);
        assert(seq_dom_toggle_note(&tk->pat, 0, 60) == 1);
        assert(seq_dom_toggle_note(&tk->pat, 1, 62) == 1);
        assert(seq_dom_toggle_note(&tk->pat, 2, 64) == 1);
        tk->lane_len[0] = 3;
        run(&d, 12 * SEQ_STEP_TICKS);                   /* three passes: six triggers */
        static const int want[6] = {60, 62, 64, 60, 62, 64};
        int n = 0;
        for (int i = 0; i < nev; i++) {
            if (ev[i].on) {
                assert(n < 6 && ev[i].note == want[n] && ev[i].tick / SEQ_STEP_TICKS == 2 * n);
                n++;
            }
        }
        assert(n == 6 && seq_dom_trig(&tk->pat.steps[0]) && !seq_dom_trig(&tk->pat.steps[1]));
        tk->pat.steps[0].rep = SEQ_REP_MAKE(2, 1, 0);   /* two hits: two notes */
        tk->pat.steps[2].rat = SEQ_RAT_MAKE(2, 0);      /* two ratchet hits: the same note twice */
        seq_reset(&d);
        nev = now = 0;
        run(&d, 4 * SEQ_STEP_TICKS);
        static const int want2[4] = {60, 62, 64, 64};
        n = 0;
        for (int i = 0; i < nev; i++) {
            if (ev[i].on) {
                assert(n < 4 && ev[i].note == want2[n]);
                n++;
            }
        }
        assert(n == 4);
        /* transposing leaves the trigger marks alone */
        assert(seq_pattern_transpose(&tk->pat, -12) && seq_dom_trig(&tk->pat.steps[0]) && tk->pat.steps[0].note[0] == 48);
    }

    /* Saga: the stages play in turn, each for its own time; muted ones are silent but take theirs */
    {
        static seq_t g;
        fresh(&g);
        seq_track_t *tk = &g.track[0];
        tk->mode = SEQ_MODE_SAGA;
        static const int at[3] = {0, 5, 40}, dur[3] = {2, 3, 1};
        for (int i = 0; i < 3; i++) {
            seq_saga_add(&tk->pat, at[i]);
            seq_saga_set_dur(&tk->pat.steps[at[i]], dur[i]);
            assert(seq_dom_toggle_note(&tk->pat, at[i], (uint8_t)(60 + i)) == 1);
        }
        assert(seq_saga_total(&tk->pat) == 6);
        seq_saga_mute(&tk->pat, 5);
        run(&g, 12 * SEQ_STEP_TICKS);                  /* two passes */
        static const int note[4] = {60, 62, 60, 62}, step[4] = {0, 5, 6, 11};
        int n = 0, off = -1;
        for (int i = 0; i < nev; i++) {
            if (ev[i].on) {
                assert(n < 4 && ev[i].note == note[n] && ev[i].tick == step[n] * SEQ_STEP_TICKS);
                n++;
            } else if (off < 0) {
                off = ev[i].tick;
            }
        }
        assert(n == 4 && off == SEQ_STEP_TICKS);        /* half of a two-step stage */
        tk->pat.steps[0].rep = SEQ_REP_MAKE(2, 1, 0);   /* two hits spread over the stage */
        seq_reset(&g);
        nev = now = 0;
        run(&g, 2 * SEQ_STEP_TICKS);
        n = 0;
        for (int i = 0; i < nev; i++) {
            if (ev[i].on) {
                assert(ev[i].note == 60 && ev[i].tick == n * SEQ_STEP_TICKS);
                n++;
            }
        }
        assert(n == 2);
        for (int i = 0; i < 3; i++) {
            seq_saga_delete(&tk->pat, at[i]);
        }
        seq_reset(&g);
        nev = now = 0;
        run(&g, 4 * SEQ_STEP_TICKS);                    /* no stage: nothing, and no trouble */
        assert(nev == 0);
    }

    /* Domino and Saga keep their marks and chords through a pattern switch */
    {
        static seq_t a;
        static seq_bank_t bank;
        fresh(&a);
        a.bank = &bank;
        a.track[0].mode = SEQ_MODE_DOMINO;
        a.track[1].mode = SEQ_MODE_SAGA;
        seq_dom_toggle_trig(&a.track[0].pat, 5);
        seq_dom_toggle_note(&a.track[0].pat, 0, 60);
        seq_dom_toggle_note(&a.track[0].pat, 0, 64);
        seq_saga_add(&a.track[1].pat, 9);
        seq_saga_set_dur(&a.track[1].pat.steps[9], 30);
        assert(seq_pattern_select(&a, 1) && seq_pattern_select(&a, 0));
        assert(seq_dom_trig(&a.track[0].pat.steps[5]) && a.track[0].pat.steps[0].note[1] == 64);
        assert(seq_saga_on(&a.track[1].pat.steps[9]) && seq_saga_dur(&a.track[1].pat.steps[9]) == 30);
    }

    /* Drift: lanes play in the scale on their own channels, never a semitone apart; a seed always sounds the same */
    {
        static seq_t a;
        static ev_t first[64];
        int count = 0;
        for (int round = 0; round < 2; round++) {
            fresh(&a);
            a.track[0].mode = SEQ_MODE_DRIFT;
            run(&a, 64 * 4 * SEQ_STEP_TICKS);
            assert(nev > 8);
            for (int i = 0; i < nev; i++) {
                assert(!ev[i].on || (0xAB5 >> (ev[i].note % 12) & 1));
            }
            for (int v = 0; v < SEQ_LANES; v++) {
                for (int w = 0; w < v; w++) {
                    const seq_voice_t *x = &a.track[0].voice[v], *y = &a.track[0].voice[w];
                    assert(!x->remaining || !y->remaining || (x->ch != y->ch && abs(x->note - y->note) % 12 != 1));
                }
            }
            if (round == 0) {
                count = nev < 64 ? nev : 64;
                memcpy(first, ev, sizeof(first));
            } else {
                for (int i = 0; i < count; i++) {
                    assert(ev[i].note == first[i].note && ev[i].tick == first[i].tick && ev[i].on == first[i].on);
                }
            }
        }
        /* a lane's own choices: every second beat, always, the chord's root only, one velocity */
        fresh(&a);
        a.track[0].mode = SEQ_MODE_DRIFT;
        for (int i = 0; i < SEQ_LANES; i++) {
            seq_dlane_t one;
            seq_drift_lane_get(&a.track[0].pat, i, &one);
            one.on = i == 1;
            one.rate = 2;
            one.chance = 21;
            one.len = 5;
            one.notes = SEQ_DRIFT_ROOT;
            one.vary = 1;
            seq_drift_lane_set(&a.track[0].pat, i, &one);
        }
        seq_drift_t still;
        seq_drift_get(&a.track[0].pat, &still);
        still.change = 0;                               /* a chord lasts 8 bars: the first is the home chord */
        seq_drift_set(&a.track[0].pat, &still);
        run(&a, 8 * 4 * 4 * SEQ_STEP_TICKS);
        int ons = 0, first_on = -1, last_on = -1, vel = a.track[0].voice[1].vel;
        for (int i = 0; i < nev; i++) {
            if (ev[i].on) {
                assert(ev[i].note % 12 == 0);
                assert(last_on < 0 || ev[i].tick - last_on == 2 * 4 * SEQ_STEP_TICKS);
                first_on = first_on < 0 ? ev[i].tick : first_on;
                last_on = ev[i].tick;
                ons++;
            } else {
                assert(ev[i].tick - last_on == 4 * SEQ_STEP_TICKS);      /* half of two beats */
            }
        }
        assert(ons >= 15 && first_on >= 0 && vel > 0);

        seq_dlane_t l;
        for (int i = 0; i < SEQ_LANES; i++) {
            seq_drift_lane_get(&a.track[0].pat, i, &l);
            l.on = 0;
            seq_drift_lane_set(&a.track[0].pat, i, &l);
        }
        seq_reset(&a);
        nev = now = 0;
        run(&a, 32 * 4 * SEQ_STEP_TICKS);
        assert(nev == 0);
    }

    /* randomize stays inside the levels */
    seq_mx_randomize(&s, 0, MX_NOTE);
    for (int i = 0; i < 16; i++) assert(seq_mx_clean(MX_NOTE, xt->mx.cell[MX_NOTE][i]) == xt->mx.cell[MX_NOTE][i]);
    assert(strcmp(seq_mx_speed_name(3), "x1") == 0 && seq_mx_period(7) == 6);

    /* NOTE octaves: a whole scale octave above, in degrees of the scale */
    fresh(&s);
    xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX;
    seq_matrix_default(&xt->mx);
    xt->mx.len[MX_NOTE] = 1;
    xt->mx.cell[MX_NOTE][0] = 0 | 1 << 3;                            /* degree 0, one octave up */
    s.scale_mask = 0xAB5; s.scale_root = 0;
    run(&s, 2);
    assert(ev[0].note == 60);                                        /* C major: 7 degrees = 12 semitones */
    fresh(&s);
    xt = &s.track[0]; xt->mode = SEQ_MODE_MATRIX;
    seq_matrix_default(&xt->mx);
    xt->mx.len[MX_NOTE] = 1;
    xt->mx.cell[MX_NOTE][0] = 2 | 2 << 3;                            /* degree 2, two octaves up */
    s.scale_mask = 0x295; s.scale_root = 0;                          /* C major pentatonic: 5 degrees = an octave */
    run(&s, 2);
    assert(ev[0].note == 48 + 4 + 24);                               /* degree 2 of C D E G A is E (+4), plus two octaves */
    assert(seq_mx_clean(MX_NOTE, 0x7F) == (7 | 2 << 3 | 0x60) && seq_mx_clean(MX_VELOCITY, 0x7F) == 7 && seq_mx_clean(MX_NOTE, 5) == 5);
    seq_mx_randomize(&s, 0, MX_NOTE);
    for (int i = 0; i < 16; i++) assert((xt->mx.cell[MX_NOTE][i] & 7) < 8 && (xt->mx.cell[MX_NOTE][i] >> 3) <= 1);

    puts("seq tests passed");
    return 0;
}

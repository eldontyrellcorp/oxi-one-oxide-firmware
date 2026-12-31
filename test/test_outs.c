/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of the CV / gate assignment data: gcc -Wall -Isrc test/test_outs.c src/seq.c -o test/test_outs */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "seq.h"

static void on(void *c, int t, uint8_t n, uint8_t v) { (void)c; (void)t; (void)n; (void)v; }
static void off(void *c, int t, uint8_t n) { (void)c; (void)t; (void)n; }

int main(void)
{
    seq_t s;
    seq_init(&s, (seq_io_t){on, off, 0, 0, 0});

    /* the factory routing: output n follows track n, pitch and gate */
    for (int o = 0; o < SEQ_TRACKS; o++) {
        assert(s.cvo[o].src == o && s.cvo[o].mode == SEQ_CVM_PITCH && s.cvo[o].b == 24);
        assert(s.gto[o].src == o && s.gto[o].mode == SEQ_GTM_GATE && s.gto[o].a == SEQ_GK_GATE && s.gto[o].b == 10);
        assert(seq_out_is_default(&s.cvo[o], false, o) && seq_out_is_default(&s.gto[o], true, o));
    }
    assert(!seq_out_is_default(&s.cvo[1], false, 2));
    s.cvo[2].mode = SEQ_CVM_VEL;
    assert(!seq_out_is_default(&s.cvo[2], false, 2));

    /* the defaults of each mode */
    seq_out_t o;
    seq_out_default(&o, false, SEQ_CVM_ENV, 3);
    assert(o.src == 3 && o.mode == SEQ_CVM_ENV && o.a == 10 && o.b == 30);
    seq_out_default(&o, true, SEQ_GTM_CLOCK, 9);
    assert(o.src == 0 && o.mode == SEQ_GTM_CLOCK && o.a == 2);
    seq_out_default(&o, true, SEQ_GTM_ACCENT, 1);
    assert(o.a == 100);
    seq_out_default(&o, true, SEQ_GTM_THRESH, 1);
    assert(o.a == 0 && o.b == 50);

    /* normalise clamps anything into range, and replaces a mode that does not exist */
    o = (seq_out_t){200, 77, 200, 200, 200};
    seq_out_normalise(&o, false);
    assert(o.src == 0 && o.mode == SEQ_CVM_PITCH && o.b == 24);
    o = (seq_out_t){3, SEQ_CVM_PITCH, 9, 200, 7};
    seq_out_normalise(&o, false);
    assert(o.src == 3 && o.a == 0 && o.b == 24 && o.c == 0);
    o = (seq_out_t){3, SEQ_CVM_ENV, 200, 150, 5};
    seq_out_normalise(&o, false);
    assert(o.a == 99 && o.b == 99 && o.c == 0);
    o = (seq_out_t){3, SEQ_GTM_GATE, 9, 0, 40};
    seq_out_normalise(&o, true);
    assert(o.a == SEQ_GK_GATE && o.b == 1 && o.c == 0);
    o = (seq_out_t){3, SEQ_GTM_ACCENT, 0, 9, 8};
    seq_out_normalise(&o, true);
    assert(o.a == 1 && o.b == 0 && o.c == 8);
    o = (seq_out_t){3, SEQ_GTM_THRESH, 99, 250, 4};
    seq_out_normalise(&o, true);
    assert(o.a == 0 && o.b == 100 && o.c == 0);

    /* pitch voltages: 1 V/oct and 1.2 V/oct, 0 V at C2 (note 36) */
    assert(seq_pitch_mv(0, 36) == 0 && seq_pitch_mv(0, 48) == 1000 && seq_pitch_mv(0, 24) == -1000 && seq_pitch_mv(0, 37) == 83);
    assert(seq_pitch_mv(1, 36) == 0 && seq_pitch_mv(1, 48) == 1200 && seq_pitch_mv(1, 24) == -1200);

    /* envelope times grow from 1 ms to about 2 s */
    assert(seq_env_ms(0) == 1 && seq_env_ms(10) == 21 && seq_env_ms(99) > 1900 && seq_env_ms(99) < 2100 && seq_env_ms(500) == seq_env_ms(99));
    int prev = 0;
    for (int a = 0; a <= 99; a++) { assert(seq_env_ms(a) >= prev); prev = seq_env_ms(a); }

    /* modulation sources: the LFO, the last lock, the lanes */
    assert(seq_modsrc_value(&s, 0, 0) == 0);
    s.track[0].lfo.on = true;
    assert(seq_modsrc_value(&s, 0, 0) >= 0 && seq_modsrc_value(&s, 0, 0) <= 1000);
    assert(seq_modsrc_value(&s, 0, 1) == 0);
    s.track[0].lock_val = 127;
    assert(seq_modsrc_value(&s, 0, 1) == 1000);
    s.track[0].mv[2] = 640;
    assert(seq_modsrc_value(&s, 0, 2 + 2) == 640 && seq_modsrc_value(&s, 0, 2) == 0);
    s.track[0].mmuted[2] = true;
    assert(seq_modsrc_value(&s, 0, 4) == 0);
    assert(!strcmp(seq_cv_mode_label(SEQ_CVM_ENV), "ENVELOPE") && !strcmp(seq_gate_mode_label(SEQ_GTM_THRESH), "THRESH") && !strcmp(seq_modsrc_label(5), "LANE4"));

    puts("test_outs: ok");
    return 0;
}

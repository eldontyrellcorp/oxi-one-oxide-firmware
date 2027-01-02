/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "seq.h"

#include <stdio.h>
#include <string.h>

uint32_t seq_random(seq_t *s)
{
    uint32_t x = s->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return s->rng = x;
}

void seq_pattern_clear(seq_pattern_t *p)
{
    memset(p->steps, 0, sizeof(p->steps));
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        memset(p->steps[i].note, SEQ_NOTE_NONE, SEQ_POLY);
        p->steps[i].vel = 100;
        p->steps[i].gate = 12;
        p->steps[i].prob = 100;
        p->steps[i].rat = 0;
        p->steps[i].lock = SEQ_LOCK_NONE;
    }
}

void seq_accum_default(seq_accum_t *a) { *a = (seq_accum_t){12, -12, SEQ_ACC_WRAP, SEQ_ACC_ALL}; }

void seq_accum_clean(seq_accum_t *a)
{
    a->hi = (int8_t)(a->hi < 0 ? 0 : a->hi > SEQ_ACC_MAX ? SEQ_ACC_MAX : a->hi);
    a->lo = (int8_t)(a->lo > 0 ? 0 : a->lo < -SEQ_ACC_MAX ? -SEQ_ACC_MAX : a->lo);
    a->mode = a->mode < SEQ_ACC_MODES ? a->mode : SEQ_ACC_WRAP;
    a->trig = a->trig < SEQ_ACC_TRIGS ? a->trig : SEQ_ACC_ALL;
}

bool seq_rep_applies(int mode) { return mode == SEQ_MODE_MONO || mode == SEQ_MODE_CHORD || mode == SEQ_MODE_POLY || mode == SEQ_MODE_DOMINO || mode == SEQ_MODE_SAGA; }

int seq_dom_len(const seq_track_t *tr)
{
    int n = tr->lane_len[0];
    return n < 1 || n > SEQ_DOM_STEPS ? SEQ_DOM_STEPS : n;
}

bool seq_dom_trig(const seq_step_t *st) { return st->note[SEQ_DOM_SLOT] == SEQ_DOM_TRIG; }

void seq_dom_toggle_trig(seq_pattern_t *p, int step)
{
    seq_step_t *st = &p->steps[step];
    if (seq_dom_trig(st)) {
        st->note[SEQ_DOM_SLOT] = SEQ_NOTE_NONE;
        return;
    }
    if (seq_step_empty(st)) {
        st->vel = p->def_vel;
        st->gate = p->def_gate;
        st->prob = 100;
    }
    st->note[SEQ_DOM_SLOT] = SEQ_DOM_TRIG;
}

int seq_dom_toggle_note(seq_pattern_t *p, int step, uint8_t note)
{
    seq_step_t *st = &p->steps[step];
    int free = -1;
    for (int i = 0; i < SEQ_DOM_NOTES; i++) {
        if (st->note[i] == note) {
            st->note[i] = SEQ_NOTE_NONE;
            return -1;
        }
        if (st->note[i] > 127 && free < 0) {
            free = i;
        }
    }
    if (free < 0) {
        return 0;
    }
    if (seq_step_empty(st)) {                   /* its trigger settings, for when one is switched on */
        st->vel = p->def_vel;
        st->gate = p->def_gate;
        st->prob = 100;
    }
    st->note[free] = note;
    return 1;
}

/* Accumulators back to zero, any repeat chain dropped. */
static void accum_reset(seq_track_t *tr)
{
    memset(tr->acc_total, 0, sizeof(tr->acc_total));
    memset(tr->acc_down, 0, sizeof(tr->acc_down));
    tr->hold = 0;
    tr->rep_left = 0;
}

void seq_mod_data_default(seq_mdata_t *d)
{
    d->len = 16;
    d->div = SEQ_DIV_DEFAULT;
    memset(d->val, 0, sizeof(d->val));
}

void seq_mod_route_default(seq_mroute_t *r, int lane)
{
    static const uint8_t cc[SEQ_MODL] = {74, 71, 1, 10};
    *r = (seq_mroute_t){SEQ_MT_OFF, cc[lane % SEQ_MODL], 0, 127, 0, 0, {{SEQ_MD_OFF, 100, 0}, {SEQ_MD_OFF, 100, 0}}};
}

static void mod_init(seq_track_t *tr)
{
    for (int l = 0; l < SEQ_MODL; l++) {
        seq_mod_route_default(&tr->mroute[l], l);
        seq_mod_data_default(&tr->mdata[l]);
        tr->mmuted[l] = false;
        tr->mlast[l] = -1;
        tr->mlive[l] = -1;
        tr->mlive_step[l] = -1;
        tr->mv[l] = 0;
    }
}

void seq_init(seq_t *s, seq_io_t io)
{
    memset(s, 0, sizeof(*s));
    s->io = io;
    s->swing = 50;
    for (int o = 0; o < SEQ_TRACKS; o++) {
        seq_out_default(&s->cvo[o], false, SEQ_CVM_PITCH, o);
        seq_out_default(&s->gto[o], true, SEQ_GTM_GATE, o);
    }
    s->rng = 0x2545F491u;
    s->scale_mask = 0xAB5;         /* C major until told otherwise */
    s->scale_root = 0;
    seq_perf_reset(s);
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_pattern_t *p = &s->track[t].pat;
        seq_pattern_clear(p);
        p->length = 16;
        p->dir = SEQ_FWD;
        p->def_vel = 100;
        p->def_gate = 12;
        s->track[t].mode = SEQ_MODE_MONO;
        s->track[t].stoch = (seq_stoch_t){60, 48, 72, SEQ_W_FLAT, 30};
        s->track[t].stoch_last = 60;
        seq_matrix_default(&s->track[t].mx);
        s->track[t].mx_base = 48;
        seq_arp_default(&s->track[t].arp);
        seq_lfo_default(&s->track[t].lfo);
        s->track[t].div = SEQ_DIV_DEFAULT;
        s->track[t].lfo_cc = -1;
        s->track[t].lock_cc = 74;
        seq_accum_default(&s->track[t].accum);
        s->track[t].bank_msb = s->track[t].bank_lsb = s->track[t].program = SEQ_PC_OFF;
        s->track[t].lock_val = -1;
        static const uint8_t gm[SEQ_LANES] = {36, 38, 42, 46, 39, 41, 45, 49};   /* kick, snare, hats, clap, toms, crash */
        memcpy(s->track[t].lane_note, gm, SEQ_LANES);
        mod_init(&s->track[t]);
    }
    seq_song_default(&s->song);
    s->opts = (seq_opts_t){2, 1, 1};
    seq_reset(s);
}

static void release_voices(seq_t *s, int t)
{
    seq_track_t *tr = &s->track[t];
    for (int v = 0; v < SEQ_POLY; v++) {
        if (tr->voice[v].remaining) {
            tr->voice[v].remaining = 0;
            tr->out_ch = tr->voice[v].ch;
            s->io.note_off(s->io.ctx, t, tr->voice[v].note);
            tr->out_ch = 0;
        }
        tr->voice[v].delay = 0;         /* a strummed note that never started just doesn't */
    }
}

void seq_release_track(seq_t *s, int t)
{
    release_voices(s, t);
    s->track[t].arp_run = 0;
    s->track[t].rat_left = 0;
    s->track[t].rep_left = 0;
}

void seq_release_all(seq_t *s)
{
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_release_track(s, t);
    }
}

void seq_reset(seq_t *s)
{
    seq_release_all(s);
    s->song_pos = -1;
    s->song_left = 0;
    s->song_end = false;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        s->track[t].restart = false;
        s->track[t].lock_val = -1;
        s->track[t].lfo_cc = -1;
        s->track[t].cycle = 0;                      /* the trig conditions count from the start */
        s->track[t].cstep = 0;
        s->track[t].looped = false;
        s->track[t].cond_ok = false;
        s->track[t].hn = 0;                         /* the harmonizer waits for the chord to play again */
        for (int l = 0; l < SEQ_MODL; l++) {
            s->track[t].mlast[l] = -1;              /* the lanes send their first value again */
            s->track[t].mlive[l] = -1;
        }
        s->track[t].pos = -1;
        s->track[t].ppos = -1;
        s->track[t].dom_next = 0;
        s->track[t].dom_shown = -1;
        s->track[t].back = false;
        s->track[t].pending = false;
        accum_reset(&s->track[t]);
    }
    s->phase = 0;
    s->slot = 0;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        s->perf.cyc_start[t] = 0;                   /* the Perform play/stop cycles start over with the transport */
    }
}

bool seq_step_empty(const seq_step_t *st)
{
    for (int i = 0; i < SEQ_POLY; i++) {
        if (st->note[i] != SEQ_NOTE_NONE) {
            return false;
        }
    }
    return true;
}

bool seq_mark_ok(int slot, uint8_t v)
{
    return (slot == SEQ_DOM_SLOT && (v == SEQ_DOM_TRIG || v == SEQ_SAGA_MUTED))
           || (slot == SEQ_SAGA_DUR_SLOT && v > 0x80 && v <= 0x80 + SEQ_SAGA_DUR_MAX)
           || (slot == SEQ_SAGA_RAND_SLOT && v > 0x80 && v <= 0x80 + SEQ_SAGA_RAND_MAX);
}

bool seq_saga_on(const seq_step_t *st) { return st->note[SEQ_DOM_SLOT] == SEQ_DOM_TRIG || st->note[SEQ_DOM_SLOT] == SEQ_SAGA_MUTED; }
bool seq_saga_muted(const seq_step_t *st) { return st->note[SEQ_DOM_SLOT] == SEQ_SAGA_MUTED; }

int seq_saga_dur(const seq_step_t *st)
{
    uint8_t v = st->note[SEQ_SAGA_DUR_SLOT];
    return seq_mark_ok(SEQ_SAGA_DUR_SLOT, v) ? v - 0x80 : 1;
}

int seq_saga_rand(const seq_step_t *st)
{
    uint8_t v = st->note[SEQ_SAGA_RAND_SLOT];
    return seq_mark_ok(SEQ_SAGA_RAND_SLOT, v) ? v - 0x80 : 0;
}

void seq_saga_set_dur(seq_step_t *st, int steps)
{
    steps = steps < 1 ? 1 : steps > SEQ_SAGA_DUR_MAX ? SEQ_SAGA_DUR_MAX : steps;
    st->note[SEQ_SAGA_DUR_SLOT] = (uint8_t)(0x80 + steps);
}

void seq_saga_set_rand(seq_step_t *st, int range)
{
    range = range < 0 ? 0 : range > SEQ_SAGA_RAND_MAX ? SEQ_SAGA_RAND_MAX : range;
    st->note[SEQ_SAGA_RAND_SLOT] = range ? (uint8_t)(0x80 + range) : SEQ_NOTE_NONE;
}

void seq_saga_add(seq_pattern_t *p, int stage)
{
    seq_step_t *st = &p->steps[stage];
    memset(st->note + SEQ_DOM_NOTES, SEQ_NOTE_NONE, SEQ_POLY - SEQ_DOM_NOTES);
    st->note[SEQ_DOM_SLOT] = SEQ_DOM_TRIG;
    seq_saga_set_dur(st, 4);
    st->vel = p->def_vel;
    st->gate = 50;                      /* percent of the stage */
    st->prob = 100;
    st->rat = st->rep = 0;
    st->acc = 0;
    st->lock = SEQ_LOCK_NONE;
}

void seq_saga_delete(seq_pattern_t *p, int stage)
{
    seq_step_t *st = &p->steps[stage];
    memset(st, 0, sizeof(*st));
    memset(st->note, SEQ_NOTE_NONE, SEQ_POLY);
    st->vel = 100;
    st->gate = 12;
    st->prob = 100;
    st->lock = SEQ_LOCK_NONE;
}

void seq_saga_mute(seq_pattern_t *p, int stage)
{
    seq_step_t *st = &p->steps[stage];
    if (seq_saga_on(st)) {
        st->note[SEQ_DOM_SLOT] = seq_saga_muted(st) ? SEQ_DOM_TRIG : SEQ_SAGA_MUTED;
    }
}

int seq_saga_total(const seq_pattern_t *p)
{
    int n = 0;
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        n += seq_saga_on(&p->steps[i]) ? seq_saga_dur(&p->steps[i]) : 0;
    }
    return n;
}

int seq_step_notes(const seq_step_t *st, int mode, uint8_t out[SEQ_POLY])
{
    int n = 0;
    for (int i = 0; i < (mode == SEQ_MODE_DOMINO || mode == SEQ_MODE_SAGA ? SEQ_DOM_NOTES : SEQ_POLY); i++) {
        if (st->note[i] <= 127) {               /* free slots and Domino's trigger mark are not notes */
            out[n++] = st->note[i];
            if (mode == SEQ_MODE_MONO || mode == SEQ_MODE_CHORD || mode == SEQ_MODE_STOCH) {
                break;                  /* mono and chord: only the first stored note counts */
            }
        }
    }
    return n;
}

static const struct { const char *name; uint8_t n; uint8_t iv[SEQ_POLY]; } chord_table[SEQ_CHORD_TYPES] = {
    {"MAJ", 3, {0, 4, 7}},      {"MIN", 3, {0, 3, 7}},      {"SUS2", 3, {0, 2, 7}},
    {"SUS4", 3, {0, 5, 7}},     {"DIM", 3, {0, 3, 6}},      {"AUG", 3, {0, 4, 8}},
    {"MAJ7", 4, {0, 4, 7, 11}}, {"MIN7", 4, {0, 3, 7, 10}}, {"DOM7", 4, {0, 4, 7, 10}},
    {"M7B5", 4, {0, 3, 6, 10}}, {"6", 4, {0, 4, 7, 9}},     {"M6", 4, {0, 3, 7, 9}},
    {"ADD9", 4, {0, 4, 7, 14}},
};

const char *seq_chord_name(int type)
{
    return chord_table[type < 0 || type >= SEQ_CHORD_TYPES ? 0 : type].name;
}

static void sort_notes(int *a, int n)
{
    for (int i = 1; i < n; i++) {
        for (int j = i; j > 0 && a[j] < a[j - 1]; j--) {
            int t = a[j]; a[j] = a[j - 1]; a[j - 1] = t;
        }
    }
}

int seq_chord_notes(uint8_t root, const seq_chord_t *c, uint8_t out[SEQ_POLY])
{
    int type = c->type < SEQ_CHORD_TYPES ? c->type : 0;
    int n = chord_table[type].n;
    int a[SEQ_POLY];
    for (int i = 0; i < n; i++) {
        a[i] = root + chord_table[type].iv[i];
    }
    int inv = c->voicing < SEQ_VOICINGS ? c->voicing : 0;
    for (int k = 0; k < inv; k++) {             /* an inversion lifts the lowest note an octave */
        sort_notes(a, n);
        a[0] += 12;
    }
    sort_notes(a, n);
    int spread = c->spread < SEQ_SPREADS ? c->spread : 0;
    for (int i = 1; i < n; i++) {
        if (spread == 1 && i == 1) a[i] += 12;              /* open 1: the 2nd tone up an octave */
        if (spread == 2 && (i & 1)) a[i] += 12;             /* open 2: the 2nd and 4th */
        if (spread == 3) a[i] += 12 * i;                    /* wide: one more octave per tone */
    }
    sort_notes(a, n);
    int count = 0;
    for (int i = 0; i < n; i++) {
        if (a[i] >= 0 && a[i] <= 127) {
            out[count++] = (uint8_t)a[i];
        }
    }
    return count;
}

int seq_step_find(const seq_step_t *st, uint8_t note)
{
    for (int i = 0; i < SEQ_POLY; i++) {
        if (st->note[i] == note) {
            return i;
        }
    }
    return -1;
}

void seq_lane_rhythm(seq_pattern_t *p, int lane, const bool *hits, int n)
{
    for (int i = 0; i < p->length && n > 0; i++) {
        bool has = false;
        for (int k = 0; k < SEQ_POLY; k++) {
            has |= p->steps[i].note[k] == lane;
        }
        if (has != hits[i % n]) {
            seq_step_toggle(p, i, (uint8_t)lane);
        }
    }
}

int seq_step_toggle_mode(seq_pattern_t *p, int mode, int step, uint8_t note)
{
    if (mode == SEQ_MODE_POLY || mode == SEQ_MODE_MULTI) {
        return seq_step_toggle(p, step, note);
    }
    seq_step_t *st = &p->steps[step];
    uint8_t cur[SEQ_POLY];
    int n = seq_step_notes(st, mode, cur);
    if (n == 1 && cur[0] == note) {
        memset(st->note, SEQ_NOTE_NONE, SEQ_POLY);          /* the same note again: clear the step */
        return -1;
    }
    if (n == 0) {
        st->vel = p->def_vel;
        st->gate = p->def_gate;
        st->prob = 100;
    }
    memset(st->note, SEQ_NOTE_NONE, SEQ_POLY);
    st->note[0] = note;
    return 1;
}

int seq_step_toggle(seq_pattern_t *p, int step, uint8_t note)
{
    seq_step_t *st = &p->steps[step];
    int i = seq_step_find(st, note);
    if (i >= 0) {
        st->note[i] = SEQ_NOTE_NONE;
        return -1;
    }
    bool was_empty = seq_step_empty(st);
    i = seq_step_find(st, SEQ_NOTE_NONE);
    if (i < 0) {
        return 0;
    }
    if (was_empty) {
        st->vel = p->def_vel;
        st->gate = p->def_gate;
        st->prob = 100;
    }
    st->note[i] = note;
    return 1;
}

int seq_step_put(seq_pattern_t *p, int mode, int step, uint8_t note)
{
    if (step < 0 || step >= p->length) {
        return 0;
    }
    seq_step_t *st = &p->steps[step];
    if (mode == SEQ_MODE_POLY || mode == SEQ_MODE_MULTI) {
        return seq_step_find(st, note) >= 0 ? 0 : seq_step_toggle(p, step, note) > 0 ? 1 : 0;
    }
    uint8_t cur[SEQ_POLY];
    if (seq_step_notes(st, mode, cur) == 1 && cur[0] == note) {
        return 0;                                           /* already there: playing it twice doesn't clear it */
    }
    return seq_step_toggle_mode(p, mode, step, note) > 0 ? 1 : 0;
}

int seq_range_fill(seq_pattern_t *p, int a, int b, uint8_t note, bool *removed)
{
    return seq_range_fill_mode(p, SEQ_MODE_POLY, a, b, note, removed);
}

static bool step_has(const seq_pattern_t *p, int mode, int step, uint8_t note)
{
    uint8_t n[SEQ_POLY];
    int c = seq_step_notes(&p->steps[step], mode, n);
    for (int i = 0; i < c; i++) {
        if (n[i] == note) {
            return true;
        }
    }
    return false;
}

int seq_range_fill_mode(seq_pattern_t *p, int mode, int a, int b, uint8_t note, bool *removed)
{
    if (a > b) {
        int t = a; a = b; b = t;
    }
    if (a < 0) a = 0;
    if (b >= SEQ_MAX_STEPS) b = SEQ_MAX_STEPS - 1;
    bool erase = step_has(p, mode, a, note) && step_has(p, mode, b, note);
    int changed = 0;
    for (int i = a; i <= b; i++) {
        bool has = step_has(p, mode, i, note);
        if (erase == has && seq_step_toggle_mode(p, mode, i, note) != 0) {
            changed++;
        }
    }
    *removed = erase;
    return changed;
}

bool seq_pattern_transpose(seq_pattern_t *p, int semitones)
{
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        for (int n = 0; n < SEQ_POLY; n++) {
            int note = p->steps[i].note[n];
            if (note <= 127 && (note + semitones < 0 || note + semitones > 127)) {
                return false;
            }
        }
    }
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        for (int n = 0; n < SEQ_POLY; n++) {
            if (p->steps[i].note[n] <= 127) {
                p->steps[i].note[n] = (uint8_t)(p->steps[i].note[n] + semitones);
            }
        }
    }
    return true;
}

bool seq_page_transpose(seq_pattern_t *p, int page, int semitones)
{
    if (page < 0 || page >= SEQ_PAGES) {
        return false;
    }
    int first = page * SEQ_PAGE_STEPS;
    for (int i = first; i < first + SEQ_PAGE_STEPS; i++) {
        for (int n = 0; n < SEQ_POLY; n++) {
            int note = p->steps[i].note[n];
            if (note <= 127 && (note + semitones < 0 || note + semitones > 127)) {
                return false;
            }
        }
    }
    for (int i = first; i < first + SEQ_PAGE_STEPS; i++) {
        for (int n = 0; n < SEQ_POLY; n++) {
            if (p->steps[i].note[n] <= 127) {
                p->steps[i].note[n] = (uint8_t)(p->steps[i].note[n] + semitones);
            }
        }
    }
    return true;
}

void seq_page_copy(const seq_pattern_t *p, int page, seq_page_t *out)
{
    memcpy(out->steps, &p->steps[page * SEQ_PAGE_STEPS], sizeof(out->steps));
}

void seq_page_paste(seq_pattern_t *p, int page, const seq_page_t *in)
{
    memcpy(&p->steps[page * SEQ_PAGE_STEPS], in->steps, sizeof(in->steps));
}

bool seq_page_has_notes(const seq_pattern_t *p, int page)
{
    for (int i = 0; i < SEQ_PAGE_STEPS; i++) {
        if (!seq_step_empty(&p->steps[page * SEQ_PAGE_STEPS + i])) {
            return true;
        }
    }
    return false;
}

bool seq_page_duplicate(seq_pattern_t *p, int page)
{
    if (page < 0 || page + 1 >= SEQ_PAGES) {
        return false;
    }
    seq_page_t tmp;
    seq_page_copy(p, page, &tmp);
    seq_page_paste(p, page + 1, &tmp);
    if (p->length < (page + 2) * SEQ_PAGE_STEPS) {
        p->length = (uint8_t)((page + 2) * SEQ_PAGE_STEPS);
    }
    return true;
}

/* ------------------------------------------------------------ division and song */

static const uint8_t div_periods[SEQ_DIVS] = {192, 96, 48, 32, 24, 16, 12, 8};   /* "1/2" is 192 */
static const char *const div_names[SEQ_DIVS] = {"1/2", "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T"};

int seq_gate_ticks(uint8_t gate, int period)
{
    if (gate <= SEQ_GATE_TICKS_MAX) {
        return gate < 1 ? 1 : gate;
    }
    return (int)((gate > SEQ_GATE_MAX ? SEQ_GATE_MAX : gate) - 92) * period;
}

uint8_t seq_gate_from_ticks(int ticks, int period)
{
    if (ticks <= SEQ_GATE_TICKS_MAX) {
        return (uint8_t)(ticks < 1 ? 1 : ticks);
    }
    int steps = (ticks + period / 2) / (period > 0 ? period : 24);
    steps = steps < 5 ? 5 : steps > SEQ_GATE_MAX - 92 ? SEQ_GATE_MAX - 92 : steps;
    return (uint8_t)(92 + steps);
}

uint8_t seq_gate_step(uint8_t gate, int d, bool fast)
{
    int g = gate < 1 ? 1 : gate > SEQ_GATE_MAX ? SEQ_GATE_MAX : gate;
    for (; d > 0; d--) {
        g = g < SEQ_GATE_TICKS_MAX ? (g + (fast ? 8 : 2) > SEQ_GATE_TICKS_MAX ? SEQ_GATE_TICKS_MAX : g + (fast ? 8 : 2))
                                    : (g + (fast ? 8 : 1) > SEQ_GATE_MAX ? SEQ_GATE_MAX : g + (fast ? 8 : 1));
    }
    for (; d < 0; d++) {
        g = g > SEQ_GATE_TICKS_MAX + 1 ? (g - (fast ? 8 : 1) < SEQ_GATE_TICKS_MAX + 1 ? SEQ_GATE_TICKS_MAX + 1 : g - (fast ? 8 : 1))
          : g == SEQ_GATE_TICKS_MAX + 1 ? SEQ_GATE_TICKS_MAX
                                        : (g - (fast ? 8 : 2) < 1 ? 1 : g - (fast ? 8 : 2));
    }
    return (uint8_t)g;
}

void seq_gate_text(uint8_t gate, char out[9])
{
    if (gate <= SEQ_GATE_TICKS_MAX) {
        snprintf(out, 9, "%d", gate < 1 ? 1 : gate);
    } else {
        snprintf(out, 9, "%dST", (gate > SEQ_GATE_MAX ? SEQ_GATE_MAX : gate) - 92);
    }
}

int seq_div_period(int d) { return d >= 0 && d < SEQ_DIVS ? (div_periods[d] ? div_periods[d] : 192) : 24; }
const char *seq_div_name(int d) { return div_names[d >= 0 && d < SEQ_DIVS ? d : SEQ_DIV_DEFAULT]; }

void seq_song_default(seq_song_t *g)
{
    memset(g, 0, sizeof(*g));
    for (int i = 0; i < SEQ_SONG_MAX; i++) {
        g->e[i].bars = 4;
        g->e[i].page = SEQ_SONG_ALL;
    }
}

void seq_song_restart(seq_t *s)
{
    s->song_pos = -1;
    s->song_left = 0;
    s->song_end = false;
}

/* The playing section's transpose, 0 when no song plays. */
static int song_transpose(const seq_t *s)
{
    if (s->song.on && s->song_pos >= 0 && s->song_pos < s->song.len) {
        int v = s->song.e[s->song_pos].transpose;
        return v < -12 ? -12 : v > 12 ? 12 : v;
    }
    return 0;
}


/* ---------------------------------------------------------------- the performance layer */

void seq_perf_reset(seq_t *s)
{
    memset(&s->perf, 0, sizeof(s->perf));
    s->perf.m_gate = 100;
    s->perf.m_dens = 100;
    s->perf.cyc_unit = SEQ_CYC_UNIT_DEFAULT;
    s->perf.rnd_range = 1;
    s->perf.queued = -1;
}

bool seq_perf_neutral(const seq_t *s)
{
    const seq_perf_t *p = &s->perf;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        if (p->retrig[t] || p->cyc[t] || p->rnd[t]) {
            return false;
        }
    }
    return !p->mute && !p->solo && !p->fx && !p->fx2 && !p->latch && !p->transpose && !p->m_transpose && p->m_gate == 100 && p->m_dens == 100 &&
           !p->m_hum && p->queued < 0;
}

void seq_cycle_ratio(int r, int *play, int *stop)
{
    static const uint8_t pl[SEQ_CYC_RATIOS + 1] = {1, 1, 2, 3, 1, 1}, st[SEQ_CYC_RATIOS + 1] = {1, 1, 1, 1, 2, 3};
    r = r < 1 || r > SEQ_CYC_RATIOS ? 1 : r;
    *play = pl[r];
    *stop = st[r];
}

int seq_cycle_unit_ticks(int unit)
{
    static const uint16_t ticks[SEQ_CYC_UNITS] = {12, 24, 48, 96, 192, 384, 768, 1536};
    return ticks[unit < 0 || unit >= SEQ_CYC_UNITS ? SEQ_CYC_UNIT_DEFAULT : unit];
}

void seq_cycle_set(seq_t *s, int t, int ratio)
{
    s->perf.cyc[t] = (uint8_t)(ratio < 0 || ratio > SEQ_CYC_RATIOS ? 0 : ratio);
    uint32_t u = (uint32_t)seq_cycle_unit_ticks(s->perf.cyc_unit);
    uint32_t e = s->slot * SEQ_STEP_TICKS + s->phase;
    s->perf.cyc_start[t] = (e + u - 1) / u * u;
}

/* True while track t's play/stop cycle is in its stop part. */
static bool cycle_stopped(const seq_t *s, int t)
{
    int ratio = s->perf.cyc[t];
    if (!ratio) {
        return false;
    }
    uint32_t e = s->slot * SEQ_STEP_TICKS + s->phase;
    if (e < s->perf.cyc_start[t]) {
        return false;
    }
    int p, q;
    seq_cycle_ratio(ratio, &p, &q);
    uint32_t u = (uint32_t)seq_cycle_unit_ticks(s->perf.cyc_unit);
    return (e - s->perf.cyc_start[t]) % ((uint32_t)(p + q) * u) >= (uint32_t)p * u;
}

bool seq_perf_muted(const seq_t *s, int t)
{
    return cycle_stopped(s, t) || (s->perf.fx & SEQ_PF_KILL) || ((s->perf.mute >> t) & 1) || (s->perf.solo && !((s->perf.solo >> t) & 1));
}

static bool silent(const seq_t *s, const seq_track_t *tr, int t)
{
    return tr->muted || seq_perf_muted(s, t);
}

/* A track's step length now, with the half / double speed pads. */
static int tperiod(const seq_t *s, const seq_track_t *tr)
{
    int p = seq_div_period(tr->div);
    int fx = s->perf.fx & (SEQ_PF_HALF | SEQ_PF_DOUBLE);
    if (fx == SEQ_PF_HALF) {
        return p * 2 > 384 ? 384 : p * 2;
    }
    if (fx == SEQ_PF_DOUBLE) {
        return p / 2 < 3 ? 3 : p / 2;
    }
    return p;
}

/* A matrix's cell length now, with the half / double speed pads. */
static int mxperiod(const seq_t *s, int speed)
{
    int p = seq_mx_period(speed);
    int fx = s->perf.fx & (SEQ_PF_HALF | SEQ_PF_DOUBLE);
    return fx == SEQ_PF_HALF ? p * 2 : fx == SEQ_PF_DOUBLE ? (p / 2 < 2 ? 2 : p / 2) : p;
}

static int perf_transpose(const seq_t *s)
{
    return s->perf.transpose + s->perf.m_transpose;
}

/* The Scatter pad: an octave down, none or an octave up for the note event about to play. */
static int perf_scatter(seq_t *s)
{
    return (s->perf.fx & SEQ_PF_SCATTER) ? ((int)(seq_random(s) % 3) - 1) * 12 : 0;
}

/* The Accent / Fade pads: all velocities x1.5 (to 127) or x0.5. */
static int perf_vel(const seq_t *s, int vel)
{
    if (s->perf.fx & SEQ_PF_ACCENT) {
        vel = vel * 3 / 2;
        return vel > 127 ? 127 : vel;
    }
    if (s->perf.fx & SEQ_PF_FADE) {
        vel /= 2;
        return vel < 1 ? 1 : vel;
    }
    return vel;
}

/* The steps a track plays right now: all of them, or the section's page of them. */
static void play_window(const seq_t *s, const seq_track_t *tr, int *lo, int *hi)
{
    *lo = 0;
    *hi = tr->pat.length - 1;
    if (s->song.on && s->song_pos >= 0 && s->song_pos < s->song.len) {
        int page = s->song.e[s->song_pos].page;
        if (page < SEQ_SONG_ALL && page * SEQ_PAGE_STEPS < tr->pat.length) {   /* a short track just keeps looping */
            *lo = page * SEQ_PAGE_STEPS;
            *hi = *lo + SEQ_PAGE_STEPS - 1 < tr->pat.length - 1 ? *lo + SEQ_PAGE_STEPS - 1 : tr->pat.length - 1;
        }
    }
}

/* ---------------------------------------------------------------- patterns */

#ifdef __arm__
#define SEQ_CCM __attribute__((section(".ccmram")))
#else
#define SEQ_CCM
#endif
static uint8_t pat_tmp_a[SEQ_PAT_MAX] SEQ_CCM;

static int mod_len(const seq_mdata_t *d) { return d->len < 1 ? 1 : d->len > SEQ_MOD_STEPS ? SEQ_MOD_STEPS : d->len; }

static bool mod_blank(const seq_mdata_t *d)
{
    if (d->len != 16 || d->div != SEQ_DIV_DEFAULT) {
        return false;
    }
    for (int i = 0; i < SEQ_MOD_STEPS; i++) {
        if (d->val[i]) {
            return false;
        }
    }
    return true;
}

/* A track's modulation lanes that are not blank: a map byte, then each lane's length, division and values. */
static unsigned mod_pack(const seq_track_t *tr, uint8_t *out)
{
    unsigned n = 1;
    uint8_t map = 0;
    for (int l = 0; l < SEQ_MODL; l++) {
        if (!mod_blank(&tr->mdata[l])) {
            map |= (uint8_t)(1u << l);
            out[n++] = (uint8_t)mod_len(&tr->mdata[l]);
            out[n++] = tr->mdata[l].div;
            memcpy(out + n, tr->mdata[l].val, (size_t)mod_len(&tr->mdata[l]));
            n += (unsigned)mod_len(&tr->mdata[l]);
        }
    }
    out[0] = map;
    return n;
}

/* The opposite, from `avail` bytes (in NULL: all lanes blank). Returns the bytes used, or -1 when the data does not make sense. */
static int mod_unpack(seq_track_t *tr, const uint8_t *in, unsigned avail)
{
    unsigned n = 0;
    uint8_t map = 0;
    if (in) {
        if (avail < 1 || (in[0] & 0xF0)) {
            return -1;
        }
        map = in[n++];
    }
    for (int l = 0; l < SEQ_MODL; l++) {
        seq_mdata_t *d = &tr->mdata[l];
        seq_mod_data_default(d);
        if ((map >> l) & 1) {
            if (n + 2 > avail || in[n] < 1 || in[n] > SEQ_MOD_STEPS || n + 2 + in[n] > avail) {
                return -1;
            }
            d->len = in[n++];
            d->div = in[n] < SEQ_DIVS ? in[n] : SEQ_DIV_DEFAULT; n++;
            for (int i = 0; i < d->len; i++) {
                d->val[i] = in[n++] & 127;
            }
        }
    }
    return (int)n;
}

unsigned seq_mod_pack(const seq_t *s, uint8_t *out)
{
    unsigned n = 0;
    bool any = false;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        for (int l = 0; l < SEQ_MODL; l++) {
            any |= !mod_blank(&s->track[t].mdata[l]);
        }
    }
    if (!any) {
        return 0;
    }
    for (int t = 0; t < SEQ_TRACKS; t++) {
        n += mod_pack(&s->track[t], out + n);
    }
    return n;
}

bool seq_mod_unpack(seq_t *s, const uint8_t *in, unsigned len)
{
    unsigned n = 0;
    if (len == 0) {
        in = NULL;
    }
    for (int t = 0; t < SEQ_TRACKS; t++) {
        int u = mod_unpack(&s->track[t], in ? in + n : NULL, len - n);
        if (u < 0) {
            for (int k = 0; k < SEQ_TRACKS; k++) {
                mod_unpack(&s->track[k], NULL, 0);
            }
            return false;
        }
        n += (unsigned)u;
    }
    return n == len;
}

static bool step_blank(const seq_step_t *st)
{
    if (st->lock != SEQ_LOCK_NONE) {
        return false;
    }
    for (int i = 0; i < SEQ_POLY; i++) {
        if (st->note[i] != SEQ_NOTE_NONE) {
            return false;
        }
    }
    return true;
}

/*
 * One packed pattern, per track: flags (1 = four notes per step, 2 = a matrix follows) | length dir def_vel def_gate |
 * a 64-bit map of the steps that are not blank | for each of those: 4 notes (or 1), vel gate prob rat lock |
 * the matrix (5 x 16 cells, 5 lengths, 5 speeds) if flagged. Blank steps come back as a fresh step.
 */
unsigned seq_pattern_pack(const seq_t *s, uint8_t *out)
{
    unsigned n = 0;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        const seq_track_t *tr = &s->track[t];
        const seq_pattern_t *p = &tr->pat;
        bool poly = tr->mode == SEQ_MODE_POLY || tr->mode == SEQ_MODE_MULTI
                    || tr->mode == SEQ_MODE_DOMINO || tr->mode == SEQ_MODE_SAGA || tr->mode == SEQ_MODE_DRIFT;
        bool mx = tr->mode == SEQ_MODE_MATRIX;
        uint8_t lanes = 0;
        for (int l = 0; l < SEQ_MODL; l++) {
            lanes |= (uint8_t)(!mod_blank(&tr->mdata[l]) << l);
        }
        bool wide = false;                          /* a step with more than 4 notes: 8 notes a step instead of 4 */
        for (int i = 0; poly && i < SEQ_MAX_STEPS; i++) {
            for (int k = SEQ_POLY_V3; k < SEQ_POLY; k++) {
                wide |= p->steps[i].note[k] != SEQ_NOTE_NONE;
            }
        }
        bool extra = false;                         /* a step with a repeat or an accumulator: two more bytes a step */
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            extra |= !step_blank(&p->steps[i]) && (p->steps[i].rep || p->steps[i].acc);
        }
        out[n++] = (uint8_t)((poly ? 1 : 0) | (mx ? 2 : 0) | (lanes ? 4 : 0) | (wide ? 8 : 0) | (extra ? 16 : 0));
        out[n++] = p->length;
        out[n++] = p->dir;
        out[n++] = p->def_vel;
        out[n++] = p->def_gate;
        uint8_t *map = out + n;
        memset(map, 0, 8);
        n += 8;
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            const seq_step_t *st = &p->steps[i];
            if (step_blank(st)) {
                continue;
            }
            map[i >> 3] |= (uint8_t)(1u << (i & 7));
            for (int k = 0; k < (poly ? (wide ? SEQ_POLY : SEQ_POLY_V3) : 1); k++) {
                out[n++] = st->note[k];
            }
            out[n++] = st->vel;
            out[n++] = st->gate;
            out[n++] = st->prob;
            out[n++] = st->rat;
            out[n++] = st->lock;
            if (extra) {
                out[n++] = st->rep;
                out[n++] = (uint8_t)st->acc;
            }
        }
        if (mx) {
            memcpy(out + n, tr->mx.cell, sizeof(tr->mx.cell)); n += sizeof(tr->mx.cell);
            memcpy(out + n, tr->mx.len, SEQ_MX); n += SEQ_MX;
            memcpy(out + n, tr->mx.speed, SEQ_MX); n += SEQ_MX;
        }
        if (lanes) {
            n += mod_pack(tr, out + n);
        }
    }
    return n;
}

#define PAT_MX_BYTES (SEQ_MX * SEQ_MX_CELLS + 2 * SEQ_MX)

/* Does the packed pattern hold together (and does it hold any step)? */
static bool pat_walk(const uint8_t *in, unsigned len, bool *any, bool *rep)
{
    unsigned n = 0;
    bool used = false;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        if (n + 13 > len) {
            return false;
        }
        uint8_t flags = in[n];
        if ((flags & ~31u) || ((flags & 8) && !(flags & 1)) || in[n + 1] < 1 || in[n + 1] > SEQ_MAX_STEPS || in[n + 2] >= SEQ_DIR_COUNT) {
            return false;
        }
        unsigned steps = 0;
        for (int j = 0; j < 8; j++) {
            steps += (unsigned)__builtin_popcount(in[n + 5 + j]);
        }
        n += 13 + steps * (((flags & 1) ? ((flags & 8) ? SEQ_POLY : SEQ_POLY_V3) : 1u) + ((flags & 16) ? 7u : 5u)) + ((flags & 2) ? PAT_MX_BYTES : 0u);
        used |= steps > 0;
        if (rep && (flags & 16)) {
            *rep = true;
        }
        if (n > len) {
            return false;
        }
        if (flags & 4) {                                        /* the modulation lanes */
            if (n >= len || !(in[n] & 0x0F) || (in[n] & 0xF0)) {
                return false;
            }
            uint8_t map = in[n++];
            for (int l = 0; l < SEQ_MODL; l++) {
                if (!((map >> l) & 1)) {
                    continue;
                }
                if (n + 2 > len || in[n] < 1 || in[n] > SEQ_MOD_STEPS) {
                    return false;
                }
                n += 2u + in[n];
                if (n > len) {
                    return false;
                }
            }
            used = true;
        }
    }
    if (any) {
        *any = used;
    }
    return n == len;
}

bool seq_bank_uses_rep(const seq_bank_t *b)
{
    bool rep = false;
    for (int n = 0; n < SEQ_PATTERNS; n++) {
        if (b->len[n]) {
            pat_walk(b->data + b->off[n], b->len[n], NULL, &rep);
        }
    }
    return rep;
}

static void track_defaults(seq_track_t *tr)
{
    seq_pattern_clear(&tr->pat);
    tr->pat.length = 16;
    tr->pat.dir = SEQ_FWD;
    tr->pat.def_vel = 100;
    tr->pat.def_gate = 12;
    if (tr->mode == SEQ_MODE_MATRIX) {
        seq_matrix_default(&tr->mx);
    }
    for (int l = 0; l < SEQ_MODL; l++) {
        seq_mod_data_default(&tr->mdata[l]);
    }
}

bool seq_pattern_unpack(seq_t *s, const uint8_t *in, unsigned len)
{
    if (!pat_walk(in, len, NULL, NULL)) {
        return false;
    }
    unsigned n = 0;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_track_t *tr = &s->track[t];
        seq_pattern_t *p = &tr->pat;
        uint8_t flags = in[n++];
        bool poly = flags & 1;
        int nn = (flags & 8) ? SEQ_POLY : SEQ_POLY_V3;
        seq_pattern_clear(p);
        p->length = in[n++];
        p->dir = in[n++];
        p->def_vel = in[n] < 1 ? 1 : in[n] > 127 ? 127 : in[n]; n++;
        p->def_gate = in[n] < 1 ? 1 : in[n] > SEQ_GATE_MAX ? SEQ_GATE_MAX : in[n]; n++;
        const uint8_t *map = in + n;
        n += 8;
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            if (!((map[i >> 3] >> (i & 7)) & 1)) {
                continue;
            }
            seq_step_t *st = &p->steps[i];
            for (int k = 0; k < (poly ? nn : 1); k++) {
                uint8_t v = in[n++];
                st->note[k] = v > 127 && !seq_mark_ok(k, v) ? SEQ_NOTE_NONE : v;
            }
            st->vel = in[n] < 1 ? 1 : in[n] > 127 ? 127 : in[n]; n++;
            st->gate = in[n] < 1 ? 1 : in[n] > SEQ_GATE_MAX ? SEQ_GATE_MAX : in[n]; n++;
            st->prob = in[n] > SEQ_COND_MAX ? 100 : in[n]; n++;
            st->rat = seq_rat_clean(in[n++]);
            st->lock = in[n] > 127 ? SEQ_LOCK_NONE : in[n]; n++;
            if (flags & 16) {
                st->rep = in[n++];
                int a = (int8_t)in[n++];
                st->acc = (int8_t)(a < -SEQ_ACC_MAX ? -SEQ_ACC_MAX : a > SEQ_ACC_MAX ? SEQ_ACC_MAX : a);
            }
        }
        if (flags & 2) {
            memcpy(tr->mx.cell, in + n, sizeof(tr->mx.cell)); n += sizeof(tr->mx.cell);
            memcpy(tr->mx.len, in + n, SEQ_MX); n += SEQ_MX;
            memcpy(tr->mx.speed, in + n, SEQ_MX); n += SEQ_MX;
            for (int k = 0; k < SEQ_MX; k++) {
                for (int i = 0; i < SEQ_MX_CELLS; i++) {
                    tr->mx.cell[k][i] = seq_mx_clean(k, tr->mx.cell[k][i]);
                }
                tr->mx.len[k] = tr->mx.len[k] < 1 ? 1 : tr->mx.len[k] > SEQ_MX_CELLS ? SEQ_MX_CELLS : tr->mx.len[k];
                tr->mx.speed[k] &= 7;
            }
        } else if (tr->mode == SEQ_MODE_MATRIX) {
            seq_matrix_default(&tr->mx);
        }
        if (flags & 4) {
            n += (unsigned)mod_unpack(tr, in + n, len - n);
        } else {
            mod_unpack(tr, NULL, 0);
        }
    }
    return true;
}

void seq_bank_clear(seq_bank_t *b)
{
    memset(b->off, 0, sizeof(b->off));
    memset(b->len, 0, sizeof(b->len));
    b->used = 0;
}

bool seq_bank_valid(const seq_bank_t *b)
{
    if (b->used > SEQ_BANK_POOL) {
        return false;
    }
    for (int i = 0; i < SEQ_PATTERNS; i++) {
        if (b->len[i] && ((unsigned)b->off[i] + b->len[i] > b->used || !pat_walk(b->data + b->off[i], b->len[i], NULL, NULL))) {
            return false;
        }
        if (!b->len[i] && b->off[i]) {
            return false;
        }
    }
    return true;
}

static void bank_remove(seq_bank_t *b, int n)
{
    unsigned len = b->len[n], off = b->off[n];
    if (!len) {
        return;
    }
    memmove(b->data + off, b->data + off + len, (size_t)b->used - off - len);
    for (int i = 0; i < SEQ_PATTERNS; i++) {
        if (b->len[i] && b->off[i] > off) {
            b->off[i] = (uint16_t)(b->off[i] - len);
        }
    }
    b->used = (uint16_t)(b->used - len);
    b->len[n] = b->off[n] = 0;
}

static void bank_put(seq_bank_t *b, int n, const uint8_t *src, unsigned len)
{
    if (!len) {
        return;
    }
    memcpy(b->data + b->used, src, len);
    b->off[n] = b->used;
    b->len[n] = (uint16_t)len;
    b->used = (uint16_t)(b->used + len);
}

static void load_live(seq_t *s, const uint8_t *src, unsigned len)
{
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_release_track(s, t);
    }
    if (!len || !seq_pattern_unpack(s, src, len)) {
        for (int t = 0; t < SEQ_TRACKS; t++) {
            track_defaults(&s->track[t]);
        }
    }
    for (int t = 0; t < SEQ_TRACKS; t++) {
        accum_reset(&s->track[t]);
    }
    s->pattern_gen++;
}

bool seq_pattern_select(seq_t *s, int n)
{
    seq_bank_t *b = s->bank;
    if (n < 0 || n >= SEQ_PATTERNS) {
        return false;
    }
    if (n == s->pattern) {
        return true;
    }
    if (!b) {
        return false;
    }
    unsigned cur = seq_pattern_pack(s, pat_tmp_a);
    if ((unsigned)b->used - b->len[n] + cur > SEQ_BANK_POOL) {
        return false;
    }
    load_live(s, b->data + b->off[n], b->len[n]);     /* straight from the pool: the old pattern is already packed */
    bank_remove(b, n);
    bank_put(b, s->pattern, pat_tmp_a, cur);
    s->pattern = (uint8_t)n;
    return true;
}

bool seq_pattern_copy(seq_t *s, int from, int to)
{
    seq_bank_t *b = s->bank;
    if (from < 0 || from >= SEQ_PATTERNS || to < 0 || to >= SEQ_PATTERNS) {
        return false;
    }
    if (from == to) {
        return true;
    }
    if (!b) {
        return false;
    }
    unsigned len;
    if (from == s->pattern) {
        len = seq_pattern_pack(s, pat_tmp_a);
    } else {
        len = b->len[from];
        memcpy(pat_tmp_a, b->data + b->off[from], len);
    }
    if (to == s->pattern) {
        load_live(s, pat_tmp_a, len);
        return true;
    }
    if ((unsigned)b->used - b->len[to] + len > SEQ_BANK_POOL) {
        return false;
    }
    bank_remove(b, to);
    bank_put(b, to, pat_tmp_a, len);
    return true;
}

bool seq_pattern_wipe(seq_t *s, int n)
{
    if (n < 0 || n >= SEQ_PATTERNS) {
        return false;
    }
    if (n != s->pattern) {
        if (!s->bank) {
            return false;
        }
        bank_remove(s->bank, n);
        return true;
    }
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_release_track(s, t);
        seq_pattern_t *p = &s->track[t].pat;
        uint8_t len = p->length, dir = p->dir, vel = p->def_vel, gate = p->def_gate;
        seq_pattern_clear(p);
        p->length = len; p->dir = dir; p->def_vel = vel; p->def_gate = gate;
        for (int l = 0; l < SEQ_MODL; l++) {
            seq_mod_data_default(&s->track[t].mdata[l]);
        }
    }
    s->pattern_gen++;
    return true;
}

bool seq_pattern_used(const seq_t *s, int n)
{
    if (n == s->pattern) {
        for (int t = 0; t < SEQ_TRACKS; t++) {
            for (int i = 0; i < SEQ_MAX_STEPS; i++) {
                if (!step_blank(&s->track[t].pat.steps[i])) {
                    return true;
                }
            }
            for (int l = 0; l < SEQ_MODL; l++) {
                if (!mod_blank(&s->track[t].mdata[l])) {
                    return true;
                }
            }
        }
        return false;
    }
    if (!s->bank || n < 0 || n >= SEQ_PATTERNS || !s->bank->len[n]) {
        return false;
    }
    bool any = false;
    pat_walk(s->bank->data + s->bank->off[n], s->bank->len[n], &any, NULL);
    return any;
}

/* A new section: its mutes, and the tracks begin their page again. */
static void song_enter(seq_t *s, int pos)
{
    const seq_song_entry_t *e = &s->song.e[pos];
    s->song_pos = (int8_t)pos;
    s->song_left = e->bars < 1 ? 1 : e->bars;
    bool newpat = e->pat1 >= 1 && e->pat1 <= SEQ_PATTERNS && e->pat1 - 1 != s->pattern && seq_pattern_select(s, e->pat1 - 1);
    for (int t = 0; t < SEQ_TRACKS; t++) {
        bool mute = (e->mutes >> t) & 1;
        if (mute && !s->track[t].muted) {
            seq_release_track(s, t);
        }
        s->track[t].muted = mute;
        if (e->page < SEQ_SONG_ALL || newpat) {
            s->track[t].restart = true;
        }
    }
}

static void song_service(seq_t *s, uint32_t elapsed)
{
    if (!s->song.on || s->song.len == 0 || elapsed % SEQ_BAR_TICKS != 0) {
        return;
    }
    if (s->song_left == 0) {
        int next = 0;
        if (s->song_pos >= 0 && s->song_pos < s->song.len) {
            int j = s->song.e[s->song_pos].jump;
            next = j >= 1 && j <= s->song.len ? j - 1 : s->song_pos + 1;
        }
        if (next >= s->song.len) {
            if (s->song.once) {
                s->song_end = true;             /* the caller stops the transport */
                return;
            }
            next = 0;
        }
        song_enter(s, next);
    }
    s->song_left--;
}

/* SAGA: how many stages there are, and the one after tr->pos in the track's direction (-1 if there is none). */
static int saga_count(const seq_track_t *tr)
{
    int n = 0;
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        n += seq_saga_on(&tr->pat.steps[i]);
    }
    return n;
}

static int saga_next(seq_t *s, seq_track_t *tr)
{
    uint8_t at[SEQ_MAX_STEPS];
    int n = 0;
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        if (seq_saga_on(&tr->pat.steps[i])) {
            at[n++] = (uint8_t)i;
        }
    }
    bool fresh = tr->restart || tr->pos < 0;
    tr->restart = false;
    if (!n) {
        return -1;
    }
    int dir = tr->pat.dir;
    if ((s->perf.fx & SEQ_PF_REVERSE) && dir <= SEQ_REV) {
        dir = dir == SEQ_FWD ? SEQ_REV : SEQ_FWD;
    }
    if (dir == SEQ_RANDOM) {
        return at[seq_random(s) % (uint32_t)n];
    }
    int up = 0, down = n - 1;                       /* the first stage after the current one, and the last before it */
    while (up < n && at[up] <= tr->pos) {
        up++;
    }
    while (down >= 0 && at[down] >= tr->pos) {
        down--;
    }
    if (dir == SEQ_REV) {
        return fresh || down < 0 ? at[n - 1] : at[down];
    }
    if (dir == SEQ_PINGPONG) {
        if (fresh) {
            tr->back = false;
            return at[0];
        }
        if (!tr->back && up >= n) {
            tr->back = true;
        } else if (tr->back && down < 0) {
            tr->back = false;
        }
        return tr->back ? at[down < 0 ? 0 : down] : at[up >= n ? n - 1 : up];
    }
    return fresh || up >= n ? at[0] : at[up];
}

static int next_pos(seq_t *s, seq_track_t *tr)
{
    int len = tr->pat.length;
    int lo, hi;
    play_window(s, tr, &lo, &hi);
    int pos = tr->pos;
    if (pos >= len) {
        pos = len - 1;      /* the track was shortened while playing */
    }
    bool fresh = tr->restart || pos < lo || pos > hi;      /* before the first step, or outside the page */
    tr->restart = false;
    int n = hi - lo + 1;
    int dir = tr->pat.dir;
    if ((s->perf.fx & SEQ_PF_REVERSE) && dir <= SEQ_REV) {
        dir = dir == SEQ_FWD ? SEQ_REV : SEQ_FWD;
    }
    switch (dir) {
    case SEQ_REV:
        return fresh || pos <= lo ? hi : pos - 1;
    case SEQ_PINGPONG:
        if (fresh) {
            tr->back = false;
            return lo;
        }
        if (!tr->back) {
            if (pos + 1 > hi) {
                tr->back = true;
                return n > 1 ? pos - 1 : lo;
            }
            return pos + 1;
        }
        if (pos <= lo) {
            tr->back = false;
            return n > 1 ? lo + 1 : lo;
        }
        return pos - 1;
    case SEQ_RANDOM:
        return lo + (int)(seq_random(s) % (uint32_t)n);
    case SEQ_FWD:
    default:
        return fresh || pos >= hi ? lo : pos + 1;
    }
}

/* One note from low..high: only scale tones, shaped by the weights. -1 if the range holds none. */
static int pick_note(seq_t *s, int lo, int hi, int weights, int last);

static int stoch_pick(seq_t *s, seq_track_t *tr)
{
    return pick_note(s, tr->stoch.low, tr->stoch.high, tr->stoch.weights, tr->stoch_last);
}

static int pick_note(seq_t *s, int lo, int hi, int weights, int last)
{
    if (lo < 0) {
        lo = 0;
    }
    if (hi > 127) {
        hi = 127;
    }
    if (lo > hi) {
        int x = lo; lo = hi; hi = x;
    }
    uint32_t w[128], total = 0;
    for (int n = lo; n <= hi && n < 128; n++) {
        int pc = ((n - s->scale_root) % 12 + 12) % 12;
        uint32_t weight = 0;
        if (s->scale_mask & (1u << ((n % 12 + 12) % 12))) {
            weight = 1;
            if (weights == SEQ_W_ROOT) {          /* root and fifth, then thirds */
                weight = pc == 0 ? 8 : pc == 7 ? 5 : (pc == 3 || pc == 4) ? 3 : 1;
            } else if (weights == SEQ_W_WALK) {   /* near the last note */
                int dist = n > last ? n - last : last - n;
                weight = dist >= 12 ? 1 : (uint32_t)(13 - dist);
            }
        }
        w[n] = weight;
        total += weight;
    }
    if (total == 0) {
        return -1;
    }
    uint32_t r = seq_random(s) % total;
    for (int n = lo; n <= hi && n < 128; n++) {
        if (r < w[n]) {
            return n;
        }
        r -= w[n];
    }
    return -1;
}

static int rand_between(seq_t *s, int a, int b, int min, int max)
{
    a = a < min ? min : a > max ? max : a;
    b = b < min ? min : b > max ? max : b;
    if (a > b) {
        int x = a; a = b; b = x;
    }
    return a + (int)(seq_random(s) % (uint32_t)(b - a + 1));
}

/*
 * Perform "random play": a random scale tone for a note, drawn from the range around lo..hi (the pattern's
 * lowest and highest note, or a matrix event's pitch). Returns the note to play instead, or `note` if the track has
 * random play off, the dice say no, or the range holds no scale tone.
 */
static bool rnd_roll(seq_t *s, int t)
{
    static const uint8_t pct[5] = {0, 25, 50, 75, 100};
    int a = s->perf.rnd[t];
    return a >= 1 && a <= 4 && (a == 4 || (int)(seq_random(s) % 100) < pct[a]);
}

static int rnd_note(seq_t *s, int t, int note, int lo, int hi)
{
    seq_track_t *tr = &s->track[t];
    if (!rnd_roll(s, t)) {
        return note;
    }
    if (!tr->stoch_last) {
        tr->stoch_last = (uint8_t)note;         /* WALK starts from the written note */
    }
    if (s->perf.rnd_range == 2) {
        lo = tr->stoch.low;
        hi = tr->stoch.high;
    } else {
        if (hi - lo < 7) {                      /* never narrower than a fifth or so */
            int grow = 7 - (hi - lo);
            lo -= grow / 2;
            hi += grow - grow / 2;
        }
        if (s->perf.rnd_range == 1) {
            lo -= 12;
            hi += 12;
        }
    }
    int n = pick_note(s, lo, hi, s->perf.rnd_w, tr->stoch_last);
    if (n < 0) {
        return note;
    }
    tr->stoch_last = (uint8_t)n;
    return n;
}

/* The lowest and highest note in a track's pattern (both -1 when it holds none). */
static void pattern_span(const seq_track_t *tr, int *lo, int *hi)
{
    *lo = 128;
    *hi = -1;
    for (int i = 0; i < tr->pat.length && i < SEQ_MAX_STEPS; i++) {
        for (int k = 0; k < SEQ_POLY; k++) {
            int n = tr->pat.steps[i].note[k];
            if (n <= 127) {
                *lo = n < *lo ? n : *lo;
                *hi = n > *hi ? n : *hi;
            }
        }
    }
    if (*hi < 0) {
        *lo = *hi = 60;
    }
}

void seq_stoch_roll_step(seq_t *s, int t, int step)
{
    seq_track_t *tr = &s->track[t];
    seq_step_t *st = &tr->pat.steps[step];
    bool had_note = !seq_step_empty(st);
    memset(st->note, SEQ_NOTE_NONE, SEQ_POLY);
    if ((int)(seq_random(s) % 100) >= tr->stoch.density) {
        return;                                     /* a rest */
    }
    int n = stoch_pick(s, tr);
    if (n < 0) {
        return;
    }
    st->note[0] = (uint8_t)n;
    tr->stoch_last = (uint8_t)n;
    if (!had_note) {
        st->vel = tr->pat.def_vel;
        st->gate = tr->pat.def_gate;
        st->prob = 100;
    }
    if (tr->svel_hi) {                              /* a range of velocities and gates, drawn per note */
        st->vel = (uint8_t)rand_between(s, tr->svel_lo, tr->svel_hi, 1, 127);
    }
    if (tr->sgate_hi) {
        st->gate = (uint8_t)rand_between(s, tr->sgate_lo, tr->sgate_hi, 1, SEQ_GATE_TICKS_MAX);
    }
}

void seq_stoch_fill(seq_t *s, int t)
{
    seq_release_track(s, t);
    for (int i = 0; i < s->track[t].pat.length; i++) {
        seq_stoch_roll_step(s, t, i);
    }
}

/* ---- matriceal ---- */

void seq_matrix_default(seq_matrix_t *m)
{
    static const uint8_t note[16] = {0, 2, 4, 2, 0, 3, 5, 3, 1, 4, 6, 4, 2, 5, 7, 5};
    memset(m, 0, sizeof(*m));
    memcpy(m->cell[MX_NOTE], note, 16);
    m->len[MX_NOTE] = 16;
    for (int i = 0; i < 16; i++) {
        m->cell[MX_INTERVAL][i] = 3;                /* no shift */
        m->cell[MX_VELOCITY][i] = (i & 3) == 0 ? 7 : 5;
        m->cell[MX_GATE][i] = 2;
        m->cell[MX_PROB][i] = 7;
    }
    m->len[MX_INTERVAL] = 4;
    m->len[MX_VELOCITY] = 4;
    m->len[MX_GATE] = 4;
    m->len[MX_PROB] = 1;
    for (int k = 0; k < SEQ_MX; k++) {
        m->speed[k] = 3;                            /* x1: a 16th note */
    }
}

static const uint8_t mx_periods[SEQ_MX_SPEEDS] = {96, 72, 48, 24, 16, 12, 8, 6};
static const char *const mx_speed_names[SEQ_MX_SPEEDS] = {"/4", "/3", "/2", "x1", "x1.5", "x2", "x3", "x4"};

int seq_mx_period(int speed)
{
    return mx_periods[speed < 0 || speed >= SEQ_MX_SPEEDS ? 3 : speed];
}

const char *seq_mx_speed_name(int speed)
{
    return mx_speed_names[speed < 0 || speed >= SEQ_MX_SPEEDS ? 3 : speed];
}

static uint32_t elapsed_ticks(const seq_t *s)
{
    return s->slot * SEQ_STEP_TICKS + s->phase;
}

/* ---------------------------------------------------------------- modulation lanes */

static const char *const mod_type_names[SEQ_MT_TYPES] = {"OFF", "CC", "BEND", "AFTER", "PROG"};
static const char *const mod_target_names[SEQ_MD_COUNT] = {
    "OFF", "VEL", "GATE", "PROB", "TRANSP", "ARP RATE", "ARP OCT", "ARP GATE", "LFO RATE", "LFO DEP", "LFO SHP", "CHORD"
};
const char *seq_mod_type_name(int v) { return mod_type_names[v < 0 || v >= SEQ_MT_TYPES ? 0 : v]; }
const char *seq_mod_target_name(int v) { return mod_target_names[v < 0 || v >= SEQ_MD_COUNT ? 0 : v]; }

static bool mroute_active(const seq_mroute_t *r)
{
    return r->type != SEQ_MT_OFF || r->cv || r->d[0].target != SEQ_MD_OFF || r->d[1].target != SEQ_MD_OFF;
}


int seq_mod_pos(const seq_t *s, int t, int l)
{
    const seq_mdata_t *d = &s->track[t].mdata[l];
    return (int)((elapsed_ticks(s) / (uint32_t)seq_div_period(d->div)) % (uint32_t)mod_len(d));
}

int seq_mod_value(const seq_t *s, int t, int l)
{
    const seq_track_t *tr = &s->track[t];
    const seq_mdata_t *d = &tr->mdata[l];
    int len = mod_len(d), pos = seq_mod_pos(s, t, l);
    if (tr->mlive[l] >= 0 && tr->mlive_step[l] == pos) {
        return tr->mlive[l] * 1000 / 127;
    }
    int v = d->val[pos] & 127;
    if (tr->mroute[l].smooth && tr->mroute[l].type != SEQ_MT_PROG) {      /* glide towards the next step */
        uint32_t p = (uint32_t)seq_div_period(d->div);
        int frac = (int)((elapsed_ticks(s) % p) * 1000u / p);
        int nx = d->val[(pos + 1) % len] & 127;
        return (v * 1000 + (nx - v) * frac) / 127;
    }
    return v * 1000 / 127;
}

void seq_mod_live(seq_t *s, int t, int l, int value)
{
    seq_track_t *tr = &s->track[t];
    tr->mlive[l] = (int16_t)(value < 0 ? 0 : value > 127 ? 127 : value);
    tr->mlive_step[l] = (int16_t)seq_mod_pos(s, t, l);
}

int seq_mod_cv(const seq_t *s, int out)
{
    for (int t = 0; t < SEQ_TRACKS; t++) {
        for (int l = 0; l < SEQ_MODL; l++) {
            const seq_mroute_t *r = &s->track[t].mroute[l];
            if (r->cv == out + 1 && !s->track[t].mmuted[l]) {
                int span = ((int)r->max - r->min) * s->track[t].mv[l];
                int v = r->min + (span + (span < 0 ? -500 : 500)) / 1000;
                return (v < 0 ? 0 : v > 127 ? 127 : v) * 1000 / 127;
            }
        }
    }
    return -1;
}

/* The lanes of a track: their values for this tick, sent out when they change. */
static void mod_service(seq_t *s, int t)
{
    seq_track_t *tr = &s->track[t];
    for (int l = 0; l < SEQ_MODL; l++) {
        const seq_mroute_t *r = &tr->mroute[l];
        if (!mroute_active(r) || tr->mmuted[l]) {
            tr->mv[l] = 0;
            continue;
        }
        int pm = seq_mod_value(s, t, l);
        tr->mv[l] = (uint16_t)pm;
        if (r->type == SEQ_MT_OFF) {
            continue;
        }
        int span = ((int)r->max - r->min) * pm;
        int out = r->min + (span + (span < 0 ? -500 : 500)) / 1000;
        out = out < 0 ? 0 : out > 127 ? 127 : out;
        if (out == tr->mlast[l]) {
            continue;
        }
        tr->mlast[l] = (int16_t)out;
        switch (r->type) {
        case SEQ_MT_CC:
            if (s->io.cc) {
                s->io.cc(s->io.ctx, t, r->cc & 0x7F, (uint8_t)out);
            }
            break;
        case SEQ_MT_BEND: {
            int bend = out * 16383 / 127;
            if (s->io.msg) {
                s->io.msg(s->io.ctx, t, 0, (uint8_t)(bend & 127), (uint8_t)(bend >> 7));
            }
            break;
        }
        case SEQ_MT_AFTER:
            if (s->io.msg) {
                s->io.msg(s->io.ctx, t, 1, (uint8_t)out, 0);
            }
            break;
        default:
            if (s->io.msg) {
                s->io.msg(s->io.ctx, t, 2, (uint8_t)out, 0);
            }
            break;
        }
    }
}

/* A parameter of track t with the lanes that aim at it applied: base + (offset + amount x the lane's value) % of range. */
static int mod_param(const seq_t *s, int t, int target, int base, int range, int lo, int hi)
{
    const seq_track_t *tr = &s->track[t];
    int sum = 0;                                    /* permille of the range */
    for (int l = 0; l < SEQ_MODL; l++) {
        if (tr->mmuted[l]) {
            continue;
        }
        for (int k = 0; k < 2; k++) {
            if (tr->mroute[l].d[k].target == target) {
                sum += tr->mroute[l].d[k].offset * 10 + tr->mroute[l].d[k].amount * (int)tr->mv[l] / 100;
            }
        }
    }
    if (!sum) {
        return base;
    }
    int v = base + range * sum / 1000;
    return v < lo ? lo : v > hi ? hi : v;
}

int seq_mx_index(const seq_t *s, int t, int which)
{
    const seq_matrix_t *m = &s->track[t].mx;
    int len = m->len[which] < 1 ? 1 : m->len[which] > SEQ_MX_CELLS ? SEQ_MX_CELLS : m->len[which];
    return (int)((elapsed_ticks(s) / (uint32_t)mxperiod(s, m->speed[which])) % (uint32_t)len);
}

/* The scale as an ascending list of semitone offsets from the root. */
static int scale_offsets(const seq_t *s, int out[12])
{
    int n = 0;
    for (int i = 0; i < 12; i++) {
        if (s->scale_mask & (1u << ((s->scale_root + i) % 12))) {
            out[n++] = i;
        }
    }
    if (n == 0) {
        for (int i = 0; i < 12; i++) {
            out[i] = i;
        }
        n = 12;
    }
    return n;
}

int seq_mx_root_note(const seq_t *s, int t)
{
    int base = s->track[t].mx_base;
    return base - (((base - s->scale_root) % 12) + 12) % 12;
}

static int mx_pitch(const seq_t *s, int t, int degree, int octaves)
{
    int off[12];
    int k = scale_offsets(s, off);
    degree += octaves * k;                  /* a scale octave is as many degrees as the scale has notes */
    int oct = degree >= 0 ? degree / k : -((-degree + k - 1) / k);
    int idx = degree - oct * k;
    return seq_mx_root_note(s, t) + 12 * oct + off[idx];
}

void seq_random_fill(seq_t *s, seq_pattern_t *p, const seq_rnd_t *r, const uint8_t *pool, int n)
{
    int density = r->density >= 0 ? r->density : 35 + (int)(seq_random(s) % 30);
    for (int i = 0; i < p->length; i++) {
        seq_step_t *st = &p->steps[i];
        memset(st->note, SEQ_NOTE_NONE, SEQ_POLY);
        if (n <= 0 || (int)(seq_random(s) % 100) >= density) {
            continue;
        }
        int want = r->max_notes > 1 ? 1 + (int)(seq_random(s) % r->max_notes) : 1;
        int got = 0;
        uint32_t used = 0;
        want = want > n ? n : want;
        want = want > SEQ_POLY ? SEQ_POLY : want;
        for (int k = 0; k < want; k++) {
            int pick = (int)(seq_random(s) % (uint32_t)n);
            if (want > 1) {                     /* different notes: move on to the next unused one */
                while (used & (1u << pick)) {
                    pick = (pick + 1) % n;
                }
                used |= 1u << pick;
            }
            if (pool[pick] <= 127) {
                st->note[got++] = pool[pick];
            }
        }
        st->vel = (uint8_t)(r->vel_lo + seq_random(s) % (uint32_t)(r->vel_hi - r->vel_lo + 1));
        st->gate = p->def_gate;
        st->prob = 100;
    }
}

void seq_mx_randomize(seq_t *s, int t, int which)
{
    seq_matrix_t *m = &s->track[t].mx;
    for (int i = 0; i < SEQ_MX_CELLS; i++) {
        uint8_t v = (uint8_t)(seq_random(s) % 8);
        if (which == MX_NOTE && seq_random(s) % 6 == 0) {
            v |= 1 << 3;                            /* now and then an octave up */
        }
        if (which == MX_INTERVAL && (seq_random(s) % 3)) {
            v = 3;                                  /* mostly no shift, now and then a jump */
        } else if (which == MX_PROB && v < 3) {
            v = (uint8_t)(5 + seq_random(s) % 3);   /* mostly sounding */
        } else if (which == MX_GATE && v > 5) {
            v = 2;
        }
        m->cell[which][i] = v;
    }
}

static const uint8_t mx_gate[8] = {3, 6, 12, 18, 24, 36, 48, 72};
static const uint8_t mx_prob[8] = {0, 15, 30, 45, 60, 75, 90, 100};

/* ------------------------------------------------------------ arpeggiator and LFO */

void seq_arp_default(seq_arp_t *a)
{
    *a = (seq_arp_t){0, SEQ_ARP_UP, 2, 1, 60, 4};
}

void seq_lfo_default(seq_lfo_t *l)
{
    *l = (seq_lfo_t){0, SEQ_LFO_SINE, 4, 50, SEQ_LFO_CC, 1};
}

static const uint8_t arp_periods[SEQ_ARP_RATES] = {48, 32, 24, 16, 12, 8};
static const char *const arp_rate_names[SEQ_ARP_RATES] = {"1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T"};
static const char *const arp_pattern_names[SEQ_ARP_PATTERNS] = {"UP", "DOWN", "UP-DN", "DN-UP", "RAND", "ORDER"};

const char *seq_arp_pattern_name(int p) { return arp_pattern_names[p < 0 || p >= SEQ_ARP_PATTERNS ? 0 : p]; }
const char *seq_arp_rate_name(int r) { return arp_rate_names[r < 0 || r >= SEQ_ARP_RATES ? 2 : r]; }

bool seq_arp_applies(const seq_track_t *tr)
{
    return tr->arp.on && tr->mode != SEQ_MODE_MULTI && tr->mode != SEQ_MODE_MATRIX && tr->mode != SEQ_MODE_DRIFT;
}

static int arp_period(const seq_arp_t *a)
{
    return arp_periods[a->rate < SEQ_ARP_RATES ? a->rate : 2];
}

static int arp_period_now(const seq_t *s, int t);

/* The track's arp with its rate, octaves and gate as the modulation lanes move them. */
static seq_arp_t arp_eff(const seq_t *s, int t)
{
    seq_arp_t a = s->track[t].arp;
    a.rate = (uint8_t)mod_param(s, t, SEQ_MD_ARP_RATE, a.rate, SEQ_ARP_RATES - 1, 0, SEQ_ARP_RATES - 1);
    a.octaves = (uint8_t)mod_param(s, t, SEQ_MD_ARP_OCT, a.octaves, 3, 1, 4);
    a.gate = (uint8_t)mod_param(s, t, SEQ_MD_ARP_GATE, a.gate, 90, 10, 100);
    return a;
}

static void sort_bytes(uint8_t *a, int n)
{
    for (int i = 1; i < n; i++) {
        uint8_t v = a[i];
        int j = i - 1;
        while (j >= 0 && a[j] > v) {
            a[j + 1] = a[j];
            j--;
        }
        a[j + 1] = v;
    }
}

/* The notes to cycle through: the source notes over the octave range, ascending (or as given for ORDER). */
static int arp_build(const seq_arp_t *a, const uint8_t *src, int n, uint8_t out[SEQ_ARP_MAXNOTES])
{
    uint8_t base[8];
    if (n > 8) {
        n = 8;
    }
    memcpy(base, src, (size_t)n);
    if (a->pattern != SEQ_ARP_ORDER) {
        sort_bytes(base, n);
    }
    int octs = a->octaves < 1 ? 1 : a->octaves > 4 ? 4 : a->octaves;
    int m = 0;
    for (int o = 0; o < octs; o++) {
        for (int i = 0; i < n && m < SEQ_ARP_MAXNOTES; i++) {
            int v = base[i] + 12 * o;
            if (v <= 127) {
                out[m++] = (uint8_t)v;
            }
        }
    }
    return m;
}

/* Which of m notes comes k-th. */
static int arp_index(int pattern, unsigned k, int m)
{
    int period = m > 1 ? 2 * m - 2 : 1;
    int j;
    switch (pattern) {
    case SEQ_ARP_DOWN:
        return m - 1 - (int)(k % (unsigned)m);
    case SEQ_ARP_UPDN:
    case SEQ_ARP_DNUP:
        j = (int)(k % (unsigned)period);
        j = j < m ? j : period - j;
        return pattern == SEQ_ARP_UPDN ? j : m - 1 - j;
    default:                                    /* UP, ORDER (RANDOM is picked by the caller) */
        return (int)(k % (unsigned)m);
    }
}

static const uint16_t lfo_periods[SEQ_LFO_RATES] = {24, 48, 96, 192, 384, 768, 1536, 3072};
static const char *const lfo_rate_names[SEQ_LFO_RATES] = {"1/16", "1/8", "1/4", "1/2", "1BAR", "2BAR", "4BAR", "8BAR"};
static const char *const lfo_shape_names[SEQ_LFO_SHAPES] = {"SINE", "TRI", "SAW+", "SAW-", "SQR", "RAND"};
static const char *const lfo_dest_names[SEQ_LFO_DESTS] = {"CC", "VEL", "GATE", "ARP", "STRUM"};

const char *seq_lfo_shape_name(int v) { return lfo_shape_names[v < 0 || v >= SEQ_LFO_SHAPES ? 0 : v]; }
const char *seq_lfo_rate_name(int v) { return lfo_rate_names[v < 0 || v >= SEQ_LFO_RATES ? 4 : v]; }
const char *seq_lfo_dest_name(int v) { return lfo_dest_names[v < 0 || v >= SEQ_LFO_DESTS ? 0 : v]; }

int seq_lfo_value(const seq_t *s, int t)
{
    seq_lfo_t eff = s->track[t].lfo;                /* its rate, depth and shape, as the modulation lanes move them */
    eff.rate = (uint8_t)mod_param(s, t, SEQ_MD_LFO_RATE, eff.rate, SEQ_LFO_RATES - 1, 0, SEQ_LFO_RATES - 1);
    eff.depth = (uint8_t)mod_param(s, t, SEQ_MD_LFO_DEPTH, eff.depth, 100, 0, 100);
    eff.shape = (uint8_t)mod_param(s, t, SEQ_MD_LFO_SHAPE, eff.shape, SEQ_LFO_SHAPES - 1, 0, SEQ_LFO_SHAPES - 1);
    const seq_lfo_t *l = &eff;
    unsigned period = lfo_periods[l->rate < SEQ_LFO_RATES ? l->rate : 4];
    uint32_t e = elapsed_ticks(s);
    int ph = (int)((e % period) * 1024u / period);          /* 0-1023 */
    int v;
    switch (l->shape) {
    case SEQ_LFO_TRI:
        v = ph < 256 ? ph * 1000 / 256 : ph < 768 ? (512 - ph) * 1000 / 256 : (ph - 1024) * 1000 / 256;
        break;
    case SEQ_LFO_SAW_UP:
        v = (ph - 512) * 1000 / 512;
        break;
    case SEQ_LFO_SAW_DOWN:
        v = (512 - ph) * 1000 / 512;
        break;
    case SEQ_LFO_SQUARE:
        v = ph < 512 ? 1000 : -1000;
        break;
    case SEQ_LFO_RANDOM: {                                  /* a new value each cycle */
        uint32_t h = (e / period + 1u) * 2654435761u ^ (uint32_t)(t + 1) * 40503u;
        h ^= h >> 15;
        h *= 2246822519u;
        h ^= h >> 13;
        v = (int)(h % 2001u) - 1000;
        break;
    }
    default: {                                              /* a parabola that is close to a sine */
        int x = ph < 512 ? ph : ph - 1024;
        v = x * (512 - (x < 0 ? -x : x)) * 1000 / 65536;
        break;
    }
    }
    return v * (l->depth > 100 ? 100 : l->depth) / 100;
}

static int lfo_apply(const seq_t *s, int t, int dest, int value, int lo, int hi)
{
    const seq_lfo_t *l = &s->track[t].lfo;
    if (dest == SEQ_LFO_VEL) {                      /* the modulation lanes aimed at velocity and gate */
        value = mod_param(s, t, SEQ_MD_VEL, value, 127, lo, hi);
    } else if (dest == SEQ_LFO_GATE) {
        value = mod_param(s, t, SEQ_MD_GATE, value, 96, lo, hi);
    }
    if (!l->on || l->dest != dest) {
        return value;
    }
    int v = seq_lfo_value(s, t);
    value = dest == SEQ_LFO_VEL ? value + v * 63 / 1000 : value * (1000 + v) / 1000;
    return value < lo ? lo : value > hi ? hi : value;
}

/* Send the LFO's control change when it has moved. Called a few times a beat. */
static void lfo_service(seq_t *s, int t)
{
    seq_track_t *tr = &s->track[t];
    if (!tr->lfo.on || tr->lfo.dest != SEQ_LFO_CC || !s->io.cc || elapsed_ticks(s) % 6 != 0) {
        return;
    }
    int v = 64 + seq_lfo_value(s, t) * 63 / 1000;
    v = v < 0 ? 0 : v > 127 ? 127 : v;
    if (v != tr->lfo_cc) {
        tr->lfo_cc = (int16_t)v;
        s->io.cc(s->io.ctx, t, tr->lfo.cc & 0x7F, (uint8_t)v);
    }
}

/* Play the arp's next note. */
static void arp_emit(seq_t *s, int t, const uint8_t *src, int n, uint8_t vel)
{
    seq_track_t *tr = &s->track[t];
    uint8_t list[SEQ_ARP_MAXNOTES];
    seq_arp_t ea = arp_eff(s, t);
    int m = arp_build(&ea, src, n, list);
    if (m == 0) {
        return;
    }
    int idx = tr->arp.pattern == SEQ_ARP_RANDOM ? (int)(seq_random(s) % (uint32_t)m)
                                                 : arp_index(tr->arp.pattern, tr->arp_k, m);
    tr->arp_k++;
    seq_voice_t *v = &tr->voice[0];
    if (v->remaining) {
        s->io.note_off(s->io.ctx, t, v->note);
    }
    int period = arp_period_now(s, t);
    int g = period * (ea.gate < 10 ? 10 : ea.gate > 100 ? 100 : ea.gate) / 100;
    v->note = list[idx];
    v->vel = (uint8_t)lfo_apply(s, t, SEQ_LFO_VEL, vel, 1, 127);
    v->gate = (uint16_t)(g < 1 ? 1 : g);
    v->remaining = v->gate;
    v->delay = 0;
    s->io.note_on(s->io.ctx, t, v->note, v->vel);
}

/* The arp's step now: its rate, sped up or slowed down by an LFO aimed at it. */
static int arp_period_eff(const seq_t *s, int t)
{
    seq_arp_t ea = arp_eff(s, t);
    return arp_period(&ea);
}

static int arp_period_now(const seq_t *s, int t)
{
    const seq_track_t *tr = &s->track[t];
    seq_arp_t ea = arp_eff(s, t);
    int p = arp_period(&ea);
    if (tr->lfo.on && tr->lfo.dest == SEQ_LFO_ARP) {
        p = p * (1000 - seq_lfo_value(s, t) / 2) / 1000;
        p = p < 3 ? 3 : p;
    }
    return p;
}

static void arp_service(seq_t *s, int t)
{
    seq_track_t *tr = &s->track[t];
    if (tr->live_n && seq_arp_applies(tr)) {                /* keyboard: on the clock grid */
        if (tr->arp_cnt) {
            tr->arp_cnt--;
        }
        if (tr->arp_cnt == 0 && !silent(s, tr, t)) {
            bool free_run = tr->lfo.on && tr->lfo.dest == SEQ_LFO_ARP;
            if (free_run || elapsed_ticks(s) % (uint32_t)arp_period_eff(s, t) == 0) {
                arp_emit(s, t, tr->live, tr->live_n, tr->live_vel);
                tr->arp_cnt = (uint8_t)arp_period_now(s, t);
            }
        }
    } else if (tr->arp_run) {
        if (tr->arp_cnt == 0) {
            arp_emit(s, t, tr->arp_src, tr->arp_n, tr->arp_vel);
            tr->arp_cnt = (uint8_t)arp_period_now(s, t);
        }
        tr->arp_cnt--;
        tr->arp_run--;
    }
}

void seq_live_add(seq_t *s, int t, uint8_t note, uint8_t vel)
{
    seq_track_t *tr = &s->track[t];
    for (int i = 0; i < tr->live_n; i++) {
        if (tr->live[i] == note) {
            return;
        }
    }
    if (tr->live_n == 0) {
        tr->arp_cnt = 0;
    }
    if (tr->live_n < sizeof(tr->live)) {
        tr->live[tr->live_n++] = note;
        tr->live_vel = vel;
    }
    (void)s;
}

void seq_live_remove(seq_t *s, int t, uint8_t note)
{
    seq_track_t *tr = &s->track[t];
    for (int i = 0; i < tr->live_n; i++) {
        if (tr->live[i] == note) {
            memmove(&tr->live[i], &tr->live[i + 1], (size_t)(tr->live_n - i - 1));
            tr->live_n--;
            break;
        }
    }
    (void)s;
}

void seq_live_clear(seq_t *s, int t)
{
    s->track[t].live_n = 0;
}

static int hum_vel(seq_t *s, const seq_track_t *tr, int vel);
static int rat_vel_at(int vel, int ramp, int k, int n);

/* The ratchet of a NOTE cell: code -> hits and ramp (0 flat, 1 louder, 2 softer). */
static const struct { uint8_t hits, ramp; const char *name; } mx_rat[SEQ_MX_RAT_CODES] = {
    {1, 0, "OFF"}, {2, 0, "2X"}, {3, 0, "3X"}, {4, 0, "4X"}, {2, 1, "2X+"}, {4, 1, "4X+"}, {2, 2, "2X-"}, {4, 2, "4X-"},
};

const char *seq_mx_rat_name(int code) { return mx_rat[code & 7].name; }

static int harm_pitch(const seq_t *s, int t, int note);
static bool harm_on(const seq_t *s, int t);
static void harm_record(seq_track_t *tr, const uint8_t *notes, int count);

static bool cond_eval(seq_t *s, int t, int prob);

static void matrix_service(seq_t *s, int t)
{
    seq_track_t *tr = &s->track[t];
    const seq_matrix_t *m = &tr->mx;
    if (elapsed_ticks(s) % (uint32_t)mxperiod(s, m->speed[MX_NOTE]) != 0 || silent(s, tr, t)) {
        return;
    }
    uint8_t lvl[SEQ_MX];
    for (int k = 0; k < SEQ_MX; k++) {
        lvl[k] = m->cell[k][seq_mx_index(s, t, k)] & 7;
    }
    uint8_t pc = m->cell[MX_PROB][seq_mx_index(s, t, MX_PROB)];
    int pct;
    if (pc >= SEQ_COND_BASE) {                      /* a trig condition: deterministic, the DENS macro still thins the notes */
        bool ok = cond_eval(s, t, pc);
        pct = (s->perf.fx & SEQ_PF_ALL) ? 100 : ok ? s->perf.m_dens : 0;
    } else {
        pct = mx_prob[pc & 7];
        pct = (s->perf.fx & SEQ_PF_ALL) ? 100 : pct * s->perf.m_dens / 100;
    }
    if (pct < 100 && (int)(seq_random(s) % 100) >= pct) {
        if (pc < SEQ_COND_BASE && mx_prob[pc & 7] < 100) {
            tr->cond_ok = false;                    /* a rolled percentage counts as an evaluated condition (PRE, NEI) */
        }
        return;                                     /* this event is a rest */
    }
    if (pc < SEQ_COND_BASE && mx_prob[pc & 7] < 100) {
        tr->cond_ok = true;
    }
    int oct = (m->cell[MX_NOTE][seq_mx_index(s, t, MX_NOTE)] >> 3) & 3;
    int pitch = mx_pitch(s, t, lvl[MX_NOTE] + (lvl[MX_INTERVAL] - 3), oct > 2 ? 2 : oct);
    if (s->perf.rnd[t]) {
        pitch = rnd_note(s, t, pitch, pitch, pitch);
    }
    pitch += song_transpose(s) + perf_transpose(s) + perf_scatter(s) + mod_param(s, t, SEQ_MD_TRANSPOSE, 0, 24, -127, 127);
    if (pitch < 0 || pitch > 127) {
        return;
    }
    if (harm_on(s, t)) {
        pitch = harm_pitch(s, t, pitch);
    }
    {
        uint8_t hp = (uint8_t)pitch;
        harm_record(tr, &hp, 1);
    }
    seq_release_track(s, t);
    tr->rp_note[0] = (uint8_t)pitch;
    tr->rp_n = 1;
    tr->rp_vel = (uint8_t)(16 + lvl[MX_VELOCITY] * 15);
    tr->rp_fresh = true;
    seq_voice_t *v = &tr->voice[0];
    v->note = (uint8_t)pitch;
    v->vel = (uint8_t)hum_vel(s, tr, lfo_apply(s, t, SEQ_LFO_VEL, 16 + lvl[MX_VELOCITY] * 15, 1, 127));
    v->gate = (uint16_t)lfo_apply(s, t, SEQ_LFO_GATE, mx_gate[lvl[MX_GATE]], 1, SEQ_GATE_TICKS_MAX);
    v->delay = 0;
    v->remaining = v->gate;
    int code = SEQ_MX_RAT(m->cell[MX_NOTE][seq_mx_index(s, t, MX_NOTE)]);
    int hits = mx_rat[code].hits;
    int period = mxperiod(s, m->speed[MX_NOTE]);
    int sub = period / hits;
    if (hits > 1 && sub >= 2) {                     /* a ratcheted cell: the first hit now, the rest at equal spacing */
        int hit_gate = v->gate * sub / period;
        hit_gate = hit_gate < 1 ? 1 : hit_gate > sub ? sub : hit_gate;
        int base = lfo_apply(s, t, SEQ_LFO_VEL, 16 + lvl[MX_VELOCITY] * 15, 1, 127);
        tr->rat_note[0] = v->note;
        tr->rat_n = 1;
        tr->rat_vel = (uint8_t)base;
        tr->rat_ramp = mx_rat[code].ramp;
        tr->rat_gate = (uint16_t)hit_gate;
        tr->rat_sub = tr->rat_cnt = (uint16_t)sub;
        tr->rat_k = 1;
        tr->rat_left = (uint8_t)(hits - 1);
        v->vel = (uint8_t)hum_vel(s, tr, rat_vel_at(base, mx_rat[code].ramp, 0, hits));
        v->gate = (uint8_t)hit_gate;
        v->remaining = v->gate;
    }
    v->ch = 0;
    s->io.note_on(s->io.ctx, t, v->note, v->vel);
}

/* Humanize: a random velocity offset (up to +/-30 at 100 %) and a random delay (up to 8 ticks at 100 %). */
static int hum_vel(seq_t *s, const seq_track_t *tr, int vel)
{
    vel = perf_vel(s, vel);
    int m = (tr->hum_vel > s->perf.m_hum ? tr->hum_vel : s->perf.m_hum) * 30 / 100;
    if (m <= 0) {
        return vel;
    }
    vel += (int)(seq_random(s) % (uint32_t)(2 * m + 1)) - m;
    return vel < 1 ? 1 : vel > 127 ? 127 : vel;
}

static int hum_delay(seq_t *s, const seq_track_t *tr)
{
    int m = (tr->hum_time > s->perf.m_hum ? tr->hum_time : s->perf.m_hum) * 8 / 100;
    return m > 0 ? (int)(seq_random(s) % (uint32_t)(m + 1)) : 0;
}

/* Start the notes now, or `strum` ticks apart after `delay` ticks. */
static void play_notes(seq_t *s, int t, const uint8_t *notes, int count, int vel, int gate, int strum, int delay)
{
    seq_track_t *tr = &s->track[t];
    for (int i = 0; i < count; i++) {
        seq_voice_t *v = &tr->voice[i];
        v->note = notes[i];
        v->ch = 0;
        v->vel = (uint8_t)vel;
        for (int l = 0; tr->mode == SEQ_MODE_MULTI && l < SEQ_LANES; l++) {
            if (tr->lane_note[l] == notes[i]) {             /* lanes sharing a note share the first one's level */
                int x = vel * (100 + tr->lane_trim[l]) / 100;
                v->vel = (uint8_t)(x < 1 ? 1 : x > 127 ? 127 : x);
                break;
            }
        }
        v->gate = (uint16_t)gate;
        int d = i * strum + delay;
        if (d > 0) {                            /* a strummed or humanized note starts later */
            v->delay = (uint8_t)d;
            v->remaining = 0;
        } else {
            v->delay = 0;
            v->remaining = (uint16_t)gate;
            s->io.note_on(s->io.ctx, t, v->note, v->vel);
        }
    }
}

/* Velocity of ratchet hit k (0-based) of n: flat, louder (1) or softer (2). */
static int rat_vel_at(int vel, int ramp, int k, int n)
{
    if (n < 2 || ramp == 0 || ramp > 2) {
        return vel;
    }
    int pos = ramp == 1 ? k : n - 1 - k;
    int v = vel * (55 + 45 * pos / (n - 1)) / 100;
    return v < 1 ? 1 : v;
}

/* The next hit of a ratcheted step. */
static void ratchet_service(seq_t *s, int t)
{
    seq_track_t *tr = &s->track[t];
    if (!tr->rat_left) {
        return;
    }
    if (silent(s, tr, t)) {
        tr->rat_left = 0;
        return;
    }
    if (--tr->rat_cnt) {
        return;
    }
    release_voices(s, t);
    play_notes(s, t, tr->rat_note, tr->rat_n, perf_vel(s, rat_vel_at(tr->rat_vel, tr->rat_ramp, tr->rat_k, tr->rat_k + tr->rat_left)),
               tr->rat_gate, 0, 0);
    tr->rat_k++;
    tr->rat_left--;
    tr->rat_cnt = tr->rat_sub;
}

/* Harmonizer: a note moves to the nearest note of the chord that track `harm` played last (same pitch class, any octave; a tie goes down). */
static int harm_pitch(const seq_t *s, int t, int note)
{
    const seq_track_t *src = &s->track[s->track[t].harm - 1];
    int best = note, bd = 1000;
    for (int i = 0; i < src->hn; i++) {
        int pc = src->hnotes[i] % 12;
        for (int o = -1; o <= 11; o++) {
            int c = o * 12 + pc;
            int d = c > note ? c - note : note - c;
            if (c >= 0 && c <= 127 && (d < bd || (d == bd && c < best))) {
                bd = d;
                best = c;
            }
        }
    }
    return best;
}

static bool harm_on(const seq_t *s, int t)
{
    const seq_track_t *tr = &s->track[t];
    return tr->harm >= 1 && tr->harm <= SEQ_TRACKS && tr->harm - 1 != t && tr->mode != SEQ_MODE_MULTI &&
           s->track[tr->harm - 1].hn > 0;
}

static void harm_record(seq_track_t *tr, const uint8_t *notes, int count)
{
    tr->hn = (uint8_t)(count > SEQ_POLY ? SEQ_POLY : count);
    memcpy(tr->hnotes, notes, tr->hn);
}

/* ---------------------------------------------------------------- trig conditions */

static const uint8_t cond_pct[22] = {1, 2, 4, 6, 9, 13, 19, 25, 33, 41, 50, 59, 67, 75, 81, 87, 91, 94, 96, 98, 99, 100};

int seq_cond_count(void) { return 22 + SEQ_COND_RATIOS + (SEQ_COND_MAX - SEQ_COND_1ST + 1); }

uint8_t seq_cond_value(int i)
{
    i = i < 0 ? 0 : i >= seq_cond_count() ? seq_cond_count() - 1 : i;
    return i < 22 ? cond_pct[i] : (uint8_t)(SEQ_COND_BASE + i - 22);
}

int seq_cond_index(uint8_t prob)
{
    if (prob >= SEQ_COND_BASE) {
        return prob > SEQ_COND_MAX ? 21 : 22 + prob - SEQ_COND_BASE;
    }
    int best = 0, bd = 1000;
    for (int i = 0; i < 22; i++) {
        int d = prob > cond_pct[i] ? prob - cond_pct[i] : cond_pct[i] - prob;
        if (d < bd) {
            bd = d;
            best = i;
        }
    }
    return best;
}

/* The ratio of condition code `prob` (101..135): A:B. */
static void cond_ratio(int prob, int *a, int *b)
{
    int k = prob - SEQ_COND_BASE;
    for (int bb = 2; bb <= 8; bb++) {
        if (k < bb) {
            *a = k + 1;
            *b = bb;
            return;
        }
        k -= bb;
    }
    *a = 1;
    *b = 2;
}

void seq_cond_name(uint8_t prob, char out[9])
{
    static const char *const names[10] = {"1ST", "!1ST", "LST", "!LST", "PRE", "!PRE", "NEI", "!NEI", "FILL", "!FILL"};
    if (prob < SEQ_COND_BASE) {
        snprintf(out, 9, "%d%%", prob);
    } else if (prob < SEQ_COND_1ST) {
        int a, b;
        cond_ratio(prob, &a, &b);
        snprintf(out, 9, "%d:%d", a, b);
    } else {
        snprintf(out, 9, "%s", names[(prob > SEQ_COND_MAX ? SEQ_COND_MAX : prob) - SEQ_COND_1ST]);
    }
}

/* Ticks left in the song section or before the queued pattern starts; 0 when nothing is going to change. */
static uint32_t cond_remaining(const seq_t *s)
{
    uint32_t e = elapsed_ticks(s);
    if (s->song.on && s->song.len) {
        return (uint32_t)(s->song_left + 1) * SEQ_BAR_TICKS - e % SEQ_BAR_TICKS;
    }
    return s->perf.queued >= 0 ? SEQ_BAR_TICKS - e % SEQ_BAR_TICKS : 0;
}

/* Whether the pass of track t that is playing is its last one before the song section or the queued pattern ends. */
static bool cond_last_pass(const seq_t *s, int t)
{
    const seq_track_t *tr = &s->track[t];
    uint32_t e = elapsed_ticks(s);
    uint32_t remaining = cond_remaining(s);
    if (remaining == 0) {
        return false;                               /* nothing is going to change: no last pass */
    }
    if (tr->mode == SEQ_MODE_MATRIX) {              /* a pass is one trip round the NOTE matrix */
        uint32_t lt = (uint32_t)mxperiod(s, tr->mx.speed[MX_NOTE]) * (uint32_t)(tr->mx.len[MX_NOTE] < 1 ? 1 : tr->mx.len[MX_NOTE]);
        return remaining < (lt - e % lt) + lt;
    }
    int lo, hi;
    play_window(s, tr, &lo, &hi);
    int n = hi - lo + 1;
    int steps = tr->pat.dir == SEQ_PINGPONG && n > 1 ? 2 * n - 2 : n;
    uint32_t period = (uint32_t)tperiod(s, tr);
    uint32_t loop_ticks = (uint32_t)steps * period;
    uint32_t into = (uint32_t)tr->cstep * period + e % period;
    uint32_t loop_rem = into < loop_ticks ? loop_ticks - into : 0;
    return remaining < loop_rem + loop_ticks;
}

int seq_mx_prob_count(void) { return 8 + seq_cond_count() - 22; }

uint8_t seq_mx_prob_value(int i)
{
    i = i < 0 ? 0 : i >= seq_mx_prob_count() ? seq_mx_prob_count() - 1 : i;
    return i < 8 ? (uint8_t)i : seq_cond_value(22 + i - 8);
}

int seq_mx_prob_index(uint8_t cell)
{
    return cell >= SEQ_COND_BASE ? 8 + seq_cond_index(cell) - 22 : (cell & 7);
}

void seq_mx_prob_name(uint8_t cell, char out[9])
{
    if (cell >= SEQ_COND_BASE) {
        seq_cond_name(cell, out);
    } else {
        snprintf(out, 9, "%d%%", mx_prob[cell & 7]);
    }
}

bool seq_lane_audible(const seq_track_t *tr, int lane)
{
    return ((tr->lane_solo ? tr->lane_solo : (uint8_t)~tr->lane_mute) >> lane) & 1;
}

/* Where a lane of its own length is after `clock` steps: forwards, or backwards on a reversed track. -1 = with the track. */
static int lane_step(const seq_track_t *tr, int lane, uint32_t clock)
{
    int len = tr->lane_len[lane];
    if (!len) {
        return -1;
    }
    len = len > tr->pat.length ? tr->pat.length : len;
    int k = (int)(clock % (uint32_t)len);
    return tr->pat.dir == SEQ_REV ? len - 1 - k : k;
}

int seq_lane_pos(const seq_track_t *tr, int lane)
{
    return tr->ppos < 0 ? -1 : lane_step(tr, lane, tr->lane_shown);
}

/*
 * MULTI with lanes of their own length: the lanes that hit now, each from its own step. *par is the step that gives velocity,
 * probability and ratchet: the track's current one if it holds anything, else the first lane's.
 */
static int lane_hits(const seq_track_t *tr, uint8_t notes[SEQ_POLY], const seq_step_t **par)
{
    const seq_step_t *now = &tr->pat.steps[tr->pos];
    const seq_step_t *first = NULL;
    int count = 0;
    for (int l = 0; l < SEQ_LANES && count < SEQ_POLY; l++) {
        int own = lane_step(tr, l, tr->lane_clock);
        const seq_step_t *st = own < 0 ? now : &tr->pat.steps[own];
        for (int i = 0; i < SEQ_POLY; i++) {
            if (st->note[i] == l) {
                notes[count++] = (uint8_t)l;
                first = first ? first : st;
                break;
            }
        }
    }
    *par = seq_step_empty(now) && first ? first : now;
    return count;
}

/* `note` moved `d` steps along the scale (chromatically if the scale is empty); stops at the ends of the MIDI range. */
static int scale_move(const seq_t *s, int note, int d)
{
    int dir = d < 0 ? -1 : 1;
    for (int left = d * dir; left > 0; left--) {
        int n = note;
        do {
            n += dir;
        } while (n >= 0 && n <= 127 && s->scale_mask && !(s->scale_mask & (1u << (n % 12))));
        if (n < 0 || n > 127) {
            break;
        }
        note = n;
    }
    return note;
}

static void accum_advance(seq_track_t *tr, int step, int amt)
{
    const seq_accum_t *a = &tr->accum;
    uint8_t bit = (uint8_t)(1u << (step & 7));
    int v = tr->acc_total[step] + ((tr->acc_down[step >> 3] & bit) ? -amt : amt);
    if (v > a->hi || v < a->lo) {
        switch (a->mode) {
        case SEQ_ACC_HOLD:
            break;
        case SEQ_ACC_CLIP:                          /* starts again from the other limit */
            v = v > a->hi ? a->lo : a->hi;
            break;
        case SEQ_ACC_BOUNCE:
            tr->acc_down[step >> 3] ^= bit;
            v = v > a->hi ? 2 * a->hi - v : 2 * a->lo - v;
            break;
        default: {                                  /* WRAP */
            int span = a->hi - a->lo + 1;
            v = a->lo + ((v - a->lo) % span + span) % span;
            break;
        }
        }
        v = v > a->hi ? a->hi : v < a->lo ? a->lo : v;
    }
    tr->acc_total[step] = (int8_t)v;
}

/* The accumulator offset of hit `k` of a step (0 = the step itself, then its repeats), and what it does to the count. */
static int accum_hit(seq_track_t *tr, int step, int amt, int k)
{
    if (!amt) {
        return 0;
    }
    const seq_accum_t *a = &tr->accum;
    if (a->trig == SEQ_ACC_REPS && tr->mode != SEQ_MODE_DOMINO) {     /* each chain climbs from the written note */
        if (k == 0) {
            tr->acc_total[step] = 0;
            tr->acc_down[step >> 3] &= (uint8_t)~(1u << (step & 7));
        } else {
            accum_advance(tr, step, amt);
        }
        return tr->acc_total[step];
    }
    if (a->trig == SEQ_ACC_STEPS && k > 0) {
        return tr->rep_off;
    }
    int off = tr->acc_total[step];
    off = off > a->hi ? a->hi : off < a->lo ? a->lo : off;     /* the limits may have changed */
    accum_advance(tr, step, amt);
    return off;
}

/* Evaluates a step's condition (prob >= SEQ_COND_BASE) and remembers the result for PRE and NEI. */
static bool cond_eval(seq_t *s, int t, int prob)
{
    seq_track_t *tr = &s->track[t];
    bool ok;
    if (tr->mode == SEQ_MODE_MATRIX) {              /* the pass count of a Matrix track: trips round the NOTE matrix since the start */
        uint32_t per = (uint32_t)mxperiod(s, tr->mx.speed[MX_NOTE]);
        uint32_t passes = elapsed_ticks(s) / per / (uint32_t)(tr->mx.len[MX_NOTE] < 1 ? 1 : tr->mx.len[MX_NOTE]);
        tr->cycle = (uint16_t)(passes % 840);
        tr->looped = passes > 0;
    }
    if (prob < SEQ_COND_1ST) {
        int a, b;
        cond_ratio(prob, &a, &b);
        ok = tr->cycle % b == a - 1;
    } else {
        int k = prob - SEQ_COND_1ST;
        switch (k / 2) {
        case 0:  ok = !tr->looped; break;
        case 1:  ok = cond_last_pass(s, t); break;
        case 2:  ok = tr->cond_ok; break;
        case 3:  ok = t > 0 && s->track[t - 1].cond_ok; break;
        default: ok = (s->perf.fx2 & SEQ_PF2_FILL) != 0; break;
        }
        if (k & 1) {
            ok = !ok;
        }
    }
    tr->cond_ok = ok;
    return ok;
}

/* Perform random play: the rhythm stays, the notes are drawn fresh. */
static void perf_random(seq_t *s, int t, uint8_t notes[SEQ_POLY], int *n_notes)
{
    seq_track_t *tr = &s->track[t];
    int count = *n_notes;
    if (s->perf.rnd[t]) {                           /* Perform random play: the rhythm stays, the notes are drawn fresh */
        if (tr->mode == SEQ_MODE_MULTI) {
            if (rnd_roll(s, t)) {
                for (int i = 0; i < count; i++) {
                    notes[i] = (uint8_t)(seq_random(s) % SEQ_LANES);
                }
            }
        } else {
            int lo, hi;
            pattern_span(tr, &lo, &hi);
            int nn = rnd_note(s, t, notes[0], lo, hi);
            if (nn != notes[0]) {
                int d = nn - notes[0], n = 0;
                for (int i = 0; i < count; i++) {
                    int v = notes[i] + d;
                    if (v >= 0 && v <= 127) {
                        notes[n++] = (uint8_t)v;
                    }
                }
                count = n;
            }
        }
    }
    *n_notes = count;
}

/* One hit of a step: accumulator, chord, transpose, harmonizer, then the notes (arpeggio or ratchet included). */
static void emit(seq_t *s, int t, const seq_step_t *st, int k)
{
    seq_track_t *tr = &s->track[t];
    uint8_t notes[SEQ_POLY];
    int count = tr->rep_count;
    memcpy(notes, tr->rep_note, (size_t)count);
    int slot = tr->rep_sub;
    int base_vel = st->vel;
    int acc_step = tr->rep_step, acc_amt = st->acc, acc_k = k;
    if (tr->mode == SEQ_MODE_DOMINO) {              /* every trigger and every repeat of it moves the notes on one step */
        int len = seq_dom_len(tr);
        int at = tr->dom_next % len;
        tr->dom_shown = (int8_t)at;
        tr->dom_next = (uint8_t)((at + 1) % len);
        count = seq_step_notes(&tr->pat.steps[at], SEQ_MODE_DOMINO, notes);
        if (count == 0) {
            return;                                 /* an empty note step is a rest */
        }
        perf_random(s, t, notes, &count);
        if (count == 0) {
            return;
        }
        acc_step = at;
        acc_amt = tr->pat.steps[at].acc;
        acc_k = 0;
    }
    if (seq_rep_applies(tr->mode)) {
        int hits = tr->rep_k + tr->rep_left;        /* hits in this chain */
        if (hits > 1 && SEQ_REP_RAMP(st)) {
            base_vel = rat_vel_at(base_vel, SEQ_REP_RAMP(st), k, hits);
        }
        int off = accum_hit(tr, acc_step, acc_amt, acc_k);
        if (k == 0) {
            tr->rep_off = (int8_t)off;
        }
        for (int i = 0; off && i < count; i++) {
            notes[i] = (uint8_t)scale_move(s, notes[i], off);
        }
    }
    if (tr->mode == SEQ_MODE_CHORD) {
        seq_chord_t ch = tr->chord;
        ch.type = (uint8_t)mod_param(s, t, SEQ_MD_CHORD, ch.type, SEQ_CHORD_TYPES - 1, 0, SEQ_CHORD_TYPES - 1);
        count = seq_chord_notes(notes[0], &ch, notes);
        if (count == 0) {
            return;
        }
    } else if (tr->mode == SEQ_MODE_MULTI) {
        int n = 0;
        for (int i = 0; i < count; i++) {
            if (notes[i] < SEQ_LANES && seq_lane_audible(tr, notes[i])) {   /* a lane number becomes that lane's note */
                notes[n++] = tr->lane_note[notes[i]];
            }
        }
        count = n;
        if (count == 0) {
            return;
        }
    }
    int tp = tr->mode == SEQ_MODE_MULTI ? 0 : song_transpose(s) + perf_transpose(s) + perf_scatter(s) + mod_param(s, t, SEQ_MD_TRANSPOSE, 0, 24, -127, 127);    /* the song's and the lanes' transpose; drums keep their notes */
    if (tp) {
        int n = 0;
        for (int i = 0; i < count; i++) {
            int v = notes[i] + tp;
            if (v >= 0 && v <= 127) {
                notes[n++] = (uint8_t)v;
            }
        }
        count = n;
        if (count == 0) {
            return;
        }
    }
    if (harm_on(s, t)) {
        int n = 0;
        for (int i = 0; i < count; i++) {
            uint8_t v = (uint8_t)harm_pitch(s, t, notes[i]);
            bool dup = false;
            for (int k = 0; k < n; k++) {
                dup |= notes[k] == v;
            }
            if (!dup) {
                notes[n++] = v;
            }
        }
        count = n;
    }
    if (tr->mode != SEQ_MODE_MULTI) {
        harm_record(tr, notes, count);
    }
    release_voices(s, t);       /* a new hit cuts the previous one */
    tr->arp_run = 0;
    tr->rat_left = 0;
    memcpy(tr->rp_note, notes, (size_t)count);
    tr->rp_n = (uint8_t)count;
    tr->rp_vel = (uint8_t)base_vel;
    tr->rp_fresh = true;
    int gate = seq_gate_ticks(st->gate, tperiod(s, tr));
    if (tr->mode == SEQ_MODE_SAGA) {                /* a share of the stage, or of one of its repeats */
        gate = tr->rep_sub * (st->gate > 100 ? 100 : st->gate) / 100;
        gate = gate < 1 ? 1 : gate;
    }
    if (s->perf.m_gate != 100) {
        gate = gate * s->perf.m_gate / 100;
        gate = gate < 1 ? 1 : gate;
    }
    if (tr->mode != SEQ_MODE_SAGA && (SEQ_REP_HITS(st) > 1 || SEQ_REP_LEN(st) > 1)) {      /* a repeated step: the gate scales with the time between hits */
        if (seq_rep_applies(tr->mode)) {
            gate = gate * slot / tperiod(s, tr);
            gate = gate < 1 ? 1 : gate;
            gate = tr->rep_count > 1 && gate > slot ? slot : gate;
        }
    }
    if (seq_arp_applies(tr)) {          /* the notes become an arpeggio for as long as the gate lasts */
        memcpy(tr->arp_src, notes, (size_t)count);
        tr->arp_n = (uint8_t)count;
        tr->arp_vel = (uint8_t)hum_vel(s, tr, base_vel);
        tr->arp_k = 0;
        tr->arp_cnt = 0;
        if (tr->arp.len == 0) {
            tr->arp_run = (uint16_t)lfo_apply(s, t, SEQ_LFO_GATE, gate, 1, 16000);
        } else if (tr->arp.len >= SEQ_ARP_LEN_NEXT) {
            tr->arp_run = 0xFFFF;               /* until the next step that plays cuts it */
        } else {
            tr->arp_run = (uint16_t)(tr->arp.len * tperiod(s, tr));
        }
        return;
    }
    gate = lfo_apply(s, t, SEQ_LFO_GATE, gate, 1, tr->mode == SEQ_MODE_SAGA ? 65000 : 16000);
    int strum = tr->mode == SEQ_MODE_CHORD && tr->chord.strum <= SEQ_STRUM_MAX ? tr->chord.strum : 0;
    if (tr->mode == SEQ_MODE_CHORD && tr->lfo.on && tr->lfo.dest == SEQ_LFO_STRUM) {
        strum += seq_lfo_value(s, t) * 12 / 1000;           /* +/-12 ticks around the setting */
        strum = strum < 0 ? 0 : strum > SEQ_STRUM_MAX ? SEQ_STRUM_MAX : strum;
    }
    int vel = lfo_apply(s, t, SEQ_LFO_VEL, base_vel, 1, 127);
    int hits = SEQ_RAT_HITS(st);
    int sub = slot / hits;
    if (sub < 2) {
        hits = 1;                               /* too fast to ratchet */
    }
    if (hits > 1) {
        int ramp = SEQ_RAT_RAMP(st);
        int hit_gate = tr->mode == SEQ_MODE_SAGA ? sub * (st->gate > 100 ? 100 : st->gate) / 100 : gate * sub / SEQ_STEP_TICKS;
        hit_gate = hit_gate < 1 ? 1 : hit_gate > sub ? sub : hit_gate;
        memcpy(tr->rat_note, notes, (size_t)count);
        tr->rat_n = (uint8_t)count;
        tr->rat_vel = (uint8_t)vel;
        tr->rat_ramp = (uint8_t)ramp;
        tr->rat_gate = (uint16_t)hit_gate;
        tr->rat_sub = tr->rat_cnt = (uint16_t)sub;
        tr->rat_k = 1;
        tr->rat_left = (uint8_t)(hits - 1);
        play_notes(s, t, notes, count, hum_vel(s, tr, rat_vel_at(vel, ramp, 0, hits)), hit_gate, strum, hum_delay(s, tr));
        return;
    }
    play_notes(s, t, notes, count, hum_vel(s, tr, vel), gate, strum, hum_delay(s, tr));
}


/* The next hit of a repeated step. */
static void repeat_service(seq_t *s, int t)
{
    seq_track_t *tr = &s->track[t];
    if (!tr->rep_left) {
        return;
    }
    if (silent(s, tr, t)) {
        tr->rep_left = 0;
        return;
    }
    if (--tr->rep_cnt) {
        return;
    }
    tr->rep_cnt = tr->rep_sub;
    int k = tr->rep_k++;
    tr->rep_left--;
    emit(s, t, &tr->pat.steps[tr->rep_step], k);
}

static void trigger(seq_t *s, int t)
{
    seq_track_t *tr = &s->track[t];
    tr->rep_left = 0;
    if (silent(s, tr, t) || (tr->live_n && seq_arp_applies(tr))) {     /* the keyboard has the track */
        return;
    }
    if (tr->mode == SEQ_MODE_STOCH && (int)(seq_random(s) % 100) < tr->stoch.mutate) {
        seq_stoch_roll_step(s, t, tr->pos);         /* evolve: this step is new */
    }
    const seq_step_t *st = &tr->pat.steps[tr->pos];
    if (tr->mode == SEQ_MODE_SAGA && (!seq_saga_on(st) || seq_saga_muted(st))) {
        return;
    }
    if (st->lock <= 127) {                          /* a parameter lock: its control change goes out with the step */
        tr->lock_val = st->lock;
        if (s->io.cc) {
            s->io.cc(s->io.ctx, t, tr->lock_cc & 0x7F, st->lock);
        }
    }
    uint8_t notes[SEQ_POLY];
    int count;
    bool own_len = false;
    for (int l = 0; tr->mode == SEQ_MODE_MULTI && l < SEQ_LANES; l++) {
        own_len |= tr->lane_len[l] != 0;
    }
    if (tr->mode == SEQ_MODE_DOMINO) {
        count = seq_dom_trig(st) ? 1 : 0;
        notes[0] = 0;                               /* the notes come from the note sequence, hit by hit */
    } else if (own_len) {
        count = lane_hits(tr, notes, &st);
    } else {
        count = seq_step_notes(st, tr->mode, notes);
    }
    if (count == 0) {
        return;
    }
    if (tr->mode == SEQ_MODE_SAGA && seq_saga_rand(st)) {          /* the chord strays together, along the scale */
        int r = seq_saga_rand(st);
        int d = (int)(seq_random(s) % (uint32_t)(2 * r + 1)) - r;
        for (int i = 0; d && i < count; i++) {
            notes[i] = (uint8_t)scale_move(s, notes[i], d);
        }
    }
    if (tr->mode != SEQ_MODE_DOMINO) {
        perf_random(s, t, notes, &count);
        if (count == 0) {
            return;
        }
    }
    int prob;
    if (st->prob >= SEQ_COND_BASE) {                /* a trig condition: deterministic, the DENS macro still thins the notes */
        bool ok = cond_eval(s, t, st->prob);
        prob = (s->perf.fx & SEQ_PF_ALL) ? 100 : ok ? s->perf.m_dens : 0;
    } else {
        prob = mod_param(s, t, SEQ_MD_PROB, st->prob, 100, 0, 100);
        prob = (s->perf.fx & SEQ_PF_ALL) ? 100 : prob * s->perf.m_dens / 100;
    }
    if (prob < 100) {
        bool pass = (int)(seq_random(s) % 100) < prob;
        if (st->prob < 100) {
            s->track[t].cond_ok = pass;             /* a rolled percentage counts as an evaluated condition */
        }
        if (!pass) {
            return;
        }
    }
    memcpy(tr->rep_note, notes, (size_t)count);
    tr->rep_count = (uint8_t)count;
    tr->rep_step = (uint8_t)tr->pos;
    int period = tperiod(s, tr), hits = 1, len = 1;
    if (seq_rep_applies(tr->mode)) {
        hits = SEQ_REP_HITS(st);
        len = tr->mode == SEQ_MODE_SAGA ? seq_saga_dur(st) : SEQ_REP_LEN(st);     /* a stage's repeats spread over it */
    }
    int slot = period * len / hits;
    if (slot < 2) {
        hits = 1;
        slot = period * len;
    }
    tr->rep_sub = tr->rep_cnt = (uint16_t)slot;
    tr->rep_k = 1;
    tr->rep_left = (uint8_t)(hits - 1);
    emit(s, t, st, 0);
}

/* ---------------------------------------------------------------- CV / gate assignment */

void seq_out_default(seq_out_t *o, bool gate, int mode, int src)
{
    o->src = (uint8_t)(src < 0 || src >= SEQ_TRACKS ? 0 : src);
    o->a = o->b = o->c = 0;
    if (gate) {
        o->mode = (uint8_t)(mode < 0 || mode >= SEQ_GTM_COUNT ? 0 : mode);
        switch (o->mode) {
        case SEQ_GTM_GATE:   o->a = SEQ_GK_GATE; o->b = 10; break;
        case SEQ_GTM_CLOCK:  o->a = 2; break;                   /* 4 pulses per quarter note */
        case SEQ_GTM_ACCENT: o->a = 100; break;
        default:             o->a = 0; o->b = 50; break;        /* THRESH: the LFO, 50 % */
        }
    } else {
        o->mode = (uint8_t)(mode < 0 || mode >= SEQ_CVM_COUNT ? 0 : mode);
        switch (o->mode) {
        case SEQ_CVM_PITCH: o->b = 24; break;
        case SEQ_CVM_ENV:   o->a = 10; o->b = 30; break;
        default: break;
        }
    }
}

void seq_out_normalise(seq_out_t *o, bool gate)
{
    int mode = o->mode;
    seq_out_t d;
    seq_out_default(&d, gate, mode, o->src);
    if (mode >= (gate ? SEQ_GTM_COUNT : SEQ_CVM_COUNT)) {
        *o = d;
        return;
    }
    o->src = d.src;
    if (gate) {
        switch (mode) {
        case SEQ_GTM_GATE:
            o->a = o->a < SEQ_GK_COUNT ? o->a : SEQ_GK_GATE;
            o->b = o->b < 1 ? 1 : o->b > 100 ? 100 : o->b;
            o->c = o->c > SEQ_LANES ? 0 : o->c;
            break;
        case SEQ_GTM_CLOCK:
            o->a = o->a < SEQ_CLK_OUTS ? o->a : 2;
            o->b = o->c = 0;
            break;
        case SEQ_GTM_ACCENT:
            o->a = o->a < 1 ? 1 : o->a > 127 ? 127 : o->a;
            o->b = 0;
            o->c = o->c > SEQ_LANES ? 0 : o->c;
            break;
        default:
            o->a = o->a < SEQ_MODSRC_COUNT ? o->a : 0;
            o->b = o->b > 100 ? 100 : o->b;
            o->c = 0;
            break;
        }
    } else {
        switch (mode) {
        case SEQ_CVM_PITCH:
            o->a = o->a > SEQ_POLY ? 0 : o->a;
            o->b = o->b > 48 ? 24 : o->b;
            o->c = o->c > 1 ? 0 : o->c;
            break;
        case SEQ_CVM_ENV:
            o->a = o->a > 99 ? 99 : o->a;
            o->b = o->b > 99 ? 99 : o->b;
            o->c = 0;
            break;
        case SEQ_CVM_MOD:
            o->a = o->a < SEQ_MODSRC_COUNT ? o->a : 0;
            o->b = o->c = 0;
            break;
        default:
            o->a = o->b = o->c = 0;
            break;
        }
    }
}

bool seq_out_is_default(const seq_out_t *o, bool gate, int index)
{
    seq_out_t d;
    seq_out_default(&d, gate, gate ? SEQ_GTM_GATE : SEQ_CVM_PITCH, index);
    return o->src == d.src && o->mode == d.mode && o->a == d.a && o->b == d.b && o->c == d.c;
}

int seq_pitch_mv(int format, int note)
{
    return format == 1 ? (note - 36) * 100 : (note - 36) * 1000 / 12;       /* 1.2 V/oct, or 1 V/oct */
}

int seq_env_ms(int a)
{
    a = a < 0 ? 0 : a > 99 ? 99 : a;
    return 1 + a * a * 20 / 100;
}

static const char *const cvm_names[SEQ_CVM_COUNT] = {"PITCH", "VELOCITY", "ENVELOPE", "MOD"};
static const char *const gtm_names[SEQ_GTM_COUNT] = {"GATE", "CLOCK", "ACCENT", "THRESH"};
static const char *const msrc_names[SEQ_MODSRC_COUNT] = {"LFO", "LOCK", "LANE1", "LANE2", "LANE3", "LANE4"};
const char *seq_cv_mode_label(int m) { return cvm_names[m < 0 || m >= SEQ_CVM_COUNT ? 0 : m]; }
const char *seq_gate_mode_label(int m) { return gtm_names[m < 0 || m >= SEQ_GTM_COUNT ? 0 : m]; }
const char *seq_modsrc_label(int s) { return msrc_names[s < 0 || s >= SEQ_MODSRC_COUNT ? 0 : s]; }

int seq_modsrc_value(const seq_t *s, int t, int src)
{
    const seq_track_t *tr = &s->track[t < 0 || t >= SEQ_TRACKS ? 0 : t];
    if (src == 0) {
        return tr->lfo.on ? (seq_lfo_value(s, t) + 1000) / 2 : 0;
    }
    if (src == 1) {
        return tr->lock_val < 0 ? 0 : tr->lock_val * 1000 / 127;
    }
    int l = src - 2;
    return l < SEQ_MODL && !tr->mmuted[l] ? (int)tr->mv[l] : 0;
}

/* ---------------------------------------------------------------- modulation on the CV outputs */

static const char *const cv_mode_names[SEQ_CV_MODES] = {"PITCH", "LFO", "LOCK"};
const char *seq_cv_mode_name(int m) { return cv_mode_names[m < 0 || m >= SEQ_CV_MODES ? 0 : m]; }

/* A track's modulation value, 0-1000: its LFO (0 when the LFO is off), or the last lock value that played. */
int seq_cv_mod(const seq_t *s, int t)
{
    const seq_track_t *tr = &s->track[t];
    if (tr->cv_mode == SEQ_CV_LFO) {
        return tr->lfo.on ? (seq_lfo_value(s, t) + 1000) / 2 : 0;
    }
    if (tr->cv_mode == SEQ_CV_LOCK) {
        return tr->lock_val < 0 ? 0 : tr->lock_val * 1000 / 127;
    }
    return 0;
}

static const uint8_t nudge_ticks[7] = {1, 2, 3, 4, 6, 9, 12};

/* A stored ratchet byte with an unknown timing code (15) dropped. */
uint8_t seq_rat_clean(uint8_t r)
{
    return (r >> 4) > 14 ? (uint8_t)(r & 0x0F) : r;
}

int seq_nudge_get(const seq_step_t *st)
{
    int c = st->rat >> 4;
    return c == 0 || c > 14 ? 0 : c <= 7 ? nudge_ticks[c - 1] : -nudge_ticks[c - 8];
}

int seq_nudge_step(int ticks, int delta)
{
    int list[15];                                               /* -12 .. +12: 15 values, the middle is 0 */
    for (int i = 0; i < 7; i++) {
        list[i] = -nudge_ticks[6 - i];
        list[8 + i] = nudge_ticks[i];
    }
    list[7] = 0;
    int best = 7, bd = 1000;
    for (int i = 0; i < 15; i++) {
        int d = list[i] > ticks ? list[i] - ticks : ticks - list[i];
        if (d < bd) {
            bd = d;
            best = i;
        }
    }
    best += delta;
    return list[best < 0 ? 0 : best > 14 ? 14 : best];
}

void seq_nudge_set(seq_step_t *st, int ticks)
{
    int v = seq_nudge_step(ticks, 0), c = 0;
    for (int i = 0; i < 7 && v; i++) {
        if (v == nudge_ticks[i]) c = 1 + i;
        if (v == -nudge_ticks[i]) c = 8 + i;
    }
    st->rat = (uint8_t)((st->rat & 0x0F) | (c << 4));
}

void seq_nudge_name(int ticks, char out[9])
{
    if (ticks == 0) {
        memcpy(out, "OFF", 4);
    } else {
        snprintf(out, 9, "%+d", ticks);
    }
}

/* "OFF" for a plain step, else "3X", "4X+" (louder) or "2X-" (softer). */
const char *seq_ratchet_name(const seq_step_t *st, char out[8])
{
    int n = SEQ_RAT_HITS(st);
    if (n < 2) {
        memcpy(out, "OFF", 4);
    } else {
        out[0] = (char)('0' + n);
        out[1] = 'X';
        out[2] = SEQ_RAT_RAMP(st) == 1 ? '+' : SEQ_RAT_RAMP(st) == 2 ? '-' : 0;
        out[3] = 0;
    }
    return out;
}

/* A held Perform repeat pad: the track's last notes again, unless a step has just sounded or the keyboard has the track. */
static void perf_repeat(seq_t *s, int t, uint32_t e)
{
    seq_track_t *tr = &s->track[t];
    int rr = s->perf.retrig[t];
    if (rr && !tr->rp_fresh && tr->rp_n && e % (uint32_t)rr == 0 && !silent(s, tr, t) && !(tr->live_n && seq_arp_applies(tr))) {
        seq_release_track(s, t);
        play_notes(s, t, tr->rp_note, tr->rp_n, hum_vel(s, tr, tr->rp_vel), rr * 3 / 4 > 0 ? rr * 3 / 4 : 1, 0, hum_delay(s, tr));
    }
}

/* ---------------------------------------------------------------- drift */

#define DRIFT_MAGIC     93          /* in note[0] of step 9: the settings have been written */
#define DRIFT_BEAT      (4 * SEQ_STEP_TICKS)
#define DRIFT_BAR       (4 * DRIFT_BEAT)

int seq_drift_beats(int rate)
{
    static const uint8_t beats[SEQ_DRIFT_RATES] = {0, 1, 2, 3, 5, 7, 9, 11, 13, 17, 19, 23, 29, 31, 37, 41, 53, 61};
    return rate > 0 && rate < SEQ_DRIFT_RATES ? beats[rate] : 0;
}

void seq_drift_get(const seq_pattern_t *p, seq_drift_t *g)
{
    const uint8_t *n = p->steps[8].note, *f = p->steps[9].note;
    if (n[0] != DRIFT_MAGIC) {
        *g = (seq_drift_t){60, 80, 30, 2, 17, 0, 0};
        return;
    }
    g->density = n[1] <= 100 ? n[1] : 60;
    g->length = n[2] >= 10 && n[2] <= 100 ? n[2] : 80;
    g->change = n[3] <= 100 ? n[3] : 30;
    g->bright = n[4] <= 4 ? n[4] : 2;
    g->seed = n[5] & 127;
    g->frozen = n[6] == 1;
    g->frozen_bar = (uint16_t)((f[0] & 127) | (f[1] & 127) << 7);
}

static void drift_lane_default(int lane, seq_dlane_t *l)
{
    static const uint8_t role[SEQ_LANES] = {SEQ_DRIFT_SPARKLE, SEQ_DRIFT_MELODY, SEQ_DRIFT_MELODY, SEQ_DRIFT_PAD,
                                            SEQ_DRIFT_PAD, SEQ_DRIFT_DRONE, SEQ_DRIFT_PAD, SEQ_DRIFT_DRONE};
    static const uint8_t on[SEQ_LANES] = {1, 1, 0, 1, 1, 1, 0, 0};
    *l = (seq_dlane_t){role[lane], (uint8_t)lane, 2, 100, on[lane]};
}

void seq_drift_lane_get(const seq_pattern_t *p, int lane, seq_dlane_t *l)
{
    const uint8_t *n = p->steps[lane].note;
    drift_lane_default(lane, l);
    if (p->steps[8].note[0] != DRIFT_MAGIC) {
        return;
    }
    l->role = n[0] < SEQ_DRIFT_ROLES ? n[0] : l->role;
    l->chan = n[1] < 16 ? n[1] : l->chan;
    l->octave = n[2] <= 4 ? n[2] : 2;
    l->level = n[3] <= 127 ? n[3] : 100;
    l->on = n[4] == 1;
    if (p->steps[9].note[2] != DRIFT_MAGIC) {           /* the lanes' own choices have not been written */
        return;
    }
    const uint8_t *x = p->steps[10 + lane].note;
    l->rate = x[0] < SEQ_DRIFT_RATES ? x[0] : 0;
    l->chance = x[1] <= 21 ? x[1] : 0;
    l->len = x[2] <= 20 ? x[2] : 0;
    l->notes = x[3] < SEQ_DRIFT_NOTESETS ? x[3] : 0;
    l->range = x[4] <= 3 ? x[4] : 0;
    l->phrase = x[5] <= 16 ? x[5] : 0;
    l->vary = x[6] <= 11 ? x[6] : 0;
}

static void drift_write_lane(seq_pattern_t *p, int lane, const seq_dlane_t *l)
{
    uint8_t *n = p->steps[lane].note;
    n[0] = l->role; n[1] = l->chan; n[2] = l->octave; n[3] = l->level; n[4] = l->on;
    uint8_t *x = p->steps[10 + lane].note;
    x[0] = l->rate; x[1] = l->chance; x[2] = l->len; x[3] = l->notes; x[4] = l->range; x[5] = l->phrase; x[6] = l->vary;
}

static void drift_write(seq_pattern_t *p, const seq_drift_t *g)
{
    uint8_t *n = p->steps[8].note, *f = p->steps[9].note;
    n[0] = DRIFT_MAGIC; n[1] = g->density; n[2] = g->length; n[3] = g->change;
    n[4] = g->bright; n[5] = g->seed & 127; n[6] = g->frozen ? 1 : 0;
    f[0] = g->frozen_bar & 127; f[1] = (g->frozen_bar >> 7) & 127;
}

/* The first change writes all the settings, so that they are all there from then on. */
static void drift_init(seq_pattern_t *p)
{
    if (p->steps[8].note[0] == DRIFT_MAGIC) {
        return;
    }
    seq_drift_t g;
    seq_drift_get(p, &g);
    for (int l = 0; l < SEQ_LANES; l++) {
        seq_dlane_t d;
        drift_lane_default(l, &d);
        drift_write_lane(p, l, &d);
    }
    p->steps[9].note[2] = DRIFT_MAGIC;
    drift_write(p, &g);
}

void seq_drift_set(seq_pattern_t *p, const seq_drift_t *g)
{
    drift_init(p);
    drift_write(p, g);
}

void seq_drift_lane_set(seq_pattern_t *p, int lane, const seq_dlane_t *l)
{
    drift_init(p);
    if (p->steps[9].note[2] != DRIFT_MAGIC) {           /* settings from before there were any: every lane AUTO */
        for (int i = 0; i < SEQ_LANES; i++) {
            seq_dlane_t d;
            seq_drift_lane_get(p, i, &d);
            drift_write_lane(p, i, &d);
        }
        p->steps[9].note[2] = DRIFT_MAGIC;
    }
    drift_write_lane(p, lane, l);
}

static uint32_t drift_hash(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint32_t h = 2166136261u;
    const uint32_t v[4] = {a, b, c, d};
    for (int i = 0; i < 4; i++) {
        h = (h ^ v[i]) * 16777619u;
        h ^= h >> 15;
    }
    h *= 2246822519u;
    return h ^ (h >> 13);
}

/* The scale degree the chord of bar `bar` sits on: groups of four that start at home and share notes along the way. */
static int drift_chord(const seq_drift_t *g, uint32_t bar)
{
    static const uint8_t next[3][3] = {{5, 2, 3}, {3, 1, 5}, {4, 3, 1}};
    uint32_t bars = 8 - g->change * 6u / 100;               /* a chord lasts 2 to 8 bars */
    uint32_t n = bar / bars;
    if (g->frozen) {
        n = g->frozen_bar / bars / 4 * 4 + n % 4;           /* frozen: the same four chords round and round */
    }
    return n % 4 == 0 ? 0 : next[n % 4 - 1][drift_hash(g->seed, n / 4, n % 4, 99) % 3];
}

int seq_drift_root(const seq_t *s, const seq_pattern_t *p)
{
    seq_drift_t g;
    seq_drift_get(p, &g);
    int d = drift_chord(&g, elapsed_ticks(s) / DRIFT_BAR), pc = s->scale_root;
    while (d-- > 0) {
        pc = scale_move(s, 60 + pc, 1) % 12;
    }
    return pc;
}

/* A new note may not sit a semitone from, or double, one that is still sounding. */
static bool drift_fits(const seq_track_t *tr, int lane, int note)
{
    for (int v = 0; v < SEQ_LANES; v++) {
        if (v != lane && tr->voice[v].remaining) {
            int d = note - tr->voice[v].note;
            d = d < 0 ? -d : d;
            if (d == 0 || d % 12 == 1 || d % 12 == 11) {
                return false;
            }
        }
    }
    return true;
}

/* One tick of a DRIFT track: each lane has its own cycle, and plays when it comes round. Note-offs are the voices'. */
static void drift_service(seq_t *s, int t)
{
    static const uint8_t cycle[SEQ_DRIFT_ROLES][4] = {{29, 31, 37, 41}, {11, 13, 17, 19}, {2, 3, 5, 7}, {7, 11, 13, 17}};
    static const uint8_t tones[SEQ_DRIFT_ROLES][6] = {{0, 4, 0, 4, 0, 4}, {0, 2, 4, 6, 2, 4}, {0, 1, 2, 4, 5, 7}, {6, 8, 4, 1, 6, 8}};
    static const uint8_t length[SEQ_DRIFT_ROLES] = {2, 3, 5, 4}, octave[SEQ_DRIFT_ROLES] = {3, 4, 5, 6}, loud[SEQ_DRIFT_ROLES] = {58, 54, 68, 52};
    seq_track_t *tr = &s->track[t];
    uint32_t e = elapsed_ticks(s);
    if (silent(s, tr, t) || e % SEQ_STEP_TICKS) {
        return;
    }
    seq_drift_t g;
    seq_drift_get(&tr->pat, &g);
    for (int lane = 0; lane < SEQ_LANES; lane++) {
        seq_dlane_t l;
        seq_drift_lane_get(&tr->pat, lane, &l);
        if (!l.on) {
            continue;
        }
        uint32_t beats = l.rate ? (uint32_t)seq_drift_beats(l.rate) : cycle[l.role][lane % 4];
        uint32_t period = beats * DRIFT_BEAT;
        /* drones and the first pads open the piece; the others come in one by one */
        uint32_t phase = l.role <= SEQ_DRIFT_PAD && lane < 6 ? 0 : drift_hash(g.seed, lane, 7, 7) % beats * DRIFT_BEAT;
        if (e < phase || (e - phase) % period) {
            continue;
        }
        uint32_t k = (e - phase) / period;
        uint32_t len = l.phrase ? l.phrase : length[l.role] + (l.role == SEQ_DRIFT_MELODY ? lane % 3 : 0u);
        uint32_t slot = k % len;
        uint32_t pass = g.frozen ? g.frozen_bar * (uint32_t)DRIFT_BAR / (period * len) : k / len;
        uint32_t gen = (pass * g.change + drift_hash(g.seed, lane, slot, 1) % 100) / 100;     /* a slot changes now and then */
        uint32_t x = drift_hash(g.seed, lane * 16u + l.role, slot, gen);
        uint32_t chance = l.role == SEQ_DRIFT_DRONE ? (g.density ? 50u + g.density / 2u : 0)
                          : l.role == SEQ_DRIFT_PAD ? (g.density ? 30u + g.density * 7u / 10u : 0)
                          : l.role == SEQ_DRIFT_MELODY ? g.density : g.density * 2u / 5u;
        if (l.chance) {
            chance = (l.chance - 1u) * 5u;
        }
        if ((x >> 8) % 100 >= chance) {
            continue;                                       /* a rest: what sounds goes on to its end */
        }
        seq_voice_t *v = &tr->voice[lane];
        if (v->remaining) {
            v->remaining = 0;
            tr->out_ch = v->ch;
            s->io.note_off(s->io.ctx, t, v->note);
            tr->out_ch = 0;
        }
        int oct = octave[l.role] + l.octave - 2 + (g.bright > 2 && l.role >= SEQ_DRIFT_MELODY) + (g.bright > 3)
                  - (g.bright < 2 && l.role >= SEQ_DRIFT_PAD) - (g.bright < 1);
        static const uint8_t sets[SEQ_DRIFT_NOTESETS][7] = {{0}, {0}, {0, 4}, {0, 2, 4}, {6, 8, 1, 5}, {0, 1, 2, 3, 4, 5, 6}};
        static const uint8_t set_len[SEQ_DRIFT_NOTESETS] = {6, 1, 2, 3, 4, 7};
        if (l.range > 1) {
            oct += (int)((x >> 24) % l.range);
        }
        int chord = drift_chord(&g, e / DRIFT_BAR), note = -1;
        for (unsigned i = 0; i < set_len[l.notes] && note < 0; i++) {   /* the chosen tone, or the next one that fits */
            unsigned at = (x + i) % set_len[l.notes];
            int deg = chord + (l.notes ? sets[l.notes][at] : tones[l.role][at]);
            int n = scale_move(s, 12 * (oct + 1) + s->scale_root, deg) + song_transpose(s) + perf_transpose(s);
            if (n >= 0 && n <= 127 && drift_fits(tr, lane, n)) {
                note = n;
            }
        }
        if (note < 0) {
            continue;
        }
        uint32_t share = l.role == SEQ_DRIFT_DRONE ? 50u + g.length / 2u : g.length;
        if (l.len) {
            share = l.len * 10u;
        }
        uint32_t dur = period * share / 100 * (uint32_t)s->perf.m_gate / 100;
        int raw = loud[l.role] + (int)((x >> 16) % 16);
        if (l.vary) {
            int v_range = (l.vary - 1) * 5;
            raw = loud[l.role] + 8 + (int)((x >> 16) % (uint32_t)(2 * v_range + 1)) - v_range;
        }
        int vel = raw * l.level / 100;
        v->note = (uint8_t)note;
        v->vel = (uint8_t)(vel < 1 ? 1 : vel > 127 ? 127 : vel);
        v->ch = (uint8_t)(l.chan + 1);
        v->delay = 0;
        v->gate = v->remaining = (uint16_t)(dur < 1 ? 1 : dur > 65000 ? 65000 : dur);
        tr->out_ch = v->ch;
        s->io.note_on(s->io.ctx, t, v->note, v->vel);
        tr->out_ch = 0;
    }
}

void seq_tick(seq_t *s)
{
    uint32_t e = elapsed_ticks(s);
    song_service(s, e);
    if (s->perf.queued >= 0 && e % SEQ_BAR_TICKS == 0) {        /* a pattern launched from the Perform page starts on the bar */
        int q = s->perf.queued;
        s->perf.queued = -1;
        if (q != s->pattern && seq_pattern_select(s, q)) {
            for (int t = 0; t < SEQ_TRACKS; t++) {
                s->track[t].restart = true;
            }
        }
    }

    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_track_t *tr = &s->track[t];
        if (s->perf.cyc[t] && e % (uint32_t)seq_cycle_unit_ticks(s->perf.cyc_unit) == 0 && cycle_stopped(s, t)) {   /* a stop part begins on a unit boundary: cut what still sounds */
            seq_release_track(s, t);
        }
        for (int v = 0; v < SEQ_POLY; v++) {
            seq_voice_t *vo = &tr->voice[v];
            if (vo->delay) {
                if (--vo->delay == 0) {
                    vo->remaining = vo->gate;
                    s->io.note_on(s->io.ctx, t, vo->note, vo->vel);
                }
            } else if (vo->remaining && --vo->remaining == 0) {
                tr->out_ch = vo->ch;
                s->io.note_off(s->io.ctx, t, vo->note);
                tr->out_ch = 0;
            }
        }
        mod_service(s, t);
        lfo_service(s, t);
        ratchet_service(s, t);
        repeat_service(s, t);
        if (tr->mode == SEQ_MODE_DRIFT) {
            tr->rp_fresh = false;
            tr->pending = false;
            drift_service(s, t);
            continue;
        }
        if (tr->mode == SEQ_MODE_MATRIX) {
            tr->rp_fresh = false;
            matrix_service(s, t);
            tr->pending = false;
            perf_repeat(s, t, e);
            continue;
        }
        /* Each track counts its own steps: a step is `period` ticks, every odd one swung. */
        int period = tperiod(s, tr);
        /*
         * Each step is decided `lead` ticks (up to half a step) before its grid line, so that micro-timing can start it early,
         * and then starts on its grid line plus its swing and nudge. A pass or a pattern that starts is decided on the spot.
         */
        int lead = period / 2 > SEQ_NUDGE_MAX ? SEQ_NUDGE_MAX : period / 2;
        uint32_t ea = e + (uint32_t)lead;
        int ph = (int)(ea % (uint32_t)period);
        bool fresh = (tr->restart || tr->pos < 0) && e % (uint32_t)period == 0;
        bool decide = ph == 0 || fresh;
        if (fresh) {
            ea = e;                                     /* this step is on its grid line already */
            tr->pending = false;                        /* what was decided before belonged to the old pass */
        } else if (ph == 0 && tr->pending) {
            tr->pending = false;                        /* a step nudged late is started before the next is decided */
            tr->ppos = tr->pos;
            tr->lane_shown = tr->lane_clock;
            trigger(s, t);
        }
        int sw = tr->swing >= 50 && tr->swing <= 75 ? tr->swing : s->swing;     /* the track's own swing, or the global one */
        if (s->perf.fx2 & SEQ_PF2_SWING) {                                      /* the swing pad: +12 points, up to 75 */
            sw = sw + 12 > 75 ? 75 : sw + 12;
        }
        int offset = (((fresh ? e : ea) / (uint32_t)period) & 1) ? (sw - 50) * period / 50 : 0;
        if (decide && tr->hold && !(tr->restart || tr->pos < 0)) {
            tr->hold--;                                 /* a repeated step lasts its whole length */
        } else if (decide) {
            if (tr->restart || tr->pos < 0) {           /* a pass starts over with the transport and with a new pattern */
                tr->cycle = 0;
                tr->lane_clock = 0;
                tr->dom_next = 0;
                tr->cstep = 0;
                tr->looped = false;
            } else {
                int lo, hi;
                play_window(s, tr, &lo, &hi);
                int n = tr->mode == SEQ_MODE_SAGA ? saga_count(tr) : hi - lo + 1;
                int steps = tr->pat.dir == SEQ_PINGPONG && n > 1 ? 2 * n - 2 : n;
                tr->lane_clock++;
                if (++tr->cstep >= steps) {
                    tr->cstep = 0;
                    tr->cycle = (uint16_t)((tr->cycle + 1) % 840);
                    tr->looped = true;
                }
            }
            tr->pos = (int8_t)(tr->mode == SEQ_MODE_SAGA ? saga_next(s, tr) : next_pos(s, tr));
            if (tr->pos < 0) {                          /* a Saga track without a stage */
                tr->pending = false;
                tr->hold = 0;
                tr->ppos = -1;
            } else {
            tr->pending = true;
            const seq_step_t *next = &tr->pat.steps[tr->pos];
            tr->hold = (uint8_t)(seq_rep_applies(tr->mode) && (tr->mode == SEQ_MODE_DOMINO ? seq_dom_trig(next) : !seq_step_empty(next))
                                 ? SEQ_REP_LEN(next) - 1 : 0);
            if (tr->mode == SEQ_MODE_SAGA) {
                tr->hold = (uint8_t)(seq_saga_dur(next) - 1);
            }
            int nudge = seq_nudge_get(&tr->pat.steps[tr->pos]);
            nudge = nudge < -lead ? -lead : nudge;
            nudge = fresh && nudge < 0 ? 0 : nudge;     /* nothing came before the first step */
            tr->trig_e = e + (uint32_t)(fresh ? 0 : lead) + (uint32_t)(offset + nudge);
            }
        }
        tr->rp_fresh = false;
        if (tr->pending && (int32_t)(e - tr->trig_e) >= 0) {
            tr->pending = false;
            tr->ppos = tr->pos;
            tr->lane_shown = tr->lane_clock;
            trigger(s, t);
        }
        perf_repeat(s, t, e);
        arp_service(s, t);
    }

    if (++s->phase >= SEQ_STEP_TICKS) {
        s->phase = 0;
        s->slot++;
    }
}

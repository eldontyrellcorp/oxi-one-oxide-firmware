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

void seq_init(seq_t *s, seq_io_t io)
{
    memset(s, 0, sizeof(*s));
    s->io = io;
    s->swing = 50;
    s->rng = 0x2545F491u;
    s->scale_mask = 0xAB5;         /* C major until told otherwise */
    s->scale_root = 0;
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
        s->track[t].bank_msb = s->track[t].bank_lsb = s->track[t].program = SEQ_PC_OFF;
        s->track[t].lock_val = -1;
        static const uint8_t gm[SEQ_LANES] = {36, 38, 42, 46, 39, 41, 45, 49};   /* kick, snare, hats, clap, toms, crash */
        memcpy(s->track[t].lane_note, gm, SEQ_LANES);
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
            s->io.note_off(s->io.ctx, t, tr->voice[v].note);
        }
        tr->voice[v].delay = 0;         /* a strummed note that never started just doesn't */
    }
}

void seq_release_track(seq_t *s, int t)
{
    release_voices(s, t);
    s->track[t].arp_run = 0;
    s->track[t].rat_left = 0;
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
        s->track[t].pos = -1;
        s->track[t].back = false;
        s->track[t].pending = false;
    }
    s->phase = 0;
    s->slot = 0;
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

int seq_step_notes(const seq_step_t *st, int mode, uint8_t out[SEQ_POLY])
{
    int n = 0;
    for (int i = 0; i < SEQ_POLY; i++) {
        if (st->note[i] != SEQ_NOTE_NONE) {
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
            if (note != SEQ_NOTE_NONE && (note + semitones < 0 || note + semitones > 127)) {
                return false;
            }
        }
    }
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        for (int n = 0; n < SEQ_POLY; n++) {
            if (p->steps[i].note[n] != SEQ_NOTE_NONE) {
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
            if (note != SEQ_NOTE_NONE && (note + semitones < 0 || note + semitones > 127)) {
                return false;
            }
        }
    }
    for (int i = first; i < first + SEQ_PAGE_STEPS; i++) {
        for (int n = 0; n < SEQ_POLY; n++) {
            if (p->steps[i].note[n] != SEQ_NOTE_NONE) {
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
static uint8_t pat_tmp_b[SEQ_PAT_MAX] SEQ_CCM;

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
        bool poly = tr->mode == SEQ_MODE_POLY || tr->mode == SEQ_MODE_MULTI;
        bool mx = tr->mode == SEQ_MODE_MATRIX;
        out[n++] = (uint8_t)((poly ? 1 : 0) | (mx ? 2 : 0));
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
            for (int k = 0; k < (poly ? SEQ_POLY : 1); k++) {
                out[n++] = st->note[k];
            }
            out[n++] = st->vel;
            out[n++] = st->gate;
            out[n++] = st->prob;
            out[n++] = st->rat;
            out[n++] = st->lock;
        }
        if (mx) {
            memcpy(out + n, tr->mx.cell, sizeof(tr->mx.cell)); n += sizeof(tr->mx.cell);
            memcpy(out + n, tr->mx.len, SEQ_MX); n += SEQ_MX;
            memcpy(out + n, tr->mx.speed, SEQ_MX); n += SEQ_MX;
        }
    }
    return n;
}

#define PAT_MX_BYTES (SEQ_MX * SEQ_MX_CELLS + 2 * SEQ_MX)

/* Does the packed pattern hold together (and does it hold any step)? */
static bool pat_walk(const uint8_t *in, unsigned len, bool *any)
{
    unsigned n = 0;
    bool used = false;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        if (n + 13 > len) {
            return false;
        }
        uint8_t flags = in[n];
        if ((flags & ~3u) || in[n + 1] < 1 || in[n + 1] > SEQ_MAX_STEPS || in[n + 2] >= SEQ_DIR_COUNT) {
            return false;
        }
        unsigned steps = 0;
        for (int j = 0; j < 8; j++) {
            steps += (unsigned)__builtin_popcount(in[n + 5 + j]);
        }
        n += 13 + steps * (((flags & 1) ? SEQ_POLY : 1u) + 5u) + ((flags & 2) ? PAT_MX_BYTES : 0u);
        used |= steps > 0;
        if (n > len) {
            return false;
        }
    }
    if (any) {
        *any = used;
    }
    return n == len;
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
}

bool seq_pattern_unpack(seq_t *s, const uint8_t *in, unsigned len)
{
    if (!pat_walk(in, len, NULL)) {
        return false;
    }
    unsigned n = 0;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_track_t *tr = &s->track[t];
        seq_pattern_t *p = &tr->pat;
        uint8_t flags = in[n++];
        bool poly = flags & 1;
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
            for (int k = 0; k < (poly ? SEQ_POLY : 1); k++) {
                uint8_t v = in[n++];
                st->note[k] = v > 127 ? SEQ_NOTE_NONE : v;
            }
            st->vel = in[n] < 1 ? 1 : in[n] > 127 ? 127 : in[n]; n++;
            st->gate = in[n] < 1 ? 1 : in[n] > SEQ_GATE_MAX ? SEQ_GATE_MAX : in[n]; n++;
            st->prob = in[n] > 100 ? 100 : in[n]; n++;
            st->rat = in[n++] & 0x0F;
            st->lock = in[n] > 127 ? SEQ_LOCK_NONE : in[n]; n++;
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
        if (b->len[i] && ((unsigned)b->off[i] + b->len[i] > b->used || !pat_walk(b->data + b->off[i], b->len[i], NULL))) {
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
    unsigned nl = b->len[n];
    memcpy(pat_tmp_b, b->data + b->off[n], nl);
    bank_remove(b, n);
    bank_put(b, s->pattern, pat_tmp_a, cur);
    s->pattern = (uint8_t)n;
    load_live(s, pat_tmp_b, nl);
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
        }
        return false;
    }
    if (!s->bank || n < 0 || n >= SEQ_PATTERNS || !s->bank->len[n]) {
        return false;
    }
    bool any = false;
    pat_walk(s->bank->data + s->bank->off[n], s->bank->len[n], &any);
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
    switch (tr->pat.dir) {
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
static int stoch_pick(seq_t *s, seq_track_t *tr)
{
    int lo = tr->stoch.low, hi = tr->stoch.high;
    if (lo > hi) {
        int x = lo; lo = hi; hi = x;
    }
    uint32_t w[128], total = 0;
    for (int n = lo; n <= hi && n < 128; n++) {
        int pc = ((n - s->scale_root) % 12 + 12) % 12;
        uint32_t weight = 0;
        if (s->scale_mask & (1u << ((n % 12 + 12) % 12))) {
            weight = 1;
            if (tr->stoch.weights == SEQ_W_ROOT) {          /* root and fifth, then thirds */
                weight = pc == 0 ? 8 : pc == 7 ? 5 : (pc == 3 || pc == 4) ? 3 : 1;
            } else if (tr->stoch.weights == SEQ_W_WALK) {   /* near the last note */
                int dist = n > tr->stoch_last ? n - tr->stoch_last : tr->stoch_last - n;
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

int seq_mx_index(const seq_t *s, int t, int which)
{
    const seq_matrix_t *m = &s->track[t].mx;
    int len = m->len[which] < 1 ? 1 : m->len[which] > SEQ_MX_CELLS ? SEQ_MX_CELLS : m->len[which];
    return (int)((elapsed_ticks(s) / (uint32_t)seq_mx_period(m->speed[which])) % (uint32_t)len);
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
    return tr->arp.on && tr->mode != SEQ_MODE_MULTI && tr->mode != SEQ_MODE_MATRIX;
}

static int arp_period(const seq_arp_t *a)
{
    return arp_periods[a->rate < SEQ_ARP_RATES ? a->rate : 2];
}

static int arp_period_now(const seq_t *s, int t);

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
    const seq_lfo_t *l = &s->track[t].lfo;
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
    int m = arp_build(&tr->arp, src, n, list);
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
    int g = period * (tr->arp.gate < 10 ? 10 : tr->arp.gate > 100 ? 100 : tr->arp.gate) / 100;
    v->note = list[idx];
    v->vel = (uint8_t)lfo_apply(s, t, SEQ_LFO_VEL, vel, 1, 127);
    v->gate = (uint16_t)(g < 1 ? 1 : g);
    v->remaining = v->gate;
    v->delay = 0;
    s->io.note_on(s->io.ctx, t, v->note, v->vel);
}

/* The arp's step now: its rate, sped up or slowed down by an LFO aimed at it. */
static int arp_period_now(const seq_t *s, int t)
{
    const seq_track_t *tr = &s->track[t];
    int p = arp_period(&tr->arp);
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
        if (tr->arp_cnt == 0 && !tr->muted) {
            bool free_run = tr->lfo.on && tr->lfo.dest == SEQ_LFO_ARP;
            if (free_run || elapsed_ticks(s) % (uint32_t)arp_period(&tr->arp) == 0) {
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

static void matrix_service(seq_t *s, int t)
{
    seq_track_t *tr = &s->track[t];
    const seq_matrix_t *m = &tr->mx;
    if (elapsed_ticks(s) % (uint32_t)seq_mx_period(m->speed[MX_NOTE]) != 0 || tr->muted) {
        return;
    }
    uint8_t lvl[SEQ_MX];
    for (int k = 0; k < SEQ_MX; k++) {
        lvl[k] = m->cell[k][seq_mx_index(s, t, k)] & 7;
    }
    int pct = mx_prob[lvl[MX_PROB]];
    if (pct < 100 && (int)(seq_random(s) % 100) >= pct) {
        return;                                     /* this event is a rest */
    }
    int oct = (m->cell[MX_NOTE][seq_mx_index(s, t, MX_NOTE)] >> 3) & 3;
    int pitch = mx_pitch(s, t, lvl[MX_NOTE] + (lvl[MX_INTERVAL] - 3), oct > 2 ? 2 : oct);
    pitch += song_transpose(s);
    if (pitch < 0 || pitch > 127) {
        return;
    }
    seq_release_track(s, t);
    seq_voice_t *v = &tr->voice[0];
    v->note = (uint8_t)pitch;
    v->vel = (uint8_t)hum_vel(s, tr, lfo_apply(s, t, SEQ_LFO_VEL, 16 + lvl[MX_VELOCITY] * 15, 1, 127));
    v->gate = (uint16_t)lfo_apply(s, t, SEQ_LFO_GATE, mx_gate[lvl[MX_GATE]], 1, SEQ_GATE_TICKS_MAX);
    v->delay = 0;
    v->remaining = v->gate;
    int code = SEQ_MX_RAT(m->cell[MX_NOTE][seq_mx_index(s, t, MX_NOTE)]);
    int hits = mx_rat[code].hits;
    int period = seq_mx_period(m->speed[MX_NOTE]);
    int sub = period / hits;
    if (hits > 1 && sub >= 2) {                     /* a ratcheted cell: the first hit now, the rest at equal spacing */
        int hit_gate = v->gate * sub / period;
        hit_gate = hit_gate < 1 ? 1 : hit_gate > sub ? sub : hit_gate;
        int base = lfo_apply(s, t, SEQ_LFO_VEL, 16 + lvl[MX_VELOCITY] * 15, 1, 127);
        tr->rat_note[0] = v->note;
        tr->rat_n = 1;
        tr->rat_vel = (uint8_t)base;
        tr->rat_ramp = mx_rat[code].ramp;
        tr->rat_gate = (uint8_t)hit_gate;
        tr->rat_sub = tr->rat_cnt = (uint8_t)sub;
        tr->rat_k = 1;
        tr->rat_left = (uint8_t)(hits - 1);
        v->vel = (uint8_t)hum_vel(s, tr, rat_vel_at(base, mx_rat[code].ramp, 0, hits));
        v->gate = (uint8_t)hit_gate;
        v->remaining = v->gate;
    }
    s->io.note_on(s->io.ctx, t, v->note, v->vel);
}

/* Humanize: a random velocity offset (up to +/-30 at 100 %) and a random delay (up to 8 ticks at 100 %). */
static int hum_vel(seq_t *s, const seq_track_t *tr, int vel)
{
    int m = tr->hum_vel * 30 / 100;
    if (m <= 0) {
        return vel;
    }
    vel += (int)(seq_random(s) % (uint32_t)(2 * m + 1)) - m;
    return vel < 1 ? 1 : vel > 127 ? 127 : vel;
}

static int hum_delay(seq_t *s, const seq_track_t *tr)
{
    int m = tr->hum_time * 8 / 100;
    return m > 0 ? (int)(seq_random(s) % (uint32_t)(m + 1)) : 0;
}

/* Start the notes now, or `strum` ticks apart after `delay` ticks. */
static void play_notes(seq_t *s, int t, const uint8_t *notes, int count, int vel, int gate, int strum, int delay)
{
    seq_track_t *tr = &s->track[t];
    for (int i = 0; i < count; i++) {
        seq_voice_t *v = &tr->voice[i];
        v->note = notes[i];
        v->vel = (uint8_t)vel;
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
    if (tr->muted) {
        tr->rat_left = 0;
        return;
    }
    if (--tr->rat_cnt) {
        return;
    }
    release_voices(s, t);
    play_notes(s, t, tr->rat_note, tr->rat_n, rat_vel_at(tr->rat_vel, tr->rat_ramp, tr->rat_k, tr->rat_k + tr->rat_left),
               tr->rat_gate, 0, 0);
    tr->rat_k++;
    tr->rat_left--;
    tr->rat_cnt = tr->rat_sub;
}

static void trigger(seq_t *s, int t)
{
    seq_track_t *tr = &s->track[t];
    if (tr->muted || (tr->live_n && seq_arp_applies(tr))) {     /* the keyboard has the track */
        return;
    }
    if (tr->mode == SEQ_MODE_STOCH && (int)(seq_random(s) % 100) < tr->stoch.mutate) {
        seq_stoch_roll_step(s, t, tr->pos);         /* evolve: this step is new */
    }
    const seq_step_t *st = &tr->pat.steps[tr->pos];
    if (st->lock <= 127) {                          /* a parameter lock: its control change goes out with the step */
        tr->lock_val = st->lock;
        if (s->io.cc) {
            s->io.cc(s->io.ctx, t, tr->lock_cc & 0x7F, st->lock);
        }
    }
    uint8_t notes[SEQ_POLY];
    int count = seq_step_notes(st, tr->mode, notes);
    if (count == 0) {
        return;
    }
    if (tr->mode == SEQ_MODE_CHORD) {
        count = seq_chord_notes(notes[0], &tr->chord, notes);
        if (count == 0) {
            return;
        }
    } else if (tr->mode == SEQ_MODE_MULTI) {
        int n = 0;
        for (int i = 0; i < count; i++) {
            if (notes[i] < SEQ_LANES) {         /* a lane number becomes that lane's note */
                notes[n++] = tr->lane_note[notes[i]];
            }
        }
        count = n;
        if (count == 0) {
            return;
        }
    }
    int tp = tr->mode == SEQ_MODE_MULTI ? 0 : song_transpose(s);    /* the song's transpose; drums keep their notes */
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
    if (st->prob < 100 && seq_random(s) % 100 >= st->prob) {
        return;
    }
    seq_release_track(s, t);    /* a new step cuts the previous one */
    int gate = seq_gate_ticks(st->gate, seq_div_period(tr->div));
    if (seq_arp_applies(tr)) {          /* the notes become an arpeggio for as long as the gate lasts */
        memcpy(tr->arp_src, notes, (size_t)count);
        tr->arp_n = (uint8_t)count;
        tr->arp_vel = (uint8_t)hum_vel(s, tr, st->vel);
        tr->arp_k = 0;
        tr->arp_cnt = 0;
        if (tr->arp.len == 0) {
            tr->arp_run = (uint16_t)lfo_apply(s, t, SEQ_LFO_GATE, gate, 1, 16000);
        } else if (tr->arp.len >= SEQ_ARP_LEN_NEXT) {
            tr->arp_run = 0xFFFF;               /* until the next step that plays cuts it */
        } else {
            tr->arp_run = (uint16_t)(tr->arp.len * seq_div_period(tr->div));
        }
        return;
    }
    gate = lfo_apply(s, t, SEQ_LFO_GATE, gate, 1, 16000);
    int strum = tr->mode == SEQ_MODE_CHORD && tr->chord.strum <= SEQ_STRUM_MAX ? tr->chord.strum : 0;
    if (tr->mode == SEQ_MODE_CHORD && tr->lfo.on && tr->lfo.dest == SEQ_LFO_STRUM) {
        strum += seq_lfo_value(s, t) * 12 / 1000;           /* +/-12 ticks around the setting */
        strum = strum < 0 ? 0 : strum > SEQ_STRUM_MAX ? SEQ_STRUM_MAX : strum;
    }
    int vel = lfo_apply(s, t, SEQ_LFO_VEL, st->vel, 1, 127);
    int hits = SEQ_RAT_HITS(st);
    int sub = seq_div_period(tr->div) / hits;
    if (sub < 2) {
        hits = 1;                               /* too fast to ratchet */
    }
    if (hits > 1) {
        int ramp = SEQ_RAT_RAMP(st);
        int hit_gate = gate * sub / SEQ_STEP_TICKS;
        hit_gate = hit_gate < 1 ? 1 : hit_gate > sub ? sub : hit_gate;
        memcpy(tr->rat_note, notes, (size_t)count);
        tr->rat_n = (uint8_t)count;
        tr->rat_vel = (uint8_t)vel;
        tr->rat_ramp = (uint8_t)ramp;
        tr->rat_gate = (uint8_t)hit_gate;
        tr->rat_sub = tr->rat_cnt = (uint8_t)sub;
        tr->rat_k = 1;
        tr->rat_left = (uint8_t)(hits - 1);
        play_notes(s, t, notes, count, hum_vel(s, tr, rat_vel_at(vel, ramp, 0, hits)), hit_gate, strum, hum_delay(s, tr));
        return;
    }
    play_notes(s, t, notes, count, hum_vel(s, tr, vel), gate, strum, hum_delay(s, tr));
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

void seq_tick(seq_t *s)
{
    uint32_t e = elapsed_ticks(s);
    song_service(s, e);

    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_track_t *tr = &s->track[t];
        for (int v = 0; v < SEQ_POLY; v++) {
            seq_voice_t *vo = &tr->voice[v];
            if (vo->delay) {
                if (--vo->delay == 0) {
                    vo->remaining = vo->gate;
                    s->io.note_on(s->io.ctx, t, vo->note, vo->vel);
                }
            } else if (vo->remaining && --vo->remaining == 0) {
                s->io.note_off(s->io.ctx, t, vo->note);
            }
        }
        lfo_service(s, t);
        ratchet_service(s, t);
        if (tr->mode == SEQ_MODE_MATRIX) {
            matrix_service(s, t);
            tr->pending = false;
            continue;
        }
        /* Each track counts its own steps: a step is `period` ticks, every odd one swung. */
        int period = seq_div_period(tr->div);
        int ph = (int)(e % (uint32_t)period);
        int sw = tr->swing >= 50 && tr->swing <= 75 ? tr->swing : s->swing;     /* the track's own swing, or the global one */
        int offset = ((e / (uint32_t)period) & 1) ? (sw - 50) * period / 50 : 0;
        if (ph == 0) {
            tr->pos = (int8_t)next_pos(s, tr);
            tr->pending = true;
        }
        if (tr->pending && ph >= offset) {
            tr->pending = false;
            trigger(s, t);
        }
        arp_service(s, t);
    }

    if (++s->phase >= SEQ_STEP_TICKS) {
        s->phase = 0;
        s->slot++;
    }
}

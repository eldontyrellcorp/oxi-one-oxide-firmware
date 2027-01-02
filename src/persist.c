/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "persist.h"

#include <stddef.h>
#include <string.h>

#include "storage.h"

#define MAGIC           0x5153584Fu     /* "OXSQ" */
#define VERSION_LEGACY  3u              /* the old unnamed save format: still readable if found in a slot */
#define VERSION_NAMED   4u              /* named projects, before track modes: all tracks were poly */
#define VERSION_MODES   5u              /* + track modes and chord settings */
#define VERSION_LANES   6u              /* + multitrack lane notes */
#define VERSION_STOCH   7u              /* + stochastic settings */
#define VERSION_MX      8u              /* + matriceal matrices */
#define VERSION_OCT     9u              /* + an octave for each NOTE-matrix cell */
#define VERSION_FX      10u             /* + arpeggiator and LFO; steps of Mono/Chord/Stoch/Matrix tracks keep one note */
#define VERSION_DIV     11u             /* + clock division, lane channels, stochastic ranges, song, sync options */
#define VERSION_X       12u             /* + ratchets, parameter locks, humanize, track swing, CV modes, song transpose/jump/once;
                                           a project may now spill into a second sector */
#define VERSION_Y       13u             /* + bank select and program change per track */
#define VERSION_Z       14u             /* + a ratchet per NOTE cell of a Matrix track */
#define VERSION_W       15u             /* + patterns: the active one, each section's pattern, and the pattern pool in extra sectors */
#define VERSION_V       16u             /* + modulation lanes: their routing, and the live pattern's values after the pattern pool */
#define VERSION_H       17u             /* + the harmonizer source of each track */
#define VERSION_R       18u             /* + the CV and gate assignment: source track, mode and parameters of the 8 + 8 outputs */
#define VERSION_Q       19u             /* + a trig condition in the PROB cells of Matrix tracks */
#define VERSION_N       20u             /* + notes 5-8 of the steps of Poly and Multi tracks */
#define VERSION_A       21u             /* + repeat and accumulator: per track limits, then two bytes a step */
#define VERSION         22u             /* + Multi tracks: each lane's own length and level, at the very end */
#define SECTOR          4096u
#define SPILL_MAGIC     0x5053584Fu     /* "OXSP": the second sector of a version-12 project that outgrew the first */
#define EXT_MAGIC       0x5050584Fu     /* "OXPP": a sector of a version-15 project's pattern pool */
#define EXT_DATA        (SECTOR - 16u)

typedef struct __attribute__((packed)) {
    uint32_t magic, version, counter, crc;      /* crc covers the payload */
} header_t;

/* The step and pattern as versions 3-11 stored them: the raw structs are read from flash by the old loaders. */
typedef struct __attribute__((packed)) { uint8_t note[SEQ_POLY_V3], vel, gate, prob; } step_v3_t;
typedef struct __attribute__((packed)) {
    step_v3_t steps[SEQ_MAX_STEPS];
    uint8_t length, dir, def_vel, def_gate;
} pattern_v3_t;

typedef struct __attribute__((packed)) {
    persist_settings_t set;
    pattern_v3_t pat[SEQ_TRACKS];
    uint8_t muted[SEQ_TRACKS];
} payload3_t;

typedef struct __attribute__((packed)) {
    payload3_t base;
    char name[PROJECT_NAME_LEN + 1];
} payload_t;

typedef struct __attribute__((packed)) {
    uint8_t mode[SEQ_TRACKS];
    seq_chord_t chord[SEQ_TRACKS];
    uint8_t lane_note[SEQ_TRACKS][SEQ_LANES];   /* version 6 on */
    seq_stoch_t stoch[SEQ_TRACKS];              /* version 7 on */
    seq_matrix_t mx[SEQ_TRACKS];                /* version 8 on */
    uint8_t mx_base[SEQ_TRACKS];
    seq_arp_t arp[SEQ_TRACKS];                  /* version 10 on */
    seq_lfo_t lfo[SEQ_TRACKS];
    uint8_t div[SEQ_TRACKS];                    /* version 11 on */
    uint8_t lane_chan[SEQ_TRACKS][SEQ_LANES];
    uint8_t stoch2[SEQ_TRACKS][4];              /* svel_lo, svel_hi, sgate_lo, sgate_hi */
    seq_song_t song;
    seq_opts_t opts;
    uint8_t step_x[SEQ_TRACKS][SEQ_MAX_STEPS][2];   /* version 12 on: each step's ratchet and lock */
    uint8_t trk_x[SEQ_TRACKS][5];                   /* hum_time, hum_vel, swing, cv_mode, lock_cc */
    uint8_t trk_y[SEQ_TRACKS][3];                   /* version 13 on: bank MSB, bank LSB, program (0xFF = off) */
    uint8_t pat_active;                             /* version 15 on: the pattern the main image holds, */
    uint16_t ext_len;                               /*   the length and checksum of the pattern pool in the extra sectors (0 = none), */
    uint32_t ext_crc;
    uint8_t harm[SEQ_TRACKS];                       /* version 17 on: the track each one harmonizes to (0 = off) */
    seq_out_t outs[2 * SEQ_TRACKS];                 /* version 18 on: the 8 CV outputs, then the 8 gate outputs */
    seq_mroute_t route[SEQ_TRACKS][SEQ_MODL];       /* version 16 on: where each modulation lane goes, */
    uint16_t mtail_len;                             /*   and how many bytes of the live pattern's lanes end the pool stream */
    uint8_t song_pat[SEQ_SONG_MAX];                 /*   and each song section's pattern (0 = leave as is) */
    seq_accum_t accum[SEQ_TRACKS];                  /* version 21 on: each track's accumulator limits, mode and trigger */
    uint8_t lanes[SEQ_TRACKS][2 * SEQ_LANES];       /* version 22 on: 8 lane lengths, then 8 lane levels */
} modes_t;

static void default_fx(modes_t *m)
{
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_arp_default(&m->arp[t]);
        seq_lfo_default(&m->lfo[t]);
        m->div[t] = SEQ_DIV_DEFAULT;
        memset(m->lane_chan[t], 0, SEQ_LANES);
        memset(m->stoch2[t], 0, 4);
    }
    seq_song_default(&m->song);
    m->opts = (seq_opts_t){2, 1, 1};
    for (int t = 0; t < SEQ_TRACKS; t++) {
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            m->step_x[t][i][0] = 0;
            m->step_x[t][i][1] = SEQ_LOCK_NONE;
        }
        memset(m->trk_x[t], 0, sizeof(m->trk_x[t]));
        m->trk_x[t][4] = 74;
        memset(m->trk_y[t], SEQ_PC_OFF, sizeof(m->trk_y[t]));
    }
    m->pat_active = 0;
    m->ext_len = 0;
    m->ext_crc = 0;
    memset(m->song_pat, 0, sizeof(m->song_pat));
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_accum_default(&m->accum[t]);
    }
    for (int o = 0; o < SEQ_TRACKS; o++) {
        seq_out_default(&m->outs[o], false, SEQ_CVM_PITCH, o);
        seq_out_default(&m->outs[SEQ_TRACKS + o], true, SEQ_GTM_GATE, o);
    }
}

#define MODES_V6_SIZE offsetof(modes_t, stoch)
#define MODES_V7_SIZE offsetof(modes_t, mx)

static void default_matrix(modes_t *m)
{
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_matrix_default(&m->mx[t]);
        m->mx_base[t] = 48;
    }
}

static void default_stoch(modes_t *m)
{
    for (int t = 0; t < SEQ_TRACKS; t++) {
        m->stoch[t] = (seq_stoch_t){60, 48, 72, SEQ_W_FLAT, 30};
    }
}

#define MODES_V5_SIZE (SEQ_TRACKS + sizeof(seq_chord_t) * SEQ_TRACKS)   /* the part version 5 had */

static void default_lanes(modes_t *m)
{
    static const uint8_t gm[SEQ_LANES] = {36, 38, 42, 46, 39, 41, 45, 49};
    for (int t = 0; t < SEQ_TRACKS; t++) {
        memcpy(m->lane_note[t], gm, SEQ_LANES);
    }
}

typedef struct __attribute__((packed)) {
    header_t h;
    payload_t p;
    modes_t m;                  /* version 5 on: the crc covers p and m together */
} blob_t;

/*
 * What version 8 puts on the flash, after the header:
 *   payload_t | mode[8], chord[8], stoch[8] | one extra record per track that needs one:
 *     MULTI  its 8 lane notes (8 bytes)
 *     MATRIX its five matrices packed at 3 bits a cell, plus the base note (36 bytes)
 * A track's lane notes or matrices are kept only while it is in that mode (switch it away and save, and
 * they go back to the defaults), which keeps even a project of 8 matrix tracks inside one 4 KB sector.
 * blob_t above is the same thing unpacked, in RAM.
 */
#define FIXED8_SIZE   (SEQ_TRACKS + sizeof(seq_chord_t) * SEQ_TRACKS + sizeof(seq_stoch_t) * SEQ_TRACKS)
#define MX_PACKED_V8  (SEQ_MX * 7 + 1)
#define MX_PACKED     (SEQ_MX * 7 + 4 + 1)       /* + 16 octaves of 2 bits */
#define MAX_IMAGE9    (sizeof(payload_t) + FIXED8_SIZE + SEQ_TRACKS * MX_PACKED)

/*
 * Version 10 (what is written now), after the header:
 *   settings | muted[8] | name | mode[8] chord[8] stoch[8] arp[8] lfo[8] | one record per track:
 *     length dir def_vel def_gate | 64 steps | MULTI lane notes (8) or MATRIX matrices (41)
 *   A step is 7 bytes (4 notes, vel, gate, prob) in a Poly or Multi track and 4 bytes (the first note,
 *   vel, gate, prob) in the others: the extra notes a Mono, Chord, Stoch or Matrix track hides are not kept.
 */
#define HEAD10_SIZE   (sizeof(persist_settings_t) + SEQ_TRACKS + PROJECT_NAME_LEN + 1)
#define FIXED10_SIZE  (HEAD10_SIZE + SEQ_TRACKS + sizeof(seq_chord_t) * SEQ_TRACKS + sizeof(seq_stoch_t) * SEQ_TRACKS \
                       + 5 * SEQ_TRACKS + sizeof(seq_lfo_t) * SEQ_TRACKS)
#define TRACK10_MAX   (4 + SEQ_MAX_STEPS * 7 + SEQ_LANES)
#define MAX_IMAGE10   (FIXED10_SIZE + SEQ_TRACKS * TRACK10_MAX)
/* Version 11 adds, after the tracks: div[8], lane_chan[8][8], stoch2[8][4], the song (on, len, 32 x 2 bytes), 3 sync options. */
#define EXT_SIZE      (SEQ_TRACKS + SEQ_TRACKS * SEQ_LANES + SEQ_TRACKS * 4 + 2 + SEQ_SONG_MAX * 2 + 3)
#define MAX_IMAGE11   (MAX_IMAGE10 + EXT_SIZE)
/* Version 12 adds: per step ratchet and lock (2 bytes x 64 x 8), per track 5 bytes, per song section transpose and jump, song once. */
#define X_SIZE        (SEQ_TRACKS * SEQ_MAX_STEPS * 2 + SEQ_TRACKS * 5 + SEQ_SONG_MAX * 2 + 1)
#define Y_SIZE        (SEQ_TRACKS * 3)
#define Z_SIZE        (SEQ_TRACKS * 6)                  /* the ratchet code of each NOTE cell: 3 bits x 16 cells per track */
#define W_SIZE        (1 + 2 + 4 + SEQ_SONG_MAX)
#define V_SIZE        (SEQ_TRACKS * SEQ_MODL * sizeof(seq_mroute_t) + 2)
#define H_SIZE        SEQ_TRACKS
#define R_SIZE        (2u * SEQ_TRACKS * sizeof(seq_out_t))
#define Q_SIZE        (SEQ_TRACKS * SEQ_MX_CELLS)       /* the PROB cells of each Matrix track, a byte a cell */
#define NOTES_HI_TRACK (SEQ_MAX_STEPS * (SEQ_POLY - SEQ_POLY_V3))   /* notes 5-8 of each step of a Poly or Multi track */
#define N_SIZE        (SEQ_TRACKS * NOTES_HI_TRACK)
#define A_ACCUM       (SEQ_TRACKS * sizeof(seq_accum_t))
#define A_MAPS        (SEQ_TRACKS * SEQ_MAX_STEPS / 8u)          /* which steps carry a repeat or an accumulator */
#define A_PAIRS       (SEQ_TRACKS * SEQ_MAX_STEPS * 2u)          /* two bytes for each of those, at the very end */
#define A_SIZE        (A_ACCUM + A_MAPS + A_PAIRS)
#define L_SIZE        (1u + SEQ_TRACKS * 2u * SEQ_LANES)            /* a track map, then 16 bytes for each track in it */
#define IMAGE_CAP     (PRIM_CAP + SECTOR - (unsigned)sizeof(spill_header_t))  /* what two sectors hold */
static const seq_t *pack_src;           /* the sequencer being saved: notes 5-8 go from it into the image, not through the blob (RAM) */
#define MAX_IMAGE12   (MAX_IMAGE11 + X_SIZE + Y_SIZE + Z_SIZE + W_SIZE + V_SIZE + H_SIZE + R_SIZE + Q_SIZE + N_SIZE + A_SIZE + L_SIZE)
#define MAX_IMAGE     (MAX_IMAGE12 > MAX_IMAGE9 ? MAX_IMAGE12 : MAX_IMAGE9)
#define PRIM_CAP      (SECTOR - (unsigned)sizeof(header_t))       /* image bytes that fit after the header */

typedef struct __attribute__((packed)) { uint32_t magic, counter, pad[2]; } spill_header_t;

/* Versions up to 11 fit one sector; version 12 may use a second one (the spill sector) for the rest. */
_Static_assert(sizeof(header_t) + MAX_IMAGE11 <= SECTOR, "a version 11 project must fit one sector");
_Static_assert(sizeof(header_t) + MAX_IMAGE9 <= SECTOR, "a version 9 project must fit one sector");
/* Only steps that repeat or accumulate take room: a project that uses them on very many steps as well as everything else is
 * refused at save time (PERSIST_TOO_BIG). */
_Static_assert(MAX_IMAGE12 - A_PAIRS - L_SIZE <= PRIM_CAP + SECTOR - sizeof(spill_header_t), "a project must fit two sectors");
_Static_assert(sizeof(spill_header_t) == 16, "spill header size");
_Static_assert(TRACK10_MAX >= 4 + SEQ_MAX_STEPS * 4 + MX_PACKED, "a matrix track record must fit too");

static bool full_notes(int mode) { return mode == SEQ_MODE_POLY || mode == SEQ_MODE_MULTI || mode == SEQ_MODE_DOMINO || mode == SEQ_MODE_SAGA || mode == SEQ_MODE_DRIFT; }

static unsigned track10_len(int mode)
{
    return 4 + SEQ_MAX_STEPS * (full_notes(mode) ? 7u : 4u)
           + (mode == SEQ_MODE_MULTI ? SEQ_LANES : mode == SEQ_MODE_MATRIX ? MX_PACKED : 0u);
}

static unsigned extras_len(const uint8_t mode[SEQ_TRACKS], unsigned version)
{
    unsigned n = 0;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        n += mode[t] == SEQ_MODE_MULTI ? SEQ_LANES
           : mode[t] == SEQ_MODE_MATRIX ? (version >= VERSION_OCT ? MX_PACKED : MX_PACKED_V8) : 0;
    }
    return n;
}

static void pat_to_blob(blob_t *b, int t, const seq_pattern_t *p);
static void pat_from_blob(seq_pattern_t *p, const blob_t *b, int t);

/* Matrices, normalised the way they come back from the flash. */
static void normalise(blob_t *b)
{
    modes_t def;
    default_lanes(&def);
    default_matrix(&def);
    for (int t = 0; t < SEQ_TRACKS; t++) {
        if (!full_notes(b->m.mode[t])) {            /* only the first note of a step is kept */
            for (int i = 0; i < SEQ_MAX_STEPS; i++) {
                memset(&b->p.base.pat[t].steps[i].note[1], SEQ_NOTE_NONE, SEQ_POLY_V3 - 1);
            }
        }
        seq_arp_t *a = &b->m.arp[t];
        a->on = a->on ? 1 : 0;
        a->pattern = a->pattern < SEQ_ARP_PATTERNS ? a->pattern : 0;
        a->rate = a->rate < SEQ_ARP_RATES ? a->rate : 2;
        a->octaves = a->octaves < 1 ? 1 : a->octaves > 4 ? 4 : a->octaves;
        a->gate = a->gate < 10 ? 10 : a->gate > 100 ? 100 : a->gate;
        a->len = a->len > SEQ_ARP_LEN_NEXT ? SEQ_ARP_LEN_NEXT : a->len;
        seq_lfo_t *l = &b->m.lfo[t];
        l->on = l->on ? 1 : 0;
        l->shape = l->shape < SEQ_LFO_SHAPES ? l->shape : 0;
        l->rate = l->rate < SEQ_LFO_RATES ? l->rate : 4;
        l->depth = l->depth > 100 ? 100 : l->depth;
        l->dest = l->dest < SEQ_LFO_DESTS ? l->dest : 0;
        l->cc &= 0x7F;
        b->m.div[t] = b->m.div[t] < SEQ_DIVS ? b->m.div[t] : SEQ_DIV_DEFAULT;
        for (int i = 0; i < SEQ_LANES; i++) {
            b->m.lane_chan[t][i] = b->m.lane_chan[t][i] > 16 ? 0 : b->m.lane_chan[t][i];
        }
        for (int i = 0; i < 4; i++) {
            uint8_t max = i < 2 ? 127 : SEQ_GATE_TICKS_MAX;
            b->m.stoch2[t][i] = b->m.stoch2[t][i] > max ? max : b->m.stoch2[t][i];
        }
        if (b->m.mode[t] != SEQ_MODE_MULTI) {
            memcpy(b->m.lane_note[t], def.lane_note[t], SEQ_LANES);
        }
        if (b->m.mode[t] != SEQ_MODE_MATRIX) {
            b->m.mx[t] = def.mx[t];
            b->m.mx_base[t] = def.mx_base[t];
        } else {
            seq_matrix_t *m = &b->m.mx[t];
            for (int k = 0; k < SEQ_MX; k++) {
                for (int i = 0; i < SEQ_MX_CELLS; i++) {
                    m->cell[k][i] = seq_mx_clean(k, m->cell[k][i]);
                }
                m->len[k] = m->len[k] < 1 ? 1 : m->len[k] > SEQ_MX_CELLS ? SEQ_MX_CELLS : m->len[k];
                m->speed[k] &= 7;
            }
            b->m.mx_base[t] &= 0x7F;
        }
    }
    seq_song_t *g = &b->m.song;
    g->on = g->on ? 1 : 0;
    g->len = g->len > SEQ_SONG_MAX ? SEQ_SONG_MAX : g->len;
    for (int i = 0; i < SEQ_SONG_MAX; i++) {
        g->e[i].bars = g->e[i].bars < 1 ? 1 : g->e[i].bars > 32 ? 32 : g->e[i].bars;
        g->e[i].page = g->e[i].page > SEQ_SONG_ALL ? SEQ_SONG_ALL : g->e[i].page;
        g->e[i].transpose = g->e[i].transpose < -12 ? -12 : g->e[i].transpose > 12 ? 12 : g->e[i].transpose;
        g->e[i].jump = g->e[i].jump > g->len ? 0 : g->e[i].jump;
    }
    g->once = g->once ? 1 : 0;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            uint8_t *x = b->m.step_x[t][i];
            x[0] = seq_rat_clean(x[0]);
            x[1] = x[1] > 127 ? SEQ_LOCK_NONE : x[1];
        }
        uint8_t *k = b->m.trk_x[t];
        k[0] = k[0] > 100 ? 100 : k[0];
        k[1] = k[1] > 100 ? 100 : k[1];
        k[2] = (k[2] >= 50 && k[2] <= 75) ? k[2] : 0;
        k[3] = k[3] < SEQ_CV_MODES ? k[3] : 0;
        k[4] &= 0x7F;
        for (int i = 0; i < 3; i++) {
            b->m.trk_y[t][i] = b->m.trk_y[t][i] > 127 ? SEQ_PC_OFF : b->m.trk_y[t][i];
        }
    }
    b->m.opts.clk_out = b->m.opts.clk_out < SEQ_CLK_OUTS ? b->m.opts.clk_out : 2;
    b->m.opts.midi_clock = b->m.opts.midi_clock > 2 ? 1 : b->m.opts.midi_clock;
    b->m.opts.start_stop = b->m.opts.start_stop ? 1 : 0;
}

static unsigned pack_mx(const blob_t *b, int t, uint8_t *out)
{
    unsigned n = 0;
    const seq_matrix_t *m = &b->m.mx[t];
    for (int k = 0; k < SEQ_MX; k++) {
        uint64_t acc = 0;
        for (int i = 0; i < SEQ_MX_CELLS; i++) {
            acc |= (uint64_t)(m->cell[k][i] & 7) << (3 * i);
        }
        for (int j = 0; j < 6; j++) {
            out[n++] = (uint8_t)(acc >> (8 * j));
        }
        out[n++] = (uint8_t)(((m->len[k] - 1) & 15) << 3 | (m->speed[k] & 7));
    }
    uint32_t oct = 0;                           /* the NOTE octaves, 2 bits each */
    for (int i = 0; i < SEQ_MX_CELLS; i++) {
        oct |= (uint32_t)((m->cell[MX_NOTE][i] >> 3) & 3) << (2 * i);
    }
    for (int j = 0; j < 4; j++) {
        out[n++] = (uint8_t)(oct >> (8 * j));
    }
    out[n++] = b->m.mx_base[t];
    return n;
}

static unsigned unpack_mx(const uint8_t *in, blob_t *b, int t, unsigned version)
{
    unsigned n = 0;
    seq_matrix_t *m = &b->m.mx[t];
    for (int k = 0; k < SEQ_MX; k++) {
        uint64_t acc = 0;
        for (int j = 0; j < 6; j++) {
            acc |= (uint64_t)in[n++] << (8 * j);
        }
        for (int i = 0; i < SEQ_MX_CELLS; i++) {
            m->cell[k][i] = (uint8_t)((acc >> (3 * i)) & 7);
        }
        m->len[k] = (uint8_t)(((in[n] >> 3) & 15) + 1);
        m->speed[k] = in[n] & 7;
        n++;
    }
    if (version >= VERSION_OCT) {
        uint32_t oct = 0;
        for (int j = 0; j < 4; j++) {
            oct |= (uint32_t)in[n++] << (8 * j);
        }
        for (int i = 0; i < SEQ_MX_CELLS; i++) {
            m->cell[MX_NOTE][i] |= (uint8_t)(((oct >> (2 * i)) & 3) << 3);
        }
    }
    b->m.mx_base[t] = in[n++];
    return n;
}

/* Unpacked blob -> the bytes after the header (version 10). Returns their length. */
static unsigned pack_image(const blob_t *b, uint8_t *out)
{
    unsigned n = 0;
    memcpy(out + n, &b->p.base.set, sizeof(persist_settings_t)); n += sizeof(persist_settings_t);
    memcpy(out + n, b->p.base.muted, SEQ_TRACKS); n += SEQ_TRACKS;
    memcpy(out + n, b->p.name, PROJECT_NAME_LEN + 1); n += PROJECT_NAME_LEN + 1;
    memcpy(out + n, b->m.mode, SEQ_TRACKS); n += SEQ_TRACKS;
    memcpy(out + n, b->m.chord, sizeof(b->m.chord)); n += sizeof(b->m.chord);
    memcpy(out + n, b->m.stoch, sizeof(b->m.stoch)); n += sizeof(b->m.stoch);
    for (int t = 0; t < SEQ_TRACKS; t++) {          /* 5 bytes each: the length rides in the octaves byte */
        const seq_arp_t *a = &b->m.arp[t];
        out[n++] = a->on; out[n++] = a->pattern; out[n++] = a->rate;
        out[n++] = (uint8_t)((a->octaves & 7) | a->len << 3); out[n++] = a->gate;
    }
    memcpy(out + n, b->m.lfo, sizeof(b->m.lfo)); n += sizeof(b->m.lfo);
    for (int t = 0; t < SEQ_TRACKS; t++) {
        const pattern_v3_t *p = &b->p.base.pat[t];
        out[n++] = p->length;
        out[n++] = p->dir;
        out[n++] = p->def_vel;
        out[n++] = p->def_gate;
        bool full = full_notes(b->m.mode[t]);
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            const step_v3_t *st = &p->steps[i];
            for (int k = 0; k < (full ? SEQ_POLY_V3 : 1); k++) {
                out[n++] = st->note[k];
            }
            out[n++] = st->vel;
            out[n++] = st->gate;
            out[n++] = st->prob;
        }
        if (b->m.mode[t] == SEQ_MODE_MULTI) {
            memcpy(out + n, b->m.lane_note[t], SEQ_LANES); n += SEQ_LANES;
        } else if (b->m.mode[t] == SEQ_MODE_MATRIX) {
            n += pack_mx(b, t, out + n);
        }
    }
    memcpy(out + n, b->m.div, SEQ_TRACKS); n += SEQ_TRACKS;
    memcpy(out + n, b->m.lane_chan, sizeof(b->m.lane_chan)); n += sizeof(b->m.lane_chan);
    memcpy(out + n, b->m.stoch2, sizeof(b->m.stoch2)); n += sizeof(b->m.stoch2);
    out[n++] = b->m.song.on;
    out[n++] = b->m.song.len;
    for (int i = 0; i < SEQ_SONG_MAX; i++) {
        out[n++] = b->m.song.e[i].mutes;
        out[n++] = (uint8_t)(((b->m.song.e[i].bars - 1) & 31) | b->m.song.e[i].page << 5);
    }
    out[n++] = b->m.opts.clk_out;
    out[n++] = b->m.opts.midi_clock;
    out[n++] = b->m.opts.start_stop;
    for (int t = 0; t < SEQ_TRACKS; t++) {              /* version 12 */
        memcpy(out + n, b->m.step_x[t], SEQ_MAX_STEPS * 2); n += SEQ_MAX_STEPS * 2;
    }
    memcpy(out + n, b->m.trk_x, sizeof(b->m.trk_x)); n += sizeof(b->m.trk_x);
    for (int i = 0; i < SEQ_SONG_MAX; i++) {
        out[n++] = (uint8_t)b->m.song.e[i].transpose;
        out[n++] = b->m.song.e[i].jump;
    }
    out[n++] = b->m.song.once;
    memcpy(out + n, b->m.trk_y, sizeof(b->m.trk_y)); n += sizeof(b->m.trk_y);       /* version 13 */
    for (int t = 0; t < SEQ_TRACKS; t++) {                                          /* version 14: Matrix tracks only */
        if (b->m.mode[t] != SEQ_MODE_MATRIX) {
            continue;
        }
        uint64_t acc = 0;
        for (int i = 0; i < SEQ_MX_CELLS; i++) {
            acc |= (uint64_t)SEQ_MX_RAT(b->m.mx[t].cell[MX_NOTE][i]) << (3 * i);
        }
        for (int j = 0; j < 6; j++) {
            out[n++] = (uint8_t)(acc >> (8 * j));
        }
    }
    if (b->h.version >= VERSION_W) {                                                /* version 15: only when patterns are in use */
        out[n++] = b->m.pat_active;
        out[n++] = (uint8_t)b->m.ext_len;
        out[n++] = (uint8_t)(b->m.ext_len >> 8);
        for (int j = 0; j < 4; j++) {
            out[n++] = (uint8_t)(b->m.ext_crc >> (8 * j));
        }
        for (int i = 0; i < SEQ_SONG_MAX; i++) {
            out[n++] = b->m.song.e[i].pat1;
        }
    }
    if (b->h.version >= VERSION_V) {                                                /* version 16: only when modulation lanes are in use */
        memcpy(out + n, b->m.route, sizeof(b->m.route)); n += sizeof(b->m.route);
        out[n++] = (uint8_t)b->m.mtail_len;
        out[n++] = (uint8_t)(b->m.mtail_len >> 8);
    }
    if (b->h.version >= VERSION_H) {                                                /* version 17: only when a track harmonizes */
        memcpy(out + n, b->m.harm, SEQ_TRACKS); n += SEQ_TRACKS;
    }
    if (b->h.version >= VERSION_R) {                                                /* version 18: only when an output is not on its factory routing */
        memcpy(out + n, b->m.outs, R_SIZE); n += R_SIZE;
    }
    if (b->h.version >= VERSION_Q) {                                                /* version 19: only when a PROB cell holds a trig condition */
        for (int t = 0; t < SEQ_TRACKS; t++) {
            if (b->m.mode[t] == SEQ_MODE_MATRIX) {
                memcpy(out + n, b->m.mx[t].cell[MX_PROB], SEQ_MX_CELLS); n += SEQ_MX_CELLS;
            }
        }
    }
    if (b->h.version >= VERSION_N) {                                                  /* version 20: only when a step holds more than 4 notes */
        for (int t = 0; t < SEQ_TRACKS; t++) {
            if (full_notes(b->m.mode[t])) {
                for (int i = 0; i < SEQ_MAX_STEPS; i++) {
                    memcpy(out + n, pack_src->track[t].pat.steps[i].note + SEQ_POLY_V3, SEQ_POLY - SEQ_POLY_V3);
                    n += SEQ_POLY - SEQ_POLY_V3;
                }
            }
        }
    }
    if (b->h.version >= VERSION_A) {                                                /* version 21: only with a repeat or an accumulator */
        memcpy(out + n, b->m.accum, A_ACCUM); n += A_ACCUM;
        uint8_t *map = out + n;
        memset(map, 0, A_MAPS);
        n += A_MAPS;
        for (int i = 0; i < SEQ_TRACKS * SEQ_MAX_STEPS; i++) {
            const seq_step_t *st = &pack_src->track[i / SEQ_MAX_STEPS].pat.steps[i % SEQ_MAX_STEPS];
            if (st->rep || st->acc) {
                map[i >> 3] |= (uint8_t)(1u << (i & 7));
                out[n++] = st->rep;
                out[n++] = (uint8_t)st->acc;
            }
        }
    }
    if (b->h.version >= VERSION) {                                                  /* version 22: only with lane settings */
        uint8_t *mask = out + n++;
        *mask = 0;
        for (int t = 0; t < SEQ_TRACKS; t++) {
            static const uint8_t none[2 * SEQ_LANES];
            if (memcmp(b->m.lanes[t], none, sizeof(none)) != 0) {
                *mask |= (uint8_t)(1u << t);
                memcpy(out + n, b->m.lanes[t], 2 * SEQ_LANES); n += 2 * SEQ_LANES;
            }
        }
    }
    return n;
}

static void unpack_ext(const uint8_t *in, blob_t *b)
{
    unsigned n = 0;
    memcpy(b->m.div, in + n, SEQ_TRACKS); n += SEQ_TRACKS;
    memcpy(b->m.lane_chan, in + n, sizeof(b->m.lane_chan)); n += sizeof(b->m.lane_chan);
    memcpy(b->m.stoch2, in + n, sizeof(b->m.stoch2)); n += sizeof(b->m.stoch2);
    b->m.song.on = in[n++];
    b->m.song.len = in[n++];
    for (int i = 0; i < SEQ_SONG_MAX; i++) {
        b->m.song.e[i].mutes = in[n++];
        b->m.song.e[i].bars = (uint8_t)((in[n] & 31) + 1);
        b->m.song.e[i].page = in[n] >> 5;
        n++;
    }
    b->m.opts.clk_out = in[n++];
    b->m.opts.midi_clock = in[n++];
    b->m.opts.start_stop = in[n++];
}

static void unpack_x(const uint8_t *in, blob_t *b)
{
    unsigned n = 0;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        memcpy(b->m.step_x[t], in + n, SEQ_MAX_STEPS * 2); n += SEQ_MAX_STEPS * 2;
    }
    memcpy(b->m.trk_x, in + n, sizeof(b->m.trk_x)); n += sizeof(b->m.trk_x);
    for (int i = 0; i < SEQ_SONG_MAX; i++) {
        b->m.song.e[i].transpose = (int8_t)in[n++];
        b->m.song.e[i].jump = in[n++];
    }
    b->m.song.once = in[n++];
}

static void unpack_y(const uint8_t *in, blob_t *b)
{
    memcpy(b->m.trk_y, in, sizeof(b->m.trk_y));
}

static unsigned z_len(const uint8_t mode[SEQ_TRACKS])
{
    unsigned n = 0;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        n += mode[t] == SEQ_MODE_MATRIX ? 6 : 0;
    }
    return n;
}

static unsigned q_len(const uint8_t mode[SEQ_TRACKS])
{
    unsigned n = 0;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        n += mode[t] == SEQ_MODE_MATRIX ? SEQ_MX_CELLS : 0;
    }
    return n;
}

static void unpack_q(const uint8_t *in, blob_t *b)
{
    for (int t = 0; t < SEQ_TRACKS; t++) {
        if (b->m.mode[t] == SEQ_MODE_MATRIX) {
            for (int i = 0; i < SEQ_MX_CELLS; i++) {
                b->m.mx[t].cell[MX_PROB][i] = seq_mx_clean(MX_PROB, *in++);
            }
        }
    }
}

static unsigned n_len(const uint8_t mode[SEQ_TRACKS])
{
    unsigned n = 0;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        n += full_notes(mode[t]) ? NOTES_HI_TRACK : 0u;
    }
    return n;
}


static void unpack_w(const uint8_t *in, blob_t *b)
{
    b->m.pat_active = in[0] < SEQ_PATTERNS ? in[0] : 0;
    b->m.ext_len = (uint16_t)(in[1] | in[2] << 8);
    b->m.ext_crc = (uint32_t)in[3] | (uint32_t)in[4] << 8 | (uint32_t)in[5] << 16 | (uint32_t)in[6] << 24;
    for (int i = 0; i < SEQ_SONG_MAX; i++) {
        b->m.song_pat[i] = in[7 + i] <= SEQ_PATTERNS ? in[7 + i] : 0;
        b->m.song.e[i].pat1 = b->m.song_pat[i];
    }
}

static void unpack_v(const uint8_t *in, blob_t *b)
{
    memcpy(b->m.route, in, sizeof(b->m.route));
    b->m.mtail_len = (uint16_t)(in[sizeof(b->m.route)] | in[sizeof(b->m.route) + 1] << 8);
}

static void unpack_z(const uint8_t *in, blob_t *b)
{
    for (int t = 0; t < SEQ_TRACKS; t++) {
        if (b->m.mode[t] != SEQ_MODE_MATRIX) {
            continue;
        }
        uint64_t acc = 0;
        for (int j = 0; j < 6; j++) {
            acc |= (uint64_t)*in++ << (8 * j);
        }
        for (int i = 0; i < SEQ_MX_CELLS; i++) {
            b->m.mx[t].cell[MX_NOTE][i] = (uint8_t)((b->m.mx[t].cell[MX_NOTE][i] & 0x1F) | (((acc >> (3 * i)) & 7) << 5));
        }
    }
}

static unsigned image10_len(const uint8_t mode[SEQ_TRACKS])
{
    unsigned n = FIXED10_SIZE;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        n += track10_len(mode[t]);
    }
    return n;
}

static void unpack_image10(const uint8_t *in, blob_t *b)
{
    unsigned n = 0;
    memcpy(&b->p.base.set, in + n, sizeof(persist_settings_t)); n += sizeof(persist_settings_t);
    memcpy(b->p.base.muted, in + n, SEQ_TRACKS); n += SEQ_TRACKS;
    memcpy(b->p.name, in + n, PROJECT_NAME_LEN + 1); n += PROJECT_NAME_LEN + 1;
    memcpy(b->m.mode, in + n, SEQ_TRACKS); n += SEQ_TRACKS;
    memcpy(b->m.chord, in + n, sizeof(b->m.chord)); n += sizeof(b->m.chord);
    memcpy(b->m.stoch, in + n, sizeof(b->m.stoch)); n += sizeof(b->m.stoch);
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_arp_t *a = &b->m.arp[t];
        a->on = in[n]; a->pattern = in[n + 1]; a->rate = in[n + 2];
        a->octaves = in[n + 3] & 7; a->len = in[n + 3] >> 3; a->gate = in[n + 4];
        n += 5;
    }
    memcpy(b->m.lfo, in + n, sizeof(b->m.lfo)); n += sizeof(b->m.lfo);
    default_lanes(&b->m);
    default_matrix(&b->m);
    for (int t = 0; t < SEQ_TRACKS; t++) {
        pattern_v3_t *p = &b->p.base.pat[t];
        p->length = in[n++];
        p->dir = in[n++];
        p->def_vel = in[n++];
        p->def_gate = in[n++];
        bool full = full_notes(b->m.mode[t]);
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            step_v3_t *st = &p->steps[i];
            memset(st->note, SEQ_NOTE_NONE, SEQ_POLY_V3);
            for (int k = 0; k < (full ? SEQ_POLY_V3 : 1); k++) {
                st->note[k] = in[n++];
            }
            st->vel = in[n++];
            st->gate = in[n++];
            st->prob = in[n++];
        }
        if (b->m.mode[t] == SEQ_MODE_MULTI) {
            memcpy(b->m.lane_note[t], in + n, SEQ_LANES); n += SEQ_LANES;
        } else if (b->m.mode[t] == SEQ_MODE_MATRIX) {
            n += unpack_mx(in + n, b, t, VERSION_R);
        }
    }
}

/* Versions 8 and 9: the bytes after the header -> an unpacked blob. */
static void unpack_image(const uint8_t *in, blob_t *b, unsigned version)
{
    unsigned n = 0;
    memcpy(&b->p, in + n, sizeof(b->p)); n += sizeof(b->p);
    memcpy(b->m.mode, in + n, SEQ_TRACKS); n += SEQ_TRACKS;
    memcpy(b->m.chord, in + n, sizeof(b->m.chord)); n += sizeof(b->m.chord);
    memcpy(b->m.stoch, in + n, sizeof(b->m.stoch)); n += sizeof(b->m.stoch);
    default_lanes(&b->m);
    default_matrix(&b->m);
    for (int t = 0; t < SEQ_TRACKS; t++) {
        if (b->m.mode[t] == SEQ_MODE_MULTI) {
            memcpy(b->m.lane_note[t], in + n, SEQ_LANES); n += SEQ_LANES;
        } else if (b->m.mode[t] == SEQ_MODE_MATRIX) {
            n += unpack_mx(in + n, b, t, version);
        }
    }
}

static uint32_t crc_step(uint32_t c, const uint8_t *p, unsigned len)
{
    while (len--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) {
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(c & 1));
        }
    }
    return c;
}

uint32_t persist_crc32(const void *data, unsigned len)
{
    return ~crc_step(0xFFFFFFFFu, data, len);
}

static uint32_t sector_addr(int slot, int which)
{
    return PROJECT_AREA_BASE + (uint32_t)(slot * 2 + which) * SECTOR;
}

/* The spill sector of one copy: where a version-12 project continues if it does not fit the first sector. */
static uint32_t spill_addr(int slot, int which)
{
    return PROJECT_AREA_BASE + PROJECT_AREA_SIZE + (uint32_t)(slot * 2 + which) * SECTOR;
}

#define EXT_BASE (PROJECT_AREA_BASE + PROJECT_AREA_SIZE + PROJECT_SPILL_SIZE)

/* The first pattern-pool sector of one copy; its sectors follow one another. */
static uint32_t ext_addr(int slot, int which)
{
    return EXT_BASE + (uint32_t)(slot * 2 + which) * PROJECT_EXT_SECTORS * SECTOR;
}

static bool flash_ok(void)
{
    return storage_init() && storage_size() >= EXT_BASE + PROJECT_EXT_SIZE;
}

/* Bytes `off`.. of the project image: the first PRIM_CAP of them after the header, the rest in the spill sector. */
static void read_image(uint32_t addr, uint32_t spill, uint32_t off, uint8_t *dst, uint32_t n)
{
    while (n) {
        uint32_t chunk;
        if (off < PRIM_CAP) {
            chunk = n < PRIM_CAP - off ? n : PRIM_CAP - off;
            storage_read(addr + sizeof(header_t) + off, dst, chunk);
        } else {
            chunk = n;
            storage_read(spill + sizeof(spill_header_t) + (off - PRIM_CAP), dst, chunk);
        }
        dst += chunk;
        off += chunk;
        n -= chunk;
    }
}

#ifdef __arm__
#define PERSIST_CCM __attribute__((section(".ccmram")))
#else
#define PERSIST_CCM
#endif
static uint8_t tail[SEQ_MOD_TAIL_MAX] PERSIST_CCM;    /* the live pattern's lanes while saving or loading (only ever copied, never read by DMA) */
typedef struct __attribute__((packed)) { uint32_t magic, counter, index, pad; } ext_header_t;
_Static_assert(sizeof(ext_header_t) == 16 && sizeof(spill_header_t) == 16, "extra sector header size");
#define EXT_TABLE (SEQ_PATTERNS * 4u)           /* the pool stream: off[16] and len[16] (little endian), then the pool's bytes */
static uint8_t ext_buf[EXT_DATA];

/*
 * Reads (or just checks) the pattern pool stream of a copy: `len` bytes in the extra sectors from ext0, each headed by
 * this save's counter and its index. The table part goes to tbl, the rest to data (either may be NULL).
 */
static bool ext_read(uint32_t ext0, uint32_t counter, unsigned len, uint32_t crc, uint8_t *tbl, uint8_t *data,
                     unsigned tail_len, uint8_t *tail)
{
    unsigned data_end = len - tail_len;                 /* the live pattern's lanes are the last tail_len bytes */
    uint32_t c = 0xFFFFFFFFu;
    unsigned o = 0;
    for (unsigned k = 0; o < len; k++) {
        if (k >= PROJECT_EXT_SECTORS) {
            return false;
        }
        ext_header_t h;
        storage_read(ext0 + k * SECTOR, &h, sizeof(h));
        if (h.magic != EXT_MAGIC || h.counter != counter || h.index != k) {
            return false;
        }
        unsigned n = len - o < EXT_DATA ? len - o : EXT_DATA;
        storage_read(ext0 + k * SECTOR + sizeof(h), ext_buf, n);
        c = crc_step(c, ext_buf, n);
        for (unsigned i = 0; i < n;) {
            unsigned p = o + i, chunk;
            if (p < EXT_TABLE) {
                chunk = n - i < EXT_TABLE - p ? n - i : EXT_TABLE - p;
                if (tbl) {
                    memcpy(tbl + p, ext_buf + i, chunk);
                }
            } else if (p < data_end) {
                chunk = n - i < data_end - p ? n - i : data_end - p;
                if (data) {
                    memcpy(data + (p - EXT_TABLE), ext_buf + i, chunk);
                }
            } else {
                chunk = n - i;
                if (tail) {
                    memcpy(tail + (p - data_end), ext_buf + i, chunk);
                }
            }
            i += chunk;
        }
        o += n;
    }
    return ~c == crc;
}

/* Bytes off.. of the pool stream (the table, then the data), for writing and for its checksum. */
static void stream_copy(const seq_bank_t *b, const uint8_t *tail, unsigned off, unsigned n, uint8_t *dst)
{
    uint8_t tbl[EXT_TABLE] = {0};
    unsigned used = 0;
    if (b) {
        memcpy(tbl, b->off, sizeof(b->off));
        memcpy(tbl + sizeof(b->off), b->len, sizeof(b->len));
        used = b->used;
    }
    while (n) {
        unsigned chunk;
        if (off < EXT_TABLE) {
            chunk = n < EXT_TABLE - off ? n : EXT_TABLE - off;
            memcpy(dst, tbl + off, chunk);
        } else if (off < EXT_TABLE + used) {
            chunk = n < EXT_TABLE + used - off ? n : EXT_TABLE + used - off;
            memcpy(dst, b->data + (off - EXT_TABLE), chunk);
        } else {
            chunk = n;
            memcpy(dst, tail + (off - EXT_TABLE - used), chunk);
        }
        dst += chunk;
        off += chunk;
        n -= chunk;
    }
}

typedef enum {
    SEC_BLANK,      /* all 0xFF: free to use */
    SEC_VALID,      /* one of our projects, checksum good */
    SEC_STALE,      /* ours (magic) but incomplete or corrupt, say a save that lost power: free to use */
    SEC_FOREIGN,    /* anything else: never touched */
} sec_kind_t;

static bool all_ff(const uint8_t *p, unsigned n)
{
    while (n--) {
        if (*p++ != 0xFF) {
            return false;
        }
    }
    return true;
}

/*
 * Classifies a sector; for SEC_VALID, *b holds the project (a legacy one is upgraded in place).
 * `full` reads the whole sector to be sure it is blank. Listing skips that (reading 160 KB takes
 * ~300 ms on this flash) and only looks at the first 256 bytes; saving always does the full check.
 */

/* The image being checked (only one version branch runs at a time). In CCM RAM: the flash is read by polled SPI, not DMA. */
static uint8_t classify_buf[MAX_IMAGE] PERSIST_CCM;

static sec_kind_t classify(uint32_t addr, uint32_t spill, uint32_t ext, blob_t *b, bool full)
{
    memset(b, 0, sizeof(*b));
    default_fx(&b->m);
    storage_read(addr, &b->h, sizeof(b->h));
    if (b->h.magic == MAGIC) {
        if (b->h.version == VERSION || b->h.version == VERSION_A || b->h.version == VERSION_N || b->h.version == VERSION_Q || b->h.version == VERSION_R || b->h.version == VERSION_H || b->h.version == VERSION_V || b->h.version == VERSION_W || b->h.version == VERSION_Z || b->h.version == VERSION_Y || b->h.version == VERSION_X || b->h.version == VERSION_DIV || b->h.version == VERSION_FX) {
            uint8_t *raw10 = classify_buf;
            read_image(addr, spill, 0, raw10, FIXED10_SIZE);
            const uint8_t *modes = raw10 + HEAD10_SIZE;
            for (int t = 0; t < SEQ_TRACKS; t++) {
                if (modes[t] >= SEQ_MODE_COUNT) {
                    return SEC_STALE;           /* a mode byte that makes no sense */
                }
            }
            unsigned total = image10_len(modes) + (b->h.version >= VERSION_DIV ? EXT_SIZE : 0)
                             + (b->h.version >= VERSION_X ? X_SIZE : 0) + (b->h.version >= VERSION_Y ? Y_SIZE : 0) + (b->h.version >= VERSION_Z ? z_len(modes) : 0)
                             + (b->h.version >= VERSION_W ? W_SIZE : 0) + (b->h.version >= VERSION_V ? V_SIZE : 0) + (b->h.version >= VERSION_H ? H_SIZE : 0) + (b->h.version >= VERSION_R ? R_SIZE : 0) + (b->h.version >= VERSION_Q ? q_len(modes) : 0) + (b->h.version >= VERSION_N ? n_len(modes) : 0)
                             + (b->h.version >= VERSION_A ? A_ACCUM + A_MAPS : 0);
            if (b->h.version >= VERSION_A && total <= IMAGE_CAP) {          /* the maps say how long the rest is */
                uint8_t map[A_MAPS];
                read_image(addr, spill, total - A_MAPS, map, A_MAPS);
                for (unsigned i = 0; i < A_MAPS; i++) {
                    total += 2u * (unsigned)__builtin_popcount(map[i]);
                }
            }
            unsigned lanes_at = total;
            if (b->h.version >= VERSION && total < IMAGE_CAP) {
                uint8_t mask;
                read_image(addr, spill, total, &mask, 1);
                total += 1u + 2u * SEQ_LANES * (unsigned)__builtin_popcount(mask);
            }
            if (total > IMAGE_CAP || total > MAX_IMAGE || (b->h.version < VERSION_X && total > PRIM_CAP)) {
                return SEC_STALE;
            }
            if (total > PRIM_CAP) {             /* the rest is in the spill sector, which must belong to this save */
                spill_header_t sh;
                storage_read(spill, &sh, sizeof(sh));
                if (sh.magic != SPILL_MAGIC || sh.counter != b->h.counter) {
                    return SEC_STALE;
                }
            }
            read_image(addr, spill, FIXED10_SIZE, raw10 + FIXED10_SIZE, total - FIXED10_SIZE);
            if (b->h.crc != persist_crc32(raw10, total)) {
                return SEC_STALE;
            }
            unpack_image10(raw10, b);
            if (b->h.version >= VERSION_DIV) {
                unpack_ext(raw10 + image10_len(modes), b);
            }
            if (b->h.version >= VERSION_X) {
                unpack_x(raw10 + image10_len(modes) + EXT_SIZE, b);
            }
            if (b->h.version >= VERSION_Y) {
                unpack_y(raw10 + image10_len(modes) + EXT_SIZE + X_SIZE, b);
            }
            if (b->h.version >= VERSION_Z) {
                unpack_z(raw10 + image10_len(modes) + EXT_SIZE + X_SIZE + Y_SIZE, b);
            }
            if (b->h.version >= VERSION_W) {
                unpack_w(raw10 + image10_len(modes) + EXT_SIZE + X_SIZE + Y_SIZE + z_len(modes), b);
                if (b->h.version >= VERSION_V) {
                    unpack_v(raw10 + image10_len(modes) + EXT_SIZE + X_SIZE + Y_SIZE + z_len(modes) + W_SIZE, b);
                    unsigned after_v = image10_len(modes) + EXT_SIZE + X_SIZE + Y_SIZE + z_len(modes) + W_SIZE + V_SIZE;
                    if (b->h.version >= VERSION_H) {
                        memcpy(b->m.harm, raw10 + after_v, SEQ_TRACKS);
                    }
                    if (b->h.version >= VERSION_R) {
                        memcpy(b->m.outs, raw10 + after_v + H_SIZE, R_SIZE);
                    }
                    if (b->h.version >= VERSION_Q) {
                        unpack_q(raw10 + after_v + H_SIZE + R_SIZE, b);
                    }
                    if (b->h.version >= VERSION_A) {
                        memcpy(b->m.accum, raw10 + after_v + H_SIZE + R_SIZE + q_len(modes) + n_len(modes), A_ACCUM);
                    }
                    if (b->h.version >= VERSION) {
                        unsigned at = lanes_at + 1;
                        for (int t = 0; t < SEQ_TRACKS; t++) {
                            if ((raw10[lanes_at] >> t) & 1) {
                                memcpy(b->m.lanes[t], raw10 + at, 2 * SEQ_LANES);
                                at += 2 * SEQ_LANES;
                            }
                        }
                    }
                    if (b->m.mtail_len > SEQ_MOD_TAIL_MAX || (b->m.mtail_len && b->m.ext_len < EXT_TABLE + b->m.mtail_len)) {
                        return SEC_STALE;
                    }
                }
                if (b->m.ext_len > 0 && full) {         /* the pattern pool must be whole and belong to this save */
                    if (b->m.ext_len < SEQ_PATTERNS * 4u || b->m.ext_len > SEQ_BANK_STREAM_MAX ||
                        !ext_read(ext, b->h.counter, b->m.ext_len, b->m.ext_crc, NULL, NULL, 0, NULL)) {
                        return SEC_STALE;
                    }
                }
            }
            b->p.name[PROJECT_NAME_LEN] = 0;
            return SEC_VALID;
        }
        if (b->h.version == VERSION_OCT || b->h.version == VERSION_MX) {
            uint8_t *raw = classify_buf;
            unsigned fixed = sizeof(payload_t) + FIXED8_SIZE;
            storage_read(addr + sizeof(header_t), raw, fixed);
            uint8_t *modes = raw + sizeof(payload_t);
            unsigned total = fixed + extras_len(modes, b->h.version);
            if (total > MAX_IMAGE) {
                return SEC_STALE;               /* a mode byte that makes no sense */
            }
            storage_read(addr + sizeof(header_t) + fixed, raw + fixed, total - fixed);
            if (b->h.crc != persist_crc32(raw, total)) {
                return SEC_STALE;
            }
            unpack_image(raw, b, b->h.version);
            b->p.name[PROJECT_NAME_LEN] = 0;
            return SEC_VALID;
        }
        if (b->h.version == VERSION_STOCH) {
            storage_read(addr + sizeof(header_t), &b->p, sizeof(b->p) + MODES_V7_SIZE);
            b->p.name[PROJECT_NAME_LEN] = 0;
            default_matrix(&b->m);
            return b->h.crc == persist_crc32(&b->p, sizeof(b->p) + MODES_V7_SIZE) ? SEC_VALID : SEC_STALE;
        }
        if (b->h.version == VERSION_LANES) {
            storage_read(addr + sizeof(header_t), &b->p, sizeof(b->p) + MODES_V6_SIZE);
            b->p.name[PROJECT_NAME_LEN] = 0;
            default_stoch(&b->m);
            default_matrix(&b->m);
            return b->h.crc == persist_crc32(&b->p, sizeof(b->p) + MODES_V6_SIZE) ? SEC_VALID : SEC_STALE;
        }
        if (b->h.version == VERSION_MODES) {
            storage_read(addr + sizeof(header_t), &b->p, sizeof(b->p) + MODES_V5_SIZE);
            b->p.name[PROJECT_NAME_LEN] = 0;
            default_lanes(&b->m);
            default_stoch(&b->m);
            default_matrix(&b->m);
            return b->h.crc == persist_crc32(&b->p, sizeof(b->p) + MODES_V5_SIZE) ? SEC_VALID : SEC_STALE;
        }
        if (b->h.version == VERSION_NAMED) {
            storage_read(addr + sizeof(header_t), &b->p, sizeof(b->p));
            b->p.name[PROJECT_NAME_LEN] = 0;
            for (int t = 0; t < SEQ_TRACKS; t++) {
                b->m.mode[t] = SEQ_MODE_POLY;       /* they were all poly then */
            }
            default_lanes(&b->m);
            default_stoch(&b->m);
            default_matrix(&b->m);
            return b->h.crc == persist_crc32(&b->p, sizeof(b->p)) ? SEC_VALID : SEC_STALE;
        }
        if (b->h.version == VERSION_LEGACY) {
            storage_read(addr + sizeof(header_t), &b->p.base, sizeof(b->p.base));
            if (b->h.crc != persist_crc32(&b->p.base, sizeof(b->p.base))) {
                return SEC_STALE;
            }
            memcpy(b->p.name, "SAVE", 5);
            for (int t = 0; t < SEQ_TRACKS; t++) {
                b->m.mode[t] = SEQ_MODE_POLY;
            }
            default_lanes(&b->m);
            default_stoch(&b->m);
            default_matrix(&b->m);
            return SEC_VALID;
        }
        return SEC_STALE;       /* a version we don't know, but it carries our magic */
    }
    /* No magic: it may only be blank. Read the whole sector to be sure. */
    uint8_t chunk[256];
    for (uint32_t off = 0; off < (full ? SECTOR : sizeof(chunk)); off += sizeof(chunk)) {
        storage_read(addr + off, chunk, sizeof(chunk));
        if (!all_ff(chunk, sizeof(chunk))) {
            return SEC_FOREIGN;
        }
    }
    return SEC_BLANK;
}

/* Our own bytes for the state of a slot. */
typedef enum { SP_BLANK, SP_OURS, SP_FOREIGN } spill_kind_t;

/* A spill sector holds one of our spill headers, or is blank, or is somebody else's. */
static spill_kind_t spill_kind(uint32_t addr, bool full, uint32_t magic)
{
    spill_header_t h;
    storage_read(addr, &h, sizeof(h));
    if (h.magic == magic) {
        return SP_OURS;
    }
    uint8_t chunk[256];
    for (uint32_t off = 0; off < (full ? SECTOR : sizeof(chunk)); off += sizeof(chunk)) {
        storage_read(addr + off, chunk, sizeof(chunk));
        if (!all_ff(chunk, sizeof(chunk))) {
            return SP_FOREIGN;
        }
    }
    return SP_BLANK;
}

typedef struct {
    sec_kind_t kind[2];
    spill_kind_t spill[2];
    uint32_t counter[2];
    int newest;             /* 0, 1, or -1 if neither sector is valid */
} slot_scan_t;

static bool slot_locked(const slot_scan_t *sc)
{
    return sc->kind[0] == SEC_FOREIGN || sc->kind[1] == SEC_FOREIGN
           || sc->spill[0] == SP_FOREIGN || sc->spill[1] == SP_FOREIGN;
}

static blob_t scan_blob;        /* a scratch project for looking at sectors (also backup and restore: RAM is short) */

static void scan_slot(int slot, slot_scan_t *out, blob_t *newest_blob, bool full)
{
    out->newest = -1;
    for (int k = 0; k < 2; k++) {
        out->spill[k] = spill_kind(spill_addr(slot, k), full, SPILL_MAGIC);
        out->kind[k] = classify(sector_addr(slot, k), spill_addr(slot, k), ext_addr(slot, k), &scan_blob, full);
        out->counter[k] = scan_blob.h.counter;
        if (out->kind[k] == SEC_VALID &&
            (out->newest < 0 || out->counter[k] - out->counter[out->newest] < 0x80000000u)) {
            out->newest = k;
            if (newest_blob) {
                *newest_blob = scan_blob;
            }
        }
    }
}

persist_result_t persist_list(project_info_t out[PROJECT_COUNT])
{
    if (!flash_ok()) {
        return PERSIST_NO_FLASH;
    }
    static blob_t b;
    for (int s = 0; s < PROJECT_COUNT; s++) {
        slot_scan_t sc;
        scan_slot(s, &sc, &b, false);
        memset(&out[s], 0, sizeof(out[s]));
        if (slot_locked(&sc)) {
            out[s].state = SLOT_LOCKED;
        } else if (sc.newest >= 0) {
            out[s].state = SLOT_USED;
            memcpy(out[s].name, b.p.name, PROJECT_NAME_LEN);
            out[s].counter = b.h.counter;
        }
    }
    return PERSIST_OK;
}

static void clean_name(char out[PROJECT_NAME_LEN + 1], const char *name)
{
    memset(out, 0, PROJECT_NAME_LEN + 1);
    for (int i = 0; i < PROJECT_NAME_LEN && name[i]; i++) {
        out[i] = (name[i] >= 32 && name[i] <= 126) ? name[i] : ' ';
    }
    for (int i = PROJECT_NAME_LEN - 1; i >= 0 && (out[i] == ' ' || out[i] == 0); i--) {
        out[i] = 0;
    }
    if (!out[0]) {
        memcpy(out, "UNTITLED", 9);
    }
}

/* The highest counter in the whole project area: the next save gets one more. */
/* ---- backup and restore: the sectors of one copy of a project, as they are */

static int bk_slot = -1, bk_which;              /* the copy persist_backup_info() chose */
static int rs_slot = -1, rs_which;              /* the copy being restored */
static uint16_t rs_started;                     /* units whose first bytes (our magic) have been written */

static uint32_t unit_addr(int slot, int which, unsigned unit)
{
    return unit == 0 ? sector_addr(slot, which) : unit == 1 ? spill_addr(slot, which) : ext_addr(slot, which) + (unit - 2) * SECTOR;
}

static uint32_t unit_magic(unsigned unit)
{
    return unit == 0 ? MAGIC : unit == 1 ? SPILL_MAGIC : EXT_MAGIC;
}

static bool sector_blank(uint32_t addr)
{
    uint8_t chunk[256];
    for (uint32_t off = 0; off < SECTOR; off += sizeof(chunk)) {
        storage_read(addr + off, chunk, sizeof(chunk));
        if (!all_ff(chunk, sizeof(chunk))) {
            return false;
        }
    }
    return true;
}

persist_result_t persist_backup_info(int slot, uint16_t *units, char name[PROJECT_NAME_LEN + 1])
{
    bk_slot = -1;
    *units = 0;
    name[0] = 0;
    if (slot < 0 || slot >= PROJECT_COUNT) {
        return PERSIST_BAD_SLOT;
    }
    if (!flash_ok()) {
        return PERSIST_NO_FLASH;
    }
    slot_scan_t sc;
    scan_slot(slot, &sc, NULL, true);
    if (sc.newest < 0) {
        return slot_locked(&sc) ? PERSIST_LOCKED : PERSIST_NOTHING_SAVED;
    }
    *units = 1;
    for (unsigned u = 1; u < PERSIST_UNITS; u++) {          /* the other sectors that carry this save's counter */
        uint32_t head[2];
        storage_read(unit_addr(slot, sc.newest, u), head, sizeof(head));
        if (head[0] == unit_magic(u) && head[1] == sc.counter[sc.newest]) {
            *units |= (uint16_t)(1u << u);
        }
    }
    classify(sector_addr(slot, sc.newest), spill_addr(slot, sc.newest), ext_addr(slot, sc.newest), &scan_blob, true);
    memcpy(name, scan_blob.p.name, PROJECT_NAME_LEN);
    name[PROJECT_NAME_LEN] = 0;
    bk_slot = slot;
    bk_which = sc.newest;
    return PERSIST_OK;
}

bool persist_backup_read(int slot, unsigned unit, unsigned off, uint8_t *dst, unsigned n)
{
    if (slot != bk_slot || slot < 0 || unit >= PERSIST_UNITS || off + n > SECTOR) {
        return false;
    }
    storage_read(unit_addr(slot, bk_which, unit) + off, dst, n);
    return true;
}

persist_result_t persist_restore_begin(int slot)
{
    rs_slot = -1;
    bk_slot = -1;
    if (slot < 0 || slot >= PROJECT_COUNT) {
        return PERSIST_BAD_SLOT;
    }
    if (!flash_ok()) {
        return PERSIST_NO_FLASH;
    }
    slot_scan_t sc;
    scan_slot(slot, &sc, NULL, true);
    if (slot_locked(&sc)) {
        return PERSIST_LOCKED;
    }
    int target = sc.newest < 0 ? 0 : 1 - sc.newest;
    for (unsigned u = 2; u < PERSIST_UNITS; u++) {          /* the pool sectors too must be ours or blank */
        if (spill_kind(unit_addr(slot, target, u), true, EXT_MAGIC) == SP_FOREIGN) {
            return PERSIST_LOCKED;
        }
    }
    uint32_t main_sector = sector_addr(slot, target);
    if (!sector_blank(main_sector) && !storage_erase(main_sector, SECTOR)) {
        return PERSIST_ERASE_REFUSED;
    }
    rs_slot = slot;
    rs_which = target;
    rs_started = 0;
    return PERSIST_OK;
}

persist_result_t persist_restore_prepare(unsigned unit)
{
    if (rs_slot < 0 || unit >= PERSIST_UNITS) {
        return PERSIST_BAD_SLOT;
    }
    uint32_t addr = unit_addr(rs_slot, rs_which, unit);
    if (!sector_blank(addr) && !storage_erase(addr, SECTOR)) {
        return PERSIST_ERASE_REFUSED;
    }
    rs_started &= (uint16_t)~(1u << unit);
    return PERSIST_OK;
}

persist_result_t persist_restore_write(unsigned unit, unsigned off, const uint8_t *src, unsigned n)
{
    if (rs_slot < 0 || unit >= PERSIST_UNITS || n > SECTOR || off > SECTOR - n) {
        return PERSIST_BAD_SLOT;
    }
    if (off == 0) {                 /* a sector must start with its magic, or it would read as somebody else's data */
        uint32_t magic = 0;
        if (n >= sizeof(magic)) {
            memcpy(&magic, src, sizeof(magic));
        }
        if (magic != unit_magic(unit)) {
            return PERSIST_VERIFY_FAILED;
        }
    } else if (!(rs_started >> unit & 1)) {
        return PERSIST_BAD_SLOT;
    }
    uint32_t addr = unit_addr(rs_slot, rs_which, unit) + off;
    if (!storage_write(addr, src, n)) {
        return PERSIST_WRITE_FAILED;
    }
    uint8_t check[64];
    for (unsigned i = 0; i < n; i += sizeof(check)) {
        unsigned m = n - i < sizeof(check) ? n - i : sizeof(check);
        storage_read(addr + i, check, m);
        if (memcmp(check, src + i, m) != 0) {
            return PERSIST_VERIFY_FAILED;
        }
    }
    rs_started |= (uint16_t)(1u << unit);
    return PERSIST_OK;
}

persist_result_t persist_restore_end(void)
{
    if (rs_slot < 0) {
        return PERSIST_BAD_SLOT;
    }
    uint32_t addr = sector_addr(rs_slot, rs_which);
    if (classify(addr, spill_addr(rs_slot, rs_which), ext_addr(rs_slot, rs_which), &scan_blob, true) != SEC_VALID) {
        if (!sector_blank(addr) && !storage_erase(addr, SECTOR)) {
            return PERSIST_ERASE_REFUSED;
        }
        rs_slot = -1;
        return PERSIST_VERIFY_FAILED;           /* the slot's old project is as it was */
    }
    uint32_t restored = scan_blob.h.counter;
    int other = 1 - rs_which;
    if (classify(sector_addr(rs_slot, other), spill_addr(rs_slot, other), ext_addr(rs_slot, other), &scan_blob, true) == SEC_VALID
        && scan_blob.h.counter - restored < 0x80000000u     /* it would still count as the newer one */
        && !storage_erase(sector_addr(rs_slot, other), SECTOR)) {
        return PERSIST_ERASE_REFUSED;               /* call again later */
    }
    rs_slot = -1;
    return PERSIST_OK;
}

static uint32_t highest_counter(void)
{
    uint32_t best = 0;
    for (int s = 0; s < PROJECT_COUNT; s++) {
        for (int k = 0; k < 2; k++) {
            header_t h;
            storage_read(sector_addr(s, k), &h, sizeof(h));
            if (h.magic == MAGIC && h.counter - best < 0x80000000u && h.counter != best) {
                best = h.counter;
            }
        }
    }
    return best;
}

persist_result_t persist_save(int slot, const char *name, const seq_t *s, const persist_settings_t *set)
{
    rs_slot = -1;                   /* a restore in progress would work from a stale picture */
    if (slot < 0 || slot >= PROJECT_COUNT) {
        return PERSIST_BAD_SLOT;
    }
    if (!flash_ok()) {
        return PERSIST_NO_FLASH;
    }

    slot_scan_t sc;
    scan_slot(slot, &sc, NULL, true);          /* a save checks the whole sector */
    if (slot_locked(&sc)) {
        return PERSIST_LOCKED;      /* not ours: nothing is erased, nothing is written */
    }
    int target = sc.newest < 0 ? (sc.kind[0] == SEC_BLANK ? 0 : sc.kind[1] == SEC_BLANK ? 1 : 0)
                               : 1 - sc.newest;

    static blob_t b, check;
    memset(&b, 0, sizeof(b));
    b.p.base.set = *set;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        pat_to_blob(&b, t, &s->track[t].pat);
        b.m.trk_x[t][0] = s->track[t].hum_time;
        b.m.trk_x[t][1] = s->track[t].hum_vel;
        b.m.trk_x[t][2] = s->track[t].swing;
        b.m.trk_x[t][3] = s->track[t].cv_mode;
        b.m.trk_x[t][4] = s->track[t].lock_cc;
        b.m.trk_y[t][0] = s->track[t].bank_msb;
        b.m.trk_y[t][1] = s->track[t].bank_lsb;
        b.m.trk_y[t][2] = s->track[t].program;
        b.p.base.muted[t] = s->track[t].muted;
        b.m.mode[t] = s->track[t].mode;
        b.m.chord[t] = s->track[t].chord;
        memcpy(b.m.lane_note[t], s->track[t].lane_note, SEQ_LANES);
        b.m.stoch[t] = s->track[t].stoch;
        b.m.mx[t] = s->track[t].mx;
        b.m.mx_base[t] = s->track[t].mx_base;
        b.m.arp[t] = s->track[t].arp;
        b.m.lfo[t] = s->track[t].lfo;
        b.m.div[t] = s->track[t].div;
        memcpy(b.m.lane_chan[t], s->track[t].lane_chan, SEQ_LANES);
        b.m.stoch2[t][0] = s->track[t].svel_lo;
        b.m.stoch2[t][1] = s->track[t].svel_hi;
        b.m.stoch2[t][2] = s->track[t].sgate_lo;
        b.m.stoch2[t][3] = s->track[t].sgate_hi;
    }
    b.m.song = s->song;
    b.m.opts = s->opts;
    /* The other patterns: the pool is written to the target copy's extra sectors (only when it holds something). */
    const seq_bank_t *bk = s->bank;
    unsigned tail_len = seq_mod_pack(s, tail);             /* the live pattern's modulation lanes ride at the end of the stream */
    unsigned ext_len = (bk && bk->used > 0) || tail_len ? EXT_TABLE + (bk ? bk->used : 0) + tail_len : 0;
    if (bk && bk->used == 0 && !tail_len) {
        ext_len = 0;
    }
    unsigned nsec = (ext_len + EXT_DATA - 1) / EXT_DATA;
    uint32_t ext0 = ext_addr(slot, target);
    spill_kind_t ext_state[PROJECT_EXT_SECTORS];
    uint32_t ext_crc = 0;
    for (unsigned k = 0; k < nsec; k++) {
        ext_state[k] = spill_kind(ext0 + k * SECTOR, true, EXT_MAGIC);
        if (ext_state[k] == SP_FOREIGN) {
            return PERSIST_LOCKED;      /* somebody else's data in the way: nothing is erased, nothing is written */
        }
    }
    if (ext_len) {
        uint32_t c = 0xFFFFFFFFu;
        for (unsigned o = 0; o < ext_len; o += EXT_DATA) {
            unsigned n = ext_len - o < EXT_DATA ? ext_len - o : EXT_DATA;
            stream_copy(bk, tail, o, n, ext_buf);
            c = crc_step(c, ext_buf, n);
        }
        ext_crc = ~c;
    }
    for (int i = 0; i < SEQ_SONG_MAX; i++) {
        b.m.song_pat[i] = s->song.e[i].pat1 <= SEQ_PATTERNS ? s->song.e[i].pat1 : 0;
        b.m.song.e[i].pat1 = b.m.song_pat[i];
    }
    b.m.pat_active = s->bank && s->pattern < SEQ_PATTERNS ? s->pattern : 0;
    b.m.ext_len = (uint16_t)ext_len;
    b.m.ext_crc = ext_crc;
    clean_name(b.p.name, name);
    b.h.magic = MAGIC;
    bool uses_patterns = b.m.pat_active != 0 || ext_len != 0;
    for (int i = 0; i < SEQ_SONG_MAX; i++) {
        uses_patterns |= b.m.song_pat[i] != 0;
    }
    bool uses_lanes = tail_len != 0;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        for (int l = 0; l < SEQ_MODL; l++) {
            const seq_mroute_t *r = &s->track[t].mroute[l];
            b.m.route[t][l] = *r;
            uses_lanes |= r->type != SEQ_MT_OFF || r->cv || r->d[0].target != SEQ_MD_OFF || r->d[1].target != SEQ_MD_OFF;
        }
    }
    b.m.mtail_len = (uint16_t)tail_len;
    bool uses_harm = false;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        b.m.harm[t] = s->track[t].harm;
        uses_harm |= s->track[t].harm != 0;
    }
    bool uses_outs = false;
    for (int o = 0; o < SEQ_TRACKS; o++) {
        b.m.outs[o] = s->cvo[o];
        b.m.outs[SEQ_TRACKS + o] = s->gto[o];
        uses_outs |= !seq_out_is_default(&s->cvo[o], false, o) || !seq_out_is_default(&s->gto[o], true, o);
    }
    bool uses_cond = false;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        for (int i = 0; s->track[t].mode == SEQ_MODE_MATRIX && i < SEQ_MX_CELLS; i++) {
            uses_cond |= s->track[t].mx.cell[MX_PROB][i] >= SEQ_COND_BASE;
        }
    }
    bool uses_hi = false;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        for (int i = 0; full_notes(s->track[t].mode) && i < SEQ_MAX_STEPS; i++) {
            for (int k = SEQ_POLY_V3; k < SEQ_POLY; k++) {
                uses_hi |= s->track[t].pat.steps[i].note[k] != SEQ_NOTE_NONE;
            }
        }
    }
    bool uses_lane = false;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        for (int l = 0; l < SEQ_LANES; l++) {
            b.m.lanes[t][l] = s->track[t].lane_len[l];
            b.m.lanes[t][SEQ_LANES + l] = (uint8_t)s->track[t].lane_trim[l];
            uses_lane |= s->track[t].lane_len[l] != 0 || s->track[t].lane_trim[l] != 0;
        }
    }
    bool uses_acc = s->bank && seq_bank_uses_rep(s->bank);
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_accum_t d;
        seq_accum_default(&d);
        b.m.accum[t] = s->track[t].accum;
        uses_acc |= memcmp(&d, &b.m.accum[t], sizeof(d)) != 0;
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            uses_acc |= s->track[t].pat.steps[i].rep != 0 || s->track[t].pat.steps[i].acc != 0;
        }
    }
    b.h.version = uses_lane ? VERSION : uses_acc ? VERSION_A : uses_hi ? VERSION_N : uses_cond ? VERSION_Q : uses_outs ? VERSION_R : uses_harm ? VERSION_H : uses_lanes ? VERSION_V : uses_patterns ? VERSION_W : VERSION_Z;   /* a project that uses neither stays a version-14 one */
    if (b.h.version < VERSION_V) {
        memset(b.m.route, 0, sizeof(b.m.route));
    }
    if (b.h.version < VERSION_A) {
        for (int t = 0; t < SEQ_TRACKS; t++) {          /* not in the image: what a reader assumes */
            seq_accum_default(&b.m.accum[t]);
        }
    }
    b.h.counter = highest_counter() + 1;
    normalise(&b);
    static uint8_t image[MAX_IMAGE];
    pack_src = s;
    unsigned image_len = pack_image(&b, image);
    if (image_len > IMAGE_CAP) {
        return PERSIST_TOO_BIG;                 /* nothing has been erased or written yet */
    }
    b.h.crc = persist_crc32(image, image_len);

    uint32_t addr = sector_addr(slot, target);
    uint32_t spill = spill_addr(slot, target);
    unsigned first = image_len < PRIM_CAP ? image_len : PRIM_CAP;
    for (unsigned k = 0; k < nsec; k++) {       /* the pattern pool first: it belongs to the copy being replaced */
        uint32_t sa = ext0 + k * SECTOR;
        if (ext_state[k] != SP_BLANK && !storage_erase(sa, SECTOR)) {
            return PERSIST_ERASE_REFUSED;
        }
        ext_header_t h = {EXT_MAGIC, b.h.counter, k, 0xFFFFFFFFu};
        unsigned n = ext_len - k * EXT_DATA < EXT_DATA ? ext_len - k * EXT_DATA : EXT_DATA;
        stream_copy(bk, tail, k * EXT_DATA, n, ext_buf);
        if (!storage_write(sa, &h, sizeof(h)) || !storage_write(sa + sizeof(h), ext_buf, n)) {
            return PERSIST_WRITE_FAILED;
        }
    }
    if (image_len > PRIM_CAP) {
        /* The rest goes to the spill sector first. It belongs to the copy being replaced (the older one), so the
         * newest project is never touched; the counter in its header ties it to this save. */
        if (sc.spill[target] != SP_BLANK && !storage_erase(spill, SECTOR)) {
            return PERSIST_ERASE_REFUSED;
        }
        spill_header_t sh = {SPILL_MAGIC, b.h.counter, {0xFFFFFFFFu, 0xFFFFFFFFu}};
        if (!storage_write(spill, &sh, sizeof(sh)) ||
            !storage_write(spill + sizeof(sh), image + PRIM_CAP, image_len - PRIM_CAP)) {
            return PERSIST_WRITE_FAILED;
        }
    }
    if (!storage_erase(addr, SECTOR)) {
        return PERSIST_ERASE_REFUSED;
    }
    /* Header first: if power fails halfway the checksum doesn't match, the sector reads as
     * stale (ours, reusable) and the slot's other sector still holds the previous project. */
    if (!storage_write(addr, &b.h, sizeof(b.h)) ||
        !storage_write(addr + sizeof(header_t), image, first)) {
        return PERSIST_WRITE_FAILED;
    }
    if (classify(addr, spill, ext0, &check, true) != SEC_VALID || memcmp(&check, &b, sizeof(b)) != 0) {
        return PERSIST_VERIFY_FAILED;
    }
    return PERSIST_OK;
}

static uint8_t clamp8(uint8_t v, uint8_t lo, uint8_t hi) { return v < lo ? lo : v > hi ? hi : v; }

/* The sequencer's pattern <-> the blob's (the old layout plus the version-12 per-step bytes). */
static void pat_to_blob(blob_t *b, int t, const seq_pattern_t *p)
{
    pattern_v3_t *d = &b->p.base.pat[t];
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        const seq_step_t *st = &p->steps[i];
        memcpy(d->steps[i].note, st->note, SEQ_POLY_V3);
        d->steps[i].vel = st->vel;
        d->steps[i].gate = st->gate;
        d->steps[i].prob = st->prob;
        b->m.step_x[t][i][0] = st->rat;
        b->m.step_x[t][i][1] = st->lock;
    }
    d->length = p->length;
    d->dir = p->dir;
    d->def_vel = p->def_vel;
    d->def_gate = p->def_gate;
}

static void pat_from_blob(seq_pattern_t *p, const blob_t *b, int t)
{
    const pattern_v3_t *d = &b->p.base.pat[t];
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        seq_step_t *st = &p->steps[i];
        memcpy(st->note, d->steps[i].note, SEQ_POLY_V3);
        memset(st->note + SEQ_POLY_V3, SEQ_NOTE_NONE, SEQ_POLY - SEQ_POLY_V3);   /* notes 5-8 come later, from version 20 */
        st->vel = d->steps[i].vel;
        st->gate = d->steps[i].gate;
        st->prob = d->steps[i].prob;
        st->rat = seq_rat_clean(b->m.step_x[t][i][0]);
        st->lock = b->m.step_x[t][i][1] > 127 ? SEQ_LOCK_NONE : b->m.step_x[t][i][1];
        st->rep = 0;                                    /* version 21 reads them later */
        st->acc = 0;
    }
    p->length = d->length;
    p->dir = d->dir;
    p->def_vel = d->def_vel;
    p->def_gate = d->def_gate;
}

static void sanitize(seq_pattern_t *p)
{
    p->length = clamp8(p->length, 1, SEQ_MAX_STEPS);
    if (p->dir >= SEQ_DIR_COUNT) {
        p->dir = SEQ_FWD;
    }
    p->def_vel = clamp8(p->def_vel, 1, 127);
    p->def_gate = clamp8(p->def_gate, 1, SEQ_GATE_MAX);
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        seq_step_t *st = &p->steps[i];
        for (int n = 0; n < SEQ_POLY; n++) {
            if (st->note[n] > 127 && !seq_mark_ok(n, st->note[n])) {
                st->note[n] = SEQ_NOTE_NONE;
            }
        }
        st->vel = clamp8(st->vel, 1, 127);
        st->gate = clamp8(st->gate, 1, SEQ_GATE_MAX);
        st->prob = clamp8(st->prob, 0, SEQ_COND_MAX);      /* above 100: a trig condition */
    }
}

persist_result_t persist_load(int slot, seq_t *s, persist_settings_t *set, char name[PROJECT_NAME_LEN + 1])
{
    if (slot < 0 || slot >= PROJECT_COUNT) {
        return PERSIST_BAD_SLOT;
    }
    if (!flash_ok()) {
        return PERSIST_NO_FLASH;
    }
    static blob_t best;
    slot_scan_t sc;
    scan_slot(slot, &sc, &best, true);          /* a load checks the pattern pool too */
    if (sc.newest < 0) {
        return PERSIST_NOTHING_SAVED;
    }
    *set = best.p.base.set;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_pattern_t *p = &s->track[t].pat;
        pat_from_blob(p, &best, t);
        sanitize(p);
        s->track[t].muted = best.p.base.muted[t] != 0;
        s->track[t].lane_mute = s->track[t].lane_solo = 0;
        for (int l = 0; l < SEQ_LANES; l++) {               /* (zero in projects older than version 22) */
            int len = best.m.lanes[t][l], trim = (int8_t)best.m.lanes[t][SEQ_LANES + l];
            s->track[t].lane_len[l] = (uint8_t)(len > SEQ_MAX_STEPS ? 0 : len);
            s->track[t].lane_trim[l] = (int8_t)(trim < SEQ_TRIM_MIN ? SEQ_TRIM_MIN : trim > SEQ_TRIM_MAX ? SEQ_TRIM_MAX : trim);
        }
        s->track[t].mode = best.m.mode[t] < SEQ_MODE_COUNT ? best.m.mode[t] : SEQ_MODE_MONO;
        seq_chord_t c = best.m.chord[t];
        s->track[t].chord.type = c.type < SEQ_CHORD_TYPES ? c.type : 0;
        s->track[t].chord.voicing = c.voicing < SEQ_VOICINGS ? c.voicing : 0;
        s->track[t].chord.spread = c.spread < SEQ_SPREADS ? c.spread : 0;
        s->track[t].chord.strum = c.strum <= SEQ_STRUM_MAX ? c.strum : 0;
        for (int l = 0; l < SEQ_LANES; l++) {
            s->track[t].lane_note[l] = best.m.lane_note[t][l] & 0x7F;
        }
        seq_stoch_t st = best.m.stoch[t];
        s->track[t].stoch.density = st.density > 100 ? 100 : st.density;
        s->track[t].stoch.mutate = st.mutate > 100 ? 100 : st.mutate;
        s->track[t].stoch.low = st.low & 0x7F;
        s->track[t].stoch.high = st.high & 0x7F;
        s->track[t].stoch.weights = st.weights < SEQ_W_COUNT ? st.weights : SEQ_W_FLAT;
        seq_matrix_t *dm = &s->track[t].mx;
        const seq_matrix_t *sm = &best.m.mx[t];
        for (int k = 0; k < SEQ_MX; k++) {
            for (int i = 0; i < SEQ_MX_CELLS; i++) {
                dm->cell[k][i] = seq_mx_clean(k, sm->cell[k][i]);
            }
            dm->len[k] = sm->len[k] < 1 ? 1 : sm->len[k] > SEQ_MX_CELLS ? SEQ_MX_CELLS : sm->len[k];
            dm->speed[k] = sm->speed[k] < SEQ_MX_SPEEDS ? sm->speed[k] : 3;
        }
        s->track[t].mx_base = best.m.mx_base[t] & 0x7F;
        s->track[t].arp = best.m.arp[t];
        s->track[t].lfo = best.m.lfo[t];
        s->track[t].div = best.m.div[t] < SEQ_DIVS ? best.m.div[t] : SEQ_DIV_DEFAULT;
        for (int l = 0; l < SEQ_LANES; l++) {
            s->track[t].lane_chan[l] = best.m.lane_chan[t][l] > 16 ? 0 : best.m.lane_chan[t][l];
        }
        s->track[t].svel_lo = best.m.stoch2[t][0] & 0x7F;
        s->track[t].svel_hi = best.m.stoch2[t][1] & 0x7F;
        s->track[t].sgate_lo = best.m.stoch2[t][2] > SEQ_GATE_TICKS_MAX ? SEQ_GATE_TICKS_MAX : best.m.stoch2[t][2];
        s->track[t].sgate_hi = best.m.stoch2[t][3] > SEQ_GATE_TICKS_MAX ? SEQ_GATE_TICKS_MAX : best.m.stoch2[t][3];
        s->track[t].hum_time = clamp8(best.m.trk_x[t][0], 0, 100);
        s->track[t].hum_vel = clamp8(best.m.trk_x[t][1], 0, 100);
        s->track[t].swing = (best.m.trk_x[t][2] >= 50 && best.m.trk_x[t][2] <= 75) ? best.m.trk_x[t][2] : 0;
        s->track[t].cv_mode = best.m.trk_x[t][3] < SEQ_CV_MODES ? best.m.trk_x[t][3] : 0;
        s->track[t].lock_cc = best.m.trk_x[t][4] & 0x7F;
        s->track[t].bank_msb = best.m.trk_y[t][0] > 127 ? SEQ_PC_OFF : best.m.trk_y[t][0];
        s->track[t].bank_lsb = best.m.trk_y[t][1] > 127 ? SEQ_PC_OFF : best.m.trk_y[t][1];
        s->track[t].program = best.m.trk_y[t][2] > 127 ? SEQ_PC_OFF : best.m.trk_y[t][2];
        for (int l = 0; l < SEQ_MODL; l++) {
            seq_mroute_t r = best.m.route[t][l];
            if (best.h.version < VERSION_V) {
                seq_mod_route_default(&r, l);           /* an older project: no lanes routed */
            }
            r.type = r.type < SEQ_MT_TYPES ? r.type : SEQ_MT_OFF;
            r.cc &= 0x7F;
            r.min &= 0x7F;
            r.max &= 0x7F;
            r.smooth = r.smooth ? 1 : 0;
            r.cv = r.cv <= SEQ_TRACKS ? r.cv : 0;
            for (int k = 0; k < 2; k++) {
                r.d[k].target = r.d[k].target < SEQ_MD_COUNT ? r.d[k].target : SEQ_MD_OFF;
                r.d[k].amount = r.d[k].amount < -100 ? -100 : r.d[k].amount > 100 ? 100 : r.d[k].amount;
                r.d[k].offset = r.d[k].offset < -100 ? -100 : r.d[k].offset > 100 ? 100 : r.d[k].offset;
            }
            s->track[t].mroute[l] = r;
            s->track[t].mmuted[l] = false;
            s->track[t].mlast[l] = -1;
            s->track[t].mlive[l] = -1;
        }
        s->track[t].harm = best.h.version >= VERSION_H && best.m.harm[t] <= SEQ_TRACKS ? best.m.harm[t] : 0;
        s->track[t].hn = 0;
        s->track[t].lock_val = -1;
        s->track[t].rat_left = 0;
        s->track[t].restart = false;
        s->track[t].lfo_cc = -1;
        s->track[t].live_n = 0;
        s->track[t].arp_run = 0;
    }
    s->song = best.m.song;
    s->song.on = s->song.on ? 1 : 0;
    s->song.len = s->song.len > SEQ_SONG_MAX ? SEQ_SONG_MAX : s->song.len;
    for (int i = 0; i < SEQ_SONG_MAX; i++) {
        s->song.e[i].bars = s->song.e[i].bars < 1 ? 1 : s->song.e[i].bars > 32 ? 32 : s->song.e[i].bars;
        s->song.e[i].page = s->song.e[i].page > SEQ_SONG_ALL ? SEQ_SONG_ALL : s->song.e[i].page;
        s->song.e[i].transpose = s->song.e[i].transpose < -12 ? -12 : s->song.e[i].transpose > 12 ? 12 : s->song.e[i].transpose;
        s->song.e[i].jump = s->song.e[i].jump > s->song.len ? 0 : s->song.e[i].jump;
        s->song.e[i].pat1 = s->song.e[i].pat1 > SEQ_PATTERNS ? 0 : s->song.e[i].pat1;
    }
    s->pattern = 0;
    unsigned tail_len = best.h.version >= VERSION_V ? best.m.mtail_len : 0;
    unsigned pool_len = best.m.ext_len >= EXT_TABLE + tail_len ? best.m.ext_len - EXT_TABLE - tail_len : 0;
    uint8_t tbl[EXT_TABLE];
    bool ext_ok = best.m.ext_len >= EXT_TABLE && pool_len <= SEQ_BANK_POOL &&
                  ext_read(ext_addr(slot, sc.newest), best.h.counter, best.m.ext_len, best.m.ext_crc, tbl,
                           s->bank ? s->bank->data : NULL, tail_len, tail);
    if (!ext_ok || !seq_mod_unpack(s, tail, tail_len)) {
        seq_mod_unpack(s, NULL, 0);             /* no lanes in the live pattern */
    }
    if (s->bank) {                              /* the other patterns, and which one the main image is */
        seq_bank_clear(s->bank);
        if (ext_ok && best.m.ext_len >= EXT_TABLE) {
            memcpy(s->bank->off, tbl, sizeof(s->bank->off));
            memcpy(s->bank->len, tbl + sizeof(s->bank->off), sizeof(s->bank->len));
            s->bank->used = (uint16_t)pool_len;
            if (!seq_bank_valid(s->bank)) {
                seq_bank_clear(s->bank);
            }
        }
        s->pattern = best.m.pat_active < SEQ_PATTERNS ? best.m.pat_active : 0;
        s->bank->len[s->pattern] = 0;           /* (the main image is that pattern: nothing is stored for it) */
        s->bank->off[s->pattern] = 0;
    } else {
        for (int i = 0; i < SEQ_SONG_MAX; i++) {
            s->song.e[i].pat1 = 0;
        }
    }
    s->song.once = s->song.once ? 1 : 0;
    seq_song_restart(s);
    if (best.h.version >= VERSION_N) {                /* notes 5-8 of Poly and Multi steps: read straight from the sector (it passed its checksum) */
        static uint8_t hi[NOTES_HI_TRACK];
        unsigned off = image10_len(best.m.mode) + EXT_SIZE + X_SIZE + Y_SIZE + z_len(best.m.mode) + W_SIZE + V_SIZE + H_SIZE + R_SIZE + q_len(best.m.mode);
        for (int t = 0; t < SEQ_TRACKS; t++) {
            if (!full_notes(best.m.mode[t])) {
                continue;
            }
            read_image(sector_addr(slot, sc.newest), spill_addr(slot, sc.newest), off, hi, NOTES_HI_TRACK);
            off += NOTES_HI_TRACK;
            for (int i = 0; i < SEQ_MAX_STEPS; i++) {
                for (int k = 0; k < SEQ_POLY - SEQ_POLY_V3; k++) {
                    uint8_t v = hi[i * (SEQ_POLY - SEQ_POLY_V3) + k];
                    s->track[t].pat.steps[i].note[SEQ_POLY_V3 + k] = v > 127 && !seq_mark_ok(SEQ_POLY_V3 + k, v)
                                                                 ? SEQ_NOTE_NONE : v;
                }
            }
        }
    }
    for (int t = 0; t < SEQ_TRACKS; t++) {
        s->track[t].accum = best.m.accum[t];
        seq_accum_clean(&s->track[t].accum);
        memset(s->track[t].acc_total, 0, sizeof(s->track[t].acc_total));
        s->track[t].hold = 0;
        s->track[t].rep_left = 0;
    }
    if (best.h.version >= VERSION_A) {              /* repeat and accumulator of each step, also straight from the sector */
        uint8_t map[A_MAPS], two[2];
        unsigned off = image10_len(best.m.mode) + EXT_SIZE + X_SIZE + Y_SIZE + z_len(best.m.mode) + W_SIZE + V_SIZE + H_SIZE + R_SIZE + q_len(best.m.mode) + n_len(best.m.mode) + A_ACCUM;
        read_image(sector_addr(slot, sc.newest), spill_addr(slot, sc.newest), off, map, A_MAPS);
        off += A_MAPS;
        for (int i = 0; i < SEQ_TRACKS * SEQ_MAX_STEPS; i++) {
            if (!((map[i >> 3] >> (i & 7)) & 1)) {
                continue;
            }
            read_image(sector_addr(slot, sc.newest), spill_addr(slot, sc.newest), off, two, 2);
            off += 2;
            seq_step_t *st = &s->track[i / SEQ_MAX_STEPS].pat.steps[i % SEQ_MAX_STEPS];
            int a = (int8_t)two[1];
            st->rep = two[0];
            st->acc = (int8_t)(a < -SEQ_ACC_MAX ? -SEQ_ACC_MAX : a > SEQ_ACC_MAX ? SEQ_ACC_MAX : a);
        }
    }
    s->opts = best.m.opts;
    for (int o = 0; o < SEQ_TRACKS; o++) {          /* the CV / gate assignment: the factory routing in projects older than version 18 */
        s->cvo[o] = best.m.outs[o];
        s->gto[o] = best.m.outs[SEQ_TRACKS + o];
        seq_out_normalise(&s->cvo[o], false);
        seq_out_normalise(&s->gto[o], true);
    }
    s->opts.clk_out = s->opts.clk_out < SEQ_CLK_OUTS ? s->opts.clk_out : 2;
    s->opts.midi_clock = s->opts.midi_clock > 2 ? 1 : s->opts.midi_clock;
    s->opts.start_stop = s->opts.start_stop ? 1 : 0;
    memcpy(name, best.p.name, PROJECT_NAME_LEN);
    name[PROJECT_NAME_LEN] = 0;
    return PERSIST_OK;
}

persist_result_t persist_delete(int slot)
{
    if (slot < 0 || slot >= PROJECT_COUNT) {
        return PERSIST_BAD_SLOT;
    }
    if (!flash_ok()) {
        return PERSIST_NO_FLASH;
    }
    slot_scan_t sc;
    scan_slot(slot, &sc, NULL, true);          /* the whole of every sector is checked first */
    if (slot_locked(&sc)) {
        return PERSIST_LOCKED;      /* not ours: nothing is erased */
    }
    if (sc.kind[0] == SEC_BLANK && sc.kind[1] == SEC_BLANK) {
        return PERSIST_NOTHING_SAVED;
    }
    /* The older sector first, so that a refused or interrupted erase leaves the newest project intact
     * rather than bringing back an old one. */
    int order[2] = {1 - (sc.newest < 0 ? 1 : sc.newest), sc.newest < 0 ? 1 : sc.newest};
    for (int i = 0; i < 2; i++) {
        int k = order[i];
        if (sc.kind[k] == SEC_BLANK) {
            continue;
        }
        if (!storage_erase(sector_addr(slot, k), SECTOR)) {
            return PERSIST_ERASE_REFUSED;
        }
        if (sc.spill[k] == SP_OURS && !storage_erase(spill_addr(slot, k), SECTOR)) {
            return PERSIST_ERASE_REFUSED;       /* the project is gone; only its spill sector is left, ours and reusable */
        }
    }
    for (int k = 0; k < 2; k++) {               /* the pattern pool's sectors, the ones that are ours */
        for (unsigned j = 0; j < PROJECT_EXT_SECTORS; j++) {
            uint32_t a = ext_addr(slot, k) + j * SECTOR;
            if (spill_kind(a, false, EXT_MAGIC) == SP_OURS && !storage_erase(a, SECTOR)) {
                return PERSIST_ERASE_REFUSED;
            }
        }
    }
    return PERSIST_OK;
}

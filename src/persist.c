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
#define VERSION         11u             /* + clock division, lane channels, stochastic ranges, song, sync options */
#define SECTOR          4096u

typedef struct __attribute__((packed)) {
    uint32_t magic, version, counter, crc;      /* crc covers the payload */
} header_t;

typedef struct __attribute__((packed)) {
    persist_settings_t set;
    seq_pattern_t pat[SEQ_TRACKS];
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
#define MAX_IMAGE     (MAX_IMAGE11 > MAX_IMAGE9 ? MAX_IMAGE11 : MAX_IMAGE9)

_Static_assert(sizeof(header_t) + MAX_IMAGE <= SECTOR, "a project must fit one sector");
_Static_assert(TRACK10_MAX >= 4 + SEQ_MAX_STEPS * 4 + MX_PACKED, "a matrix track record must fit too");

static bool full_notes(int mode) { return mode == SEQ_MODE_POLY || mode == SEQ_MODE_MULTI; }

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

/* Matrices, normalised the way they come back from the flash. */
static void normalise(blob_t *b)
{
    modes_t def;
    default_lanes(&def);
    default_matrix(&def);
    for (int t = 0; t < SEQ_TRACKS; t++) {
        if (!full_notes(b->m.mode[t])) {            /* only the first note of a step is kept */
            for (int i = 0; i < SEQ_MAX_STEPS; i++) {
                memset(&b->p.base.pat[t].steps[i].note[1], SEQ_NOTE_NONE, SEQ_POLY - 1);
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
            uint8_t max = i < 2 ? 127 : SEQ_GATE_MAX;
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
        const seq_pattern_t *p = &b->p.base.pat[t];
        out[n++] = p->length;
        out[n++] = p->dir;
        out[n++] = p->def_vel;
        out[n++] = p->def_gate;
        bool full = full_notes(b->m.mode[t]);
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            const seq_step_t *st = &p->steps[i];
            for (int k = 0; k < (full ? SEQ_POLY : 1); k++) {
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
        seq_pattern_t *p = &b->p.base.pat[t];
        p->length = in[n++];
        p->dir = in[n++];
        p->def_vel = in[n++];
        p->def_gate = in[n++];
        bool full = full_notes(b->m.mode[t]);
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            seq_step_t *st = &p->steps[i];
            memset(st->note, SEQ_NOTE_NONE, SEQ_POLY);
            for (int k = 0; k < (full ? SEQ_POLY : 1); k++) {
                st->note[k] = in[n++];
            }
            st->vel = in[n++];
            st->gate = in[n++];
            st->prob = in[n++];
        }
        if (b->m.mode[t] == SEQ_MODE_MULTI) {
            memcpy(b->m.lane_note[t], in + n, SEQ_LANES); n += SEQ_LANES;
        } else if (b->m.mode[t] == SEQ_MODE_MATRIX) {
            n += unpack_mx(in + n, b, t, VERSION);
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

uint32_t persist_crc32(const void *data, unsigned len)
{
    const uint8_t *p = data;
    uint32_t c = 0xFFFFFFFFu;
    while (len--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) {
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(c & 1));
        }
    }
    return ~c;
}

static uint32_t sector_addr(int slot, int which)
{
    return PROJECT_AREA_BASE + (uint32_t)(slot * 2 + which) * SECTOR;
}

static bool flash_ok(void)
{
    return storage_init() && storage_size() >= PROJECT_AREA_BASE + PROJECT_AREA_SIZE;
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
static sec_kind_t classify(uint32_t addr, blob_t *b, bool full)
{
    memset(b, 0, sizeof(*b));
    default_fx(&b->m);
    storage_read(addr, &b->h, sizeof(b->h));
    if (b->h.magic == MAGIC) {
        if (b->h.version == VERSION || b->h.version == VERSION_FX) {
            static uint8_t raw10[MAX_IMAGE];
            storage_read(addr + sizeof(header_t), raw10, FIXED10_SIZE);
            const uint8_t *modes = raw10 + HEAD10_SIZE;
            for (int t = 0; t < SEQ_TRACKS; t++) {
                if (modes[t] >= SEQ_MODE_COUNT) {
                    return SEC_STALE;           /* a mode byte that makes no sense */
                }
            }
            unsigned total = image10_len(modes) + (b->h.version == VERSION ? EXT_SIZE : 0);
            if (total > MAX_IMAGE) {
                return SEC_STALE;
            }
            storage_read(addr + sizeof(header_t) + FIXED10_SIZE, raw10 + FIXED10_SIZE, total - FIXED10_SIZE);
            if (b->h.crc != persist_crc32(raw10, total)) {
                return SEC_STALE;
            }
            unpack_image10(raw10, b);
            if (b->h.version == VERSION) {
                unpack_ext(raw10 + image10_len(modes), b);
            }
            b->p.name[PROJECT_NAME_LEN] = 0;
            return SEC_VALID;
        }
        if (b->h.version == VERSION_OCT || b->h.version == VERSION_MX) {
            static uint8_t raw[MAX_IMAGE];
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
typedef struct {
    sec_kind_t kind[2];
    uint32_t counter[2];
    int newest;             /* 0, 1, or -1 if neither sector is valid */
} slot_scan_t;

static void scan_slot(int slot, slot_scan_t *out, blob_t *newest_blob, bool full)
{
    static blob_t tmp;
    out->newest = -1;
    for (int k = 0; k < 2; k++) {
        out->kind[k] = classify(sector_addr(slot, k), &tmp, full);
        out->counter[k] = tmp.h.counter;
        if (out->kind[k] == SEC_VALID &&
            (out->newest < 0 || out->counter[k] - out->counter[out->newest] < 0x80000000u)) {
            out->newest = k;
            if (newest_blob) {
                *newest_blob = tmp;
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
        if (sc.kind[0] == SEC_FOREIGN || sc.kind[1] == SEC_FOREIGN) {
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
    if (slot < 0 || slot >= PROJECT_COUNT) {
        return PERSIST_BAD_SLOT;
    }
    if (!flash_ok()) {
        return PERSIST_NO_FLASH;
    }

    slot_scan_t sc;
    scan_slot(slot, &sc, NULL, true);          /* a save checks the whole sector */
    if (sc.kind[0] == SEC_FOREIGN || sc.kind[1] == SEC_FOREIGN) {
        return PERSIST_LOCKED;      /* not ours: nothing is erased, nothing is written */
    }
    int target = sc.newest < 0 ? (sc.kind[0] == SEC_BLANK ? 0 : sc.kind[1] == SEC_BLANK ? 1 : 0)
                               : 1 - sc.newest;

    static blob_t b, check;
    memset(&b, 0, sizeof(b));
    b.p.base.set = *set;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        b.p.base.pat[t] = s->track[t].pat;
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
    clean_name(b.p.name, name);
    b.h.magic = MAGIC;
    b.h.version = VERSION;
    b.h.counter = highest_counter() + 1;
    normalise(&b);
    static uint8_t image[MAX_IMAGE];
    unsigned image_len = pack_image(&b, image);
    b.h.crc = persist_crc32(image, image_len);

    uint32_t addr = sector_addr(slot, target);
    if (!storage_erase(addr, SECTOR)) {
        return PERSIST_ERASE_REFUSED;
    }
    /* Header first: if power fails halfway the checksum doesn't match, the sector reads as
     * stale (ours, reusable) and the slot's other sector still holds the previous project. */
    if (!storage_write(addr, &b.h, sizeof(b.h)) ||
        !storage_write(addr + sizeof(header_t), image, image_len)) {
        return PERSIST_WRITE_FAILED;
    }
    if (classify(addr, &check, true) != SEC_VALID || memcmp(&check, &b, sizeof(b)) != 0) {
        return PERSIST_VERIFY_FAILED;
    }
    return PERSIST_OK;
}

static uint8_t clamp8(uint8_t v, uint8_t lo, uint8_t hi) { return v < lo ? lo : v > hi ? hi : v; }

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
            if (st->note[n] > 127) {
                st->note[n] = SEQ_NOTE_NONE;
            }
        }
        st->vel = clamp8(st->vel, 1, 127);
        st->gate = clamp8(st->gate, 1, SEQ_GATE_MAX);
        st->prob = clamp8(st->prob, 0, 100);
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
    scan_slot(slot, &sc, &best, false);
    if (sc.newest < 0) {
        return PERSIST_NOTHING_SAVED;
    }
    *set = best.p.base.set;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        seq_pattern_t *p = &s->track[t].pat;
        *p = best.p.base.pat[t];
        sanitize(p);
        s->track[t].muted = best.p.base.muted[t] != 0;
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
        s->track[t].sgate_lo = best.m.stoch2[t][2] > SEQ_GATE_MAX ? SEQ_GATE_MAX : best.m.stoch2[t][2];
        s->track[t].sgate_hi = best.m.stoch2[t][3] > SEQ_GATE_MAX ? SEQ_GATE_MAX : best.m.stoch2[t][3];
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
    }
    seq_song_restart(s);
    s->opts = best.m.opts;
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
    scan_slot(slot, &sc, NULL, true);          /* the whole of both sectors is checked first */
    if (sc.kind[0] == SEC_FOREIGN || sc.kind[1] == SEC_FOREIGN) {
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
    }
    return PERSIST_OK;
}

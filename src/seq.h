/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * OXIDE sequencer engine. Pure logic, no hardware: the firmware feeds it
 * ticks and it reports notes through callbacks, so it also builds and is
 * tested on a PC (test/test_seq.c).
 *
 * Time is counted in ticks, 96 per quarter note; a step is a 16th note
 * (24 ticks). Every track has its own length (up to 64 steps), so tracks of
 * different lengths drift against each other (polymetric).
 */
#ifndef SEQ_H
#define SEQ_H

#include <stdbool.h>
#include <stdint.h>

#define SEQ_TRACKS      8
#define SEQ_MAX_STEPS   64
#define SEQ_POLY        8           /* notes per step (Poly and Multi: all 8 lanes can hit together) */
#define SEQ_POLY_V3     4           /* the notes per step that the older saved formats hold */
#define SEQ_PPQN        96
#define SEQ_STEP_TICKS  24
#define SEQ_NOTE_NONE   0xFF
/*
 * A step's gate is one byte: 1-96 are ticks (96 = 4 steps), 97-220 are a whole number of the track's steps, 5 to 128
 * (code = 92 + steps), so a note can be held up to 128 steps. SEQ_GATE_TICKS_MAX is the longest in plain ticks.
 */
#define SEQ_GATE_TICKS_MAX  96
#define SEQ_GATE_MAX        220

typedef enum { SEQ_FWD, SEQ_REV, SEQ_PINGPONG, SEQ_RANDOM, SEQ_DIR_COUNT } seq_dir_t;

/*
 * What a track's steps mean. The stored notes are never rewritten by a mode change:
 *   MONO   one note per step: the first stored one plays and shows (the rest stay hidden)
 *   POLY   up to SEQ_POLY notes per step
 *   CHORD  the first stored note is the chord's root; the notes that play come from the
 *          track's chord settings
 *   MULTI  stored values are lane numbers (see below)
 *   DOMINO two layers: steps with SEQ_DOM_TRIG set are the triggers (velocity, gate, probability... of the step);
 *          the first SEQ_DOM_NOTES notes of steps 1-32 are the note sequence, which moves on one step per trigger
 *   SAGA   each of the 64 steps is a stage that may exist or not; the existing ones play in turn, each for its own
 *          number of steps. The stage's gate is a percentage of that; its notes are the first SEQ_DOM_NOTES.
 *   DRIFT  ambient and generative: eight lanes, each a voice on its own MIDI channel, play over a slow chord
 *          progression in the scale. Nothing is written down: every note follows from a seed, so a setting
 *          always sounds the same. The settings are kept in the note slots of the pattern's first ten steps.
 */
typedef enum { SEQ_MODE_MONO, SEQ_MODE_POLY, SEQ_MODE_CHORD, SEQ_MODE_MULTI, SEQ_MODE_STOCH,
               SEQ_MODE_MATRIX, SEQ_MODE_DOMINO, SEQ_MODE_SAGA, SEQ_MODE_DRIFT, SEQ_MODE_COUNT } seq_mode_t;

/*
 * STOCH (stochastic): evolving melodies. The track is a one-note-per-step pattern like Mono, but each
 * time a step is about to play it may be re-rolled: with chance `mutate` % the step becomes a note
 * (chance `density` %) or a rest. A note is drawn from low..high, only from the scale tones, and
 * favoured by the `weights` shape. mutate 0 = a plain loop (the pattern can be edited by hand),
 * 100 = every step is new on every pass.
 */
typedef enum { SEQ_W_FLAT, SEQ_W_ROOT, SEQ_W_WALK, SEQ_W_COUNT } seq_weights_t;

/*
 * MATRIX (matriceal): polyrhythmic, generative. The track ignores its step pattern and instead runs five
 * 4x4 matrices of 16 cells (levels 0-7), each with its own length (1-16 cells, row by row) and its own
 * speed. The NOTE matrix is the clock: every time it steps, a note event happens. The others run on their
 * own clocks and are simply read at that moment, so matrices of different lengths and speeds drift against
 * each other into long polyrhythms:
 *   NOTE      a scale degree (0-7) above the track's base note, plus 0-2 whole scale octaves
 *   INTERVAL  a shift of that degree: level - 3 (-3..+4)
 *   VELOCITY  how hard
 *   GATE      how long
 *   PROB      the chance the event sounds (level 0 = never ... 7 = always)
 * Pitches are snapped to the scale and root of the whole sequencer.
 */
#define SEQ_MX            5
#define SEQ_MX_CELLS      16
#define SEQ_MX_SPEEDS     8
enum { MX_NOTE, MX_INTERVAL, MX_VELOCITY, MX_GATE, MX_PROB };

typedef struct {
    uint8_t cell[SEQ_MX][SEQ_MX_CELLS];     /* level in bits 0-2; a NOTE cell also has an octave 0-2 in bits 3-4 */
    uint8_t len[SEQ_MX];                    /* 1-16 */
    uint8_t speed[SEQ_MX];                  /* 0-7: /4 /3 /2 x1 x1.5 x2 x3 x4 of the 16th-note step */
} seq_matrix_t;

typedef struct {
    uint8_t density;            /* 0-100 */
    uint8_t low, high;          /* MIDI note range */
    uint8_t weights;            /* seq_weights_t */
    uint8_t mutate;             /* 0-100 */
} seq_stoch_t;

/*
 * MULTI (multitrack): the track is a drum machine. Each of its 8 lanes (one per pad row, lane 0 at the
 * bottom) plays its own MIDI note, set in lane_note[]. A step stores LANE NUMBERS (0-7), not pitches, in
 * the same four slots as Poly, so at most 4 lanes can hit on one step. Changing a lane's note re-pitches
 * everything already placed on it.
 */
#define SEQ_LANES 8

#define SEQ_CHORD_TYPES 13
#define SEQ_VOICINGS    4       /* root position, 1st, 2nd, 3rd inversion */
#define SEQ_SPREADS     4       /* close, open 1, open 2, wide */
#define SEQ_STRUM_MAX   24      /* ticks between chord notes */

typedef struct {
    uint8_t type, voicing, spread, strum;
} seq_chord_t;

/*
 * Arpeggiator (per track; Mono, Poly, Chord and Stoch tracks). When a step plays, its notes (the chord,
 * for a Chord track) are not sounded together: for as long as the step's gate lasts they are played one
 * after the other at the arp's rate, over `octaves` octaves. Also works on the keyboard (see seq_live_*).
 */
typedef enum { SEQ_ARP_UP, SEQ_ARP_DOWN, SEQ_ARP_UPDN, SEQ_ARP_DNUP, SEQ_ARP_RANDOM, SEQ_ARP_ORDER,
               SEQ_ARP_PATTERNS } seq_arp_pattern_t;
#define SEQ_ARP_RATES   6           /* 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/32T */
#define SEQ_ARP_MAXNOTES 32
typedef struct {
    uint8_t on;
    uint8_t pattern;            /* seq_arp_pattern_t */
    uint8_t rate;               /* 0 .. SEQ_ARP_RATES-1 */
    uint8_t octaves;            /* 1-4 */
    uint8_t gate;               /* length of each arp note, 10-100 % of the rate */
    uint8_t len;                /* how long a step's arpeggio runs: 0 = as long as the step's gate, 1-16 steps,
                                   SEQ_ARP_LEN_NEXT = until the next step that plays */
} seq_arp_t;
#define SEQ_ARP_LEN_NEXT 17

/*
 * LFO (per track), synced to the transport. It modulates one thing about the track's notes: the MIDI
 * control change `cc` sent on the track's channel (0-127 around the middle), the velocity, or the gate length.
 * `depth` is 0-100 %.
 */
typedef enum { SEQ_LFO_SINE, SEQ_LFO_TRI, SEQ_LFO_SAW_UP, SEQ_LFO_SAW_DOWN, SEQ_LFO_SQUARE, SEQ_LFO_RANDOM,
               SEQ_LFO_SHAPES } seq_lfo_shape_t;
typedef enum { SEQ_LFO_CC, SEQ_LFO_VEL, SEQ_LFO_GATE, SEQ_LFO_ARP, SEQ_LFO_STRUM, SEQ_LFO_DESTS } seq_lfo_dest_t;
/* ARP: the arpeggiator's speed (up to 2x faster / 1.5x slower). STRUM: a chord's strum, +/-12 ticks around its setting. */
#define SEQ_LFO_RATES   8           /* one cycle = 1/16, 1/8, 1/4, 1/2, 1, 2, 4, 8 bars... see seq.c */
typedef struct {
    uint8_t on, shape, rate, depth, dest, cc;
} seq_lfo_t;

/*
 * Clock division (per track): how long one step lasts. 1/16 is the normal step (24 ticks); the others
 * make a track run slower or faster than the rest, so tracks of different speeds play polyrhythms.
 */
#define SEQ_DIVS        8
#define SEQ_DIV_DEFAULT 4           /* 1/16 */

/*
 * Song (arranger): a list of sections played one after the other, looping at the end. A section lasts
 * `bars` bars (16 steps of 1/16 each). While it plays, the tracks in `mutes` (bit n = track n) are muted,
 * and if `page` is 0-3 every track plays only that page (16 steps) of its pattern, restarting it at the
 * section's start; SEQ_SONG_ALL leaves the tracks to play their whole pattern.
 */
#define SEQ_SONG_MAX    32
#define SEQ_SONG_ALL    4
#define SEQ_BAR_TICKS   (4 * 4 * SEQ_STEP_TICKS)
/* transpose: semitones added to the section's pitched notes (-12..12; not to a Multitrack's drums).
 * jump: 0 = go on to the next section, n = go to section n (1-based) when this one ends. */
typedef struct { uint8_t mutes, bars, page; int8_t transpose; uint8_t jump; uint8_t pat1; } seq_song_entry_t;
/* pat1: the pattern the section plays, 1-16, 0 = leave the pattern as it is. */
/* once: after the last section the song stops the transport instead of looping. */
typedef struct { uint8_t on, len; seq_song_entry_t e[SEQ_SONG_MAX]; uint8_t once; } seq_song_t;

/* Sync options the project carries (the engine doesn't use them; main does). */
#define SEQ_CLK_OUTS    5           /* jack clock out: 1, 2, 4, 8 or 24 pulses per quarter note */
typedef struct {
    uint8_t clk_out;            /* 0-4 */
    uint8_t midi_clock;         /* 0 off, 1 only while this unit is the master, 2 always */
    uint8_t start_stop;         /* send MIDI start/stop/continue (when the clock is sent) */
} seq_opts_t;

/*
 * CV / gate assignment, as on the original firmware: each of the 8 CV and 8 gate outputs has a source track and a mode.
 *   CV  PITCH  a = voice (0 = the lowest note, 1-4 = that note counted from the lowest), b = offset 0-48 (24 = none, in semitones),
 *              c = format: V/OCT or 1.2 V/OCT
 *   CV  VEL    the step's velocity, 0 to +5 V, held until the next note
 *   CV  ENV    an attack / decay envelope on every note: a = attack, b = decay (0-99, about 1 ms to 2 s), 0 to +5 V
 *   CV  MOD    a = source: LFO, LOCK (last step lock), LANE 1-4 of the source track; 0 to +5 V
 *   GATE GATE  a = kind: GATE (high while a note is held), V-TRIG (a short positive pulse), S-TRIG (idle high, a short low pulse),
 *              b = pulse length 1-100 ms, c = lane filter in a Multitrack (0 = every lane, 1-8 = only that lane)
 *   GATE CLOCK a = pulses per quarter note: 1, 2, 4, 8 or 24
 *   GATE ACCENT a = velocity threshold 1-127: a gate only for notes at or above it, c = lane filter
 *   GATE THRESH a = source as for CV MOD, b = threshold 0-100 %: high while the source is above it
 */
typedef struct {
    uint8_t src;                /* source track 0-7 */
    uint8_t mode, a, b, c;
} seq_out_t;
enum { SEQ_CVM_PITCH, SEQ_CVM_VEL, SEQ_CVM_ENV, SEQ_CVM_MOD, SEQ_CVM_COUNT };
enum { SEQ_GTM_GATE, SEQ_GTM_CLOCK, SEQ_GTM_ACCENT, SEQ_GTM_THRESH, SEQ_GTM_COUNT };
enum { SEQ_GK_GATE, SEQ_GK_VTRIG, SEQ_GK_STRIG, SEQ_GK_COUNT };
#define SEQ_MODSRC_COUNT    6                   /* LFO, LOCK, LANE 1-4 */
void seq_out_default(seq_out_t *o, bool gate, int mode, int src);   /* the defaults of a mode */
void seq_out_normalise(seq_out_t *o, bool gate);                    /* clamps everything into range */
bool seq_out_is_default(const seq_out_t *o, bool gate, int index);  /* the factory routing: output n follows track n, pitch / gate */
int seq_pitch_mv(int format, int note);                             /* the voltage of a note: 0 V = C2 (note 36) */
int seq_env_ms(int a);                                              /* attack or decay time of a value 0-99 */
const char *seq_cv_mode_label(int mode);
const char *seq_gate_mode_label(int mode);
const char *seq_modsrc_label(int src);

typedef struct {
    uint8_t note[SEQ_POLY];     /* MIDI notes, SEQ_NOTE_NONE = free slot */
    uint8_t vel;                /* 1-127 */
    uint8_t gate;               /* length in ticks, 1-SEQ_GATE_MAX */
    uint8_t prob;               /* chance to play, 0-100 %; above 100 a trig condition (SEQ_COND_*) */
    uint8_t rat;                /* ratchet: bits 0-1 = hits - 1 (1-4 hits in the step), bits 2-3 = velocity ramp */
    uint8_t lock;               /* parameter lock: a control change value 0-127 sent when the step plays, SEQ_LOCK_NONE = none */
    uint8_t rep;                /* repeat: bits 0-2 = hits - 1 (1-8), bits 3-5 = length - 1 (1-8 steps), bits 6-7 = velocity ramp */
    int8_t acc;                 /* accumulator: scale steps added each time the step plays, -24..24, 0 = off */
} seq_step_t;
/*
 * Repeat and accumulator (Mono, Chord and Poly tracks). A repeated step fires `hits` times spread evenly over `length` steps and
 * the track stays on it for that long. A step with an accumulator amount moves its notes along the scale every time it plays,
 * between the track's two limits.
 */
#define SEQ_REP_MAX         8
#define SEQ_REP_HITS(st)    (1 + ((st)->rep & 7))
#define SEQ_REP_LEN(st)     (1 + (((st)->rep >> 3) & 7))
#define SEQ_REP_RAMP(st)    ((st)->rep >> 6)               /* 0 flat, 1 louder, 2 softer */
#define SEQ_REP_MAKE(hits, len, ramp)  ((uint8_t)((((hits) - 1) & 7) | ((((len) - 1) & 7) << 3) | (((ramp) & 3) << 6)))
#define SEQ_ACC_MAX         24
enum { SEQ_ACC_WRAP, SEQ_ACC_CLIP, SEQ_ACC_BOUNCE, SEQ_ACC_HOLD, SEQ_ACC_MODES };
enum { SEQ_ACC_ALL, SEQ_ACC_STEPS, SEQ_ACC_REPS, SEQ_ACC_TRIGS };
typedef struct { int8_t hi, lo; uint8_t mode, trig; } seq_accum_t;      /* a track's limits (0..24, -24..0), mode and trigger */
void seq_accum_default(seq_accum_t *a);
void seq_accum_clean(seq_accum_t *a);
bool seq_rep_applies(int mode);
struct seq_bank;
bool seq_bank_uses_rep(const struct seq_bank *b);     /* a stored pattern holds a repeat or an accumulator */
#define SEQ_LOCK_NONE       0xFF

/*
 * Trig conditions, as on the Elektron boxes: a step's `prob` byte holds a percentage (0-100) or, above 100, a condition.
 *   101..135  A:B   plays on the A-th pass of every B passes through the pattern (B = 2..8, A = 1..B)
 *   136 1ST   137 !1ST   the first pass since the transport (or the pattern) started / every other pass
 *   138 LST   139 !LST   the last pass before the song section or the queued pattern ends / every other pass
 *   140 PRE   141 !PRE   the last condition evaluated on this track was true / false
 *   142 NEI   143 !NEI   the last condition evaluated on the track before this one was true / false
 *   144 FILL  145 !FILL  the Perform page's Fill pad is held / not held
 * A percentage that is rolled and a condition both count as an evaluated condition for PRE and NEI.
 */
#define SEQ_COND_BASE       101
#define SEQ_COND_RATIOS     35
#define SEQ_COND_1ST        136
#define SEQ_COND_MAX        145
int seq_cond_count(void);                       /* the choices of the PROB encoder: 22 percentages, then the conditions */
uint8_t seq_cond_value(int index);
int seq_cond_index(uint8_t prob);               /* the choice nearest to a stored value */
void seq_cond_name(uint8_t prob, char out[9]);  /* "50%", "3:4", "!PRE" ... */
#define SEQ_PC_OFF          0xFF        /* a bank or program that is not sent */
#define SEQ_RAT_HITS(st)    (1 + ((st)->rat & 3))
#define SEQ_RAT_RAMP(st)    (((st)->rat >> 2) & 3)         /* 0 flat, 1 louder, 2 softer */
#define SEQ_RAT_MAKE(hits, ramp)  ((uint8_t)((((hits) - 1) & 3) | (((ramp) & 3) << 2)))
/*
 * Micro-timing, as on the Elektron boxes: a step can start earlier or later than its grid line, in ticks of 1/384 of a whole
 * note (24 to a 16th step). It lives in the top four bits of `rat` as a code: 0 = on the grid, 1-7 = later by 1, 2, 3, 4, 6, 9,
 * 12 ticks, 8-14 = earlier by the same. A step can start up to 12 ticks early; swing and a late nudge together cannot push it
 * more than 12 ticks past its grid line (half a step).
 */
#define SEQ_NUDGE_MAX       12
uint8_t seq_rat_clean(uint8_t r);                           /* a stored ratchet byte, with a timing code that does not exist dropped */
int seq_nudge_get(const seq_step_t *st);                    /* -12..12 ticks */
void seq_nudge_set(seq_step_t *st, int ticks);              /* snaps to the nearest value of the list */
int seq_nudge_step(int ticks, int delta);                   /* the value `delta` clicks along the list */
void seq_nudge_name(int ticks, char out[9]);                /* "OFF", "+4", "-12" */

/* What copy, paste and undo move around. */
#define SEQ_PAGE_STEPS 16
#define SEQ_PAGES      (SEQ_MAX_STEPS / SEQ_PAGE_STEPS)

/* 16 steps: what page copy and paste move around. */
typedef struct {
    seq_step_t steps[SEQ_PAGE_STEPS];
} seq_page_t;

typedef struct {
    seq_step_t steps[SEQ_MAX_STEPS];
    uint8_t length;             /* 1-SEQ_MAX_STEPS */
    uint8_t dir;                /* seq_dir_t */
    uint8_t def_vel, def_gate;  /* given to the first note put on an empty step */
} seq_pattern_t;

typedef struct {
    uint8_t note, vel;
    uint16_t gate;              /* ticks */
    uint16_t remaining;         /* ticks until note-off, 0 = not sounding */
    uint8_t delay;              /* ticks until note-on (a strummed chord note), 0 = none pending */
    uint8_t ch;                 /* DRIFT: the MIDI channel + 1 it sounds on, 0 = the track's */
} seq_voice_t;

/*
 * Modulation lanes: SEQ_MODL per track, each its own looping row of up to SEQ_MOD_STEPS values (0-127) with a length and a
 * clock division of its own (so a 5-step lane can run against a 16-step sequence). A lane's values, length and division
 * belong to the pattern (seq_mdata_t); where it goes belongs to the project (seq_mroute_t): out as a control change, pitch
 * bend, channel aftertouch or program change, to a CV output, and into up to two internal parameters of its track.
 */
#define SEQ_MODL            4
#define SEQ_MOD_STEPS       128
enum { SEQ_MT_OFF, SEQ_MT_CC, SEQ_MT_BEND, SEQ_MT_AFTER, SEQ_MT_PROG, SEQ_MT_TYPES };
enum {
    SEQ_MD_OFF, SEQ_MD_VEL, SEQ_MD_GATE, SEQ_MD_PROB, SEQ_MD_TRANSPOSE, SEQ_MD_ARP_RATE, SEQ_MD_ARP_OCT, SEQ_MD_ARP_GATE,
    SEQ_MD_LFO_RATE, SEQ_MD_LFO_DEPTH, SEQ_MD_LFO_SHAPE, SEQ_MD_CHORD, SEQ_MD_COUNT
};
typedef struct { uint8_t target; int8_t amount, offset; } seq_mdest_t;    /* amount and offset: -100..100 % of the target's range */
typedef struct {
    uint8_t type;               /* SEQ_MT_* */
    uint8_t cc;                 /* control change number (type CC) */
    uint8_t min, max;           /* the lane's 0-127 values are scaled into min..max (max below min inverts) */
    uint8_t smooth;             /* glide between steps instead of stepping */
    uint8_t cv;                 /* 0 = none, 1-8 = also drive that CV output (0 to +5 V) */
    seq_mdest_t d[2];
} seq_mroute_t;
typedef struct {
    uint8_t len;                /* 1-SEQ_MOD_STEPS */
    uint8_t div;                /* clock division, 0 .. SEQ_DIVS-1 */
    uint8_t val[SEQ_MOD_STEPS];
} seq_mdata_t;

typedef struct {
    seq_pattern_t pat;
    bool muted;
    uint8_t lane_mute;          /* MULTI: bit n = lane n is silenced (not saved) */
    uint8_t lane_solo;          /* MULTI: any bit set = only those lanes sound (not saved) */
    uint8_t lane_len[SEQ_LANES];    /* MULTI: the lane loops over its own first n steps, 0 = with the track */
    int8_t lane_trim[SEQ_LANES];    /* MULTI: the lane's level, percent from 100 (SEQ_TRIM_MIN..SEQ_TRIM_MAX) */
    uint32_t lane_clock, lane_shown;    /* steps decided / sounded since the pass started: where the lanes are */
    uint8_t mode;               /* seq_mode_t */
    seq_chord_t chord;
    uint8_t lane_note[SEQ_LANES];   /* MULTI: the MIDI note of each lane */
    seq_matrix_t mx;
    uint8_t mx_base;                /* MATRIX: the track's base note; the nearest root at or below it is degree 0 */
    seq_stoch_t stoch;
    uint8_t stoch_last;             /* the last note drawn (WALK favours its neighbours) */
    uint8_t svel_lo, svel_hi;       /* STOCH: velocity range of the notes it draws (hi 0 = the main screen's VEL) */
    uint8_t sgate_lo, sgate_hi;     /* STOCH: gate range in ticks (hi 0 = the main screen's GATE) */
    uint8_t div;                    /* clock division, 0 .. SEQ_DIVS-1 */
    uint8_t lane_chan[SEQ_LANES];   /* MULTI: MIDI channel of each lane, 1-16, 0 = the track's own */
    bool restart;                   /* the song asks this track to begin its page again */
    uint8_t hum_time;               /* humanize: 0-100 % random delay (up to 8 ticks) of each step */
    uint8_t hum_vel;                /* humanize: 0-100 % random velocity (up to +/-30) */
    uint8_t swing;                  /* this track's own swing 50-75, 0 = the global swing */
    uint8_t cv_mode;                /* CV output: SEQ_CV_PITCH, SEQ_CV_LFO or SEQ_CV_LOCK */
    uint8_t lock_cc;                /* the control change number the steps' locks send */
    uint8_t bank_msb, bank_lsb, program;    /* sent once when the transport starts: SEQ_PC_OFF = not sent */
    int16_t lock_val;               /* the last lock value played, -1 = none yet */
    uint8_t rat_left;
    uint16_t rat_cnt, rat_sub;              /* ratchet in progress: hits still to play, ticks to the next, ticks between hits */
    uint8_t rat_n, rat_k, rat_ramp, rat_vel;
    uint16_t rat_gate;
    uint8_t rat_note[SEQ_POLY];
    seq_accum_t accum;
    int8_t acc_total[SEQ_MAX_STEPS];        /* where each step's accumulator is (playback only) */
    uint8_t acc_down[SEQ_MAX_STEPS / 8];    /* BOUNCE: this step is on its way back */
    uint8_t hold;                   /* steps the track still stays on a repeated step */
    uint8_t rep_left, rep_k, rep_step, rep_ramp, rep_vel, rep_count;    /* repeat chain in progress */
    uint8_t rep_note[SEQ_POLY];     /* the step's notes before accumulator, chord and transpose */
    int8_t rep_off;                 /* the accumulator offset of the step's first hit */
    uint16_t rep_cnt, rep_sub;      /* ticks to the next hit, ticks between hits */
    seq_arp_t arp;
    seq_lfo_t lfo;
    /* arpeggiator state */
    uint16_t arp_run;               /* ticks of arpeggio left, 0 = none */
    uint8_t arp_cnt;                /* ticks until the next arp note */
    uint8_t arp_n, arp_vel;
    uint8_t arp_src[SEQ_POLY];      /* the notes being arpeggiated */
    uint16_t arp_k;                 /* arp notes played since the arp (re)started */
    uint8_t live_n, live_vel;       /* notes held on the keyboard and fed to the arp */
    uint8_t live[8];
    int16_t lfo_cc;                 /* last control change value sent, -1 = none yet */
    uint8_t harm;                   /* harmonizer: 0 = off, 1-8 = lock this track's notes to the notes track harm last played */
    uint8_t hn;                     /* how many notes this track last played (what a harmonizing track follows), */
    uint8_t hnotes[SEQ_POLY];       /*   and which */
    seq_mroute_t mroute[SEQ_MODL];
    seq_mdata_t mdata[SEQ_MODL];
    bool mmuted[SEQ_MODL];          /* a lane silenced for the moment (not saved) */
    int16_t mlast[SEQ_MODL];        /* the last value sent out, -1 = none yet */
    int16_t mlive[SEQ_MODL];        /* a value set by hand (a macro knob), -1 = none; it holds until the lane moves on to the next step */
    int16_t mlive_step[SEQ_MODL];
    uint16_t mv[SEQ_MODL];          /* the lane's value now, 0-1000 */
    int8_t pos;                 /* the step decided last (up to half a step before it sounds), -1 before the first */
    int8_t ppos;                /* the step that sounded last, for the display; -1 before the first */
    uint32_t trig_e;            /* the tick the pending step starts on */
    bool back;                  /* ping-pong is going backwards */
    bool pending;               /* the step at pos still has to be triggered (swing) */
    uint8_t rp_note[SEQ_POLY], rp_n, rp_vel;    /* the notes of the last step that played: what a Perform repeat plays again */
    bool rp_fresh;                  /* a step sounded in this tick (a repeat would double it) */
    uint16_t cycle;                 /* completed passes through the pattern (mod 840), for the A:B trig conditions */
    uint8_t cstep;                  /* steps played in the current pass */
    bool looped;                    /* a pass has been completed since the start (1ST) */
    bool cond_ok;                   /* the last evaluated condition passed (PRE, NEI) */
    seq_voice_t voice[SEQ_POLY];
    uint8_t dom_next;           /* DOMINO: the note step the next trigger plays, counted from the start of the run */
    int8_t dom_shown;           /* ...and the one the last trigger played, -1 before the first */
    uint8_t out_ch;             /* set while a voice with its own channel is switched on or off (see seq_voice_t.ch) */
} seq_track_t;

#define SEQ_TRIM_MIN        (-90)
#define SEQ_TRIM_MAX        50
bool seq_lane_audible(const seq_track_t *tr, int lane);

enum { SEQ_DRIFT_DRONE, SEQ_DRIFT_PAD, SEQ_DRIFT_MELODY, SEQ_DRIFT_SPARKLE, SEQ_DRIFT_ROLES };
typedef struct { uint8_t density, length, change, bright, seed, frozen; uint16_t frozen_bar; } seq_drift_t;   /* 0-100, 10-100, 0-100, 0-4 */
enum { SEQ_DRIFT_AUTO, SEQ_DRIFT_ROOT, SEQ_DRIFT_FIFTH, SEQ_DRIFT_CHORD, SEQ_DRIFT_COLOR, SEQ_DRIFT_SCALE, SEQ_DRIFT_NOTESETS };
#define SEQ_DRIFT_RATES     18          /* 0 = as the role, else seq_drift_beats() */
typedef struct {
    uint8_t role, chan, octave, level, on;      /* chan 0-15, octave 0-4 (2 = as the role), level 0-127 % */
    /* the lane's own choices; 0 = AUTO, what the role does */
    uint8_t rate;               /* 1..SEQ_DRIFT_RATES-1: beats from one turn to the next */
    uint8_t chance;             /* 1-21: 0-100 % in fives */
    uint8_t len;                /* 1-20: 10-200 % of a turn */
    uint8_t notes;              /* which notes it picks from, SEQ_DRIFT_ROOT.. */
    uint8_t range;              /* 1-3 octaves */
    uint8_t phrase;             /* 1-16 notes before the motif comes round */
    uint8_t vary;               /* 1-11: velocity variation 0-50 in fives */
} seq_dlane_t;
int seq_drift_beats(int rate);
void seq_drift_get(const seq_pattern_t *p, seq_drift_t *g);                 /* the defaults until something is changed */
void seq_drift_lane_get(const seq_pattern_t *p, int lane, seq_dlane_t *l);
void seq_drift_set(seq_pattern_t *p, const seq_drift_t *g);
void seq_drift_lane_set(seq_pattern_t *p, int lane, const seq_dlane_t *l);
#define SEQ_DOM_TRIG        0xFE        /* in note[SEQ_DOM_SLOT]: this step is a trigger (no MIDI note is above 127) */
#define SEQ_DOM_SLOT        4
#define SEQ_DOM_NOTES       4           /* notes a note step holds */
#define SEQ_DOM_STEPS       32          /* the note sequence's longest; its length is the track's lane_len[0], 0 = this */
int seq_dom_len(const seq_track_t *tr);
bool seq_dom_trig(const seq_step_t *st);
void seq_dom_toggle_trig(seq_pattern_t *p, int step);
int seq_dom_toggle_note(seq_pattern_t *p, int step, uint8_t note);  /* 1 added, -1 removed, 0 the step is full */

/*
 * SAGA keeps what a stage needs in the note slots above its notes, as values no MIDI note has: slot 4 says that the
 * stage exists (and whether it is muted), slot 5 how many steps it lasts, slot 6 how far its notes may stray.
 */
#define SEQ_SAGA_MUTED      0xFD        /* slot 4; a playing stage has SEQ_DOM_TRIG there */
#define SEQ_SAGA_DUR_SLOT   5
#define SEQ_SAGA_RAND_SLOT  6
#define SEQ_SAGA_DUR_MAX    100
#define SEQ_SAGA_RAND_MAX   12          /* scale steps up or down */
bool seq_mark_ok(int slot, uint8_t v);              /* a note slot's value that is not a note but must be kept */
bool seq_saga_on(const seq_step_t *st);
bool seq_saga_muted(const seq_step_t *st);
int seq_saga_dur(const seq_step_t *st);             /* 1-100 */
int seq_saga_rand(const seq_step_t *st);            /* 0-12 */
void seq_saga_set_dur(seq_step_t *st, int steps);
void seq_saga_set_rand(seq_step_t *st, int range);
void seq_saga_add(seq_pattern_t *p, int stage);     /* keeps any notes the step already has */
void seq_saga_delete(seq_pattern_t *p, int stage);
void seq_saga_mute(seq_pattern_t *p, int stage);    /* toggles */
int seq_saga_total(const seq_pattern_t *p);         /* the length of one pass, in steps */
/* The step a lane with its own length is on, or -1 if it goes with the track (or nothing has played yet). */
int seq_lane_pos(const seq_track_t *tr, int lane);

typedef struct {
    void (*note_on)(void *ctx, int track, uint8_t note, uint8_t vel);
    void (*note_off)(void *ctx, int track, uint8_t note);
    void *ctx;
    void (*cc)(void *ctx, int track, uint8_t cc, uint8_t value);    /* may be NULL */
    /* kind 0: pitch bend (d1 = low 7 bits, d2 = high 7 bits), 1: channel aftertouch (d1), 2: program change (d1). May be NULL. */
    void (*msg)(void *ctx, int track, uint8_t kind, uint8_t d1, uint8_t d2);
} seq_io_t;

/*
 * Patterns. A project has up to SEQ_PATTERNS patterns, each one the steps (and matrices) of all 8 tracks. The one being played and
 * edited lives in the tracks as always; the others are kept packed in a pool (one pattern is 100 bytes if empty and about 1-5 KB
 * if full), which is what the project saves after its main image. The pool is owned by the caller (it sits in CCM RAM on the
 * unit); with no pool there is just the one pattern.
 */
#define SEQ_PATTERNS        16
#define SEQ_BANK_POOL       36000u
#define SEQ_BANK_STREAM_MAX (SEQ_PATTERNS * 4u + SEQ_BANK_POOL + SEQ_MOD_TAIL_MAX)   /* table, pool, and the live pattern's lanes */
typedef struct seq_bank {
    uint16_t off[SEQ_PATTERNS], len[SEQ_PATTERNS];     /* where each stored pattern is in data[]; len 0 = nothing stored (empty) */
    uint16_t used;
    uint8_t data[SEQ_BANK_POOL];
} seq_bank_t;

/*
 * Performance layer (the Perform page): playback offsets that never touch the steps and are not saved.
 * mute/solo: bit n = track n, apart from the Mute buttons and the song. retrig: ticks between repeats of the
 * track's last notes while a pad is held, 0 = off. fx: SEQ_PF_* bits. The m_* values are the four macro
 * knobs (neutral: 0, 100, 100, 0). queued: a pattern that starts at the next bar, -1 = none.
 */
#define SEQ_PF_HALF     1       /* all tracks at half speed */
#define SEQ_PF_DOUBLE   2       /* all tracks at double speed */
#define SEQ_PF_REVERSE  4       /* forward tracks play backwards and the other way round */
#define SEQ_PF_ALL      8       /* ignore step probability: every step plays */
#define SEQ_PF_ACCENT   16      /* louder: velocities x1.5 */
#define SEQ_PF_FADE     32      /* softer: velocities x0.5 */
#define SEQ_PF_SCATTER  64      /* each note event lands an octave up or down, or stays, at random */
#define SEQ_PF_KILL     128     /* every track is silent */
#define SEQ_PF2_SWING   1       /* fx2: extra shuffle on every track */
#define SEQ_PF2_FILL    4       /* fx2: the Fill pad is held (the FILL trig conditions) */
#define SEQ_PF2_TAPE    2       /* fx2: tape stop (the tempo slows to a halt; the clock lives in main.c) */
typedef struct {
    uint8_t mute, solo;
    uint8_t retrig[SEQ_TRACKS];
    uint8_t fx, fx2;
    uint8_t cyc[SEQ_TRACKS];    /* play/stop cycle per track: 0 = off, else a ratio 1-5 (seq_cycle_ratio) */
    uint8_t rnd[SEQ_TRACKS];    /* random play per track: 0 = off, else amount 1-4 = 25/50/75/100 % of the notes */
    uint8_t rnd_w;              /* random play weights: seq_weights_t (FLAT, ROOT, WALK) */
    uint8_t rnd_range;          /* random play range: 0 = the pattern's own, 1 = +/- an octave around it, 2 = the track's stochastic range */
    uint8_t cyc_unit;           /* length of one play/stop unit: 0-7: 1/2 step ... 4 bars (seq_cycle_unit_ticks) */
    uint32_t cyc_start[SEQ_TRACKS];     /* tick the cycle starts (the next unit boundary after it was switched on) */
    uint8_t latch;              /* 1 = the pads of this page stay on after release (only the page's UI reads it) */
    int8_t transpose;           /* semitones from the pads */
    int8_t m_transpose;         /* macro 1: -12..12 semitones */
    uint8_t m_gate;             /* macro 2: gate length 25-200 % */
    uint8_t m_dens;             /* macro 3: share of the notes that play, 0-100 % */
    uint8_t m_hum;              /* macro 4: extra humanize 0-100 % */
    int8_t queued;
} seq_perf_t;

typedef struct {
    seq_track_t track[SEQ_TRACKS];
    seq_io_t io;
    seq_bank_t *bank;           /* the stored patterns, NULL = a single pattern */
    uint8_t pattern;            /* the pattern in the tracks, 0 .. SEQ_PATTERNS-1 */
    uint8_t pattern_gen;        /* counts pattern switches, so the caller can tell the song changed it (undo is then stale) */
    uint8_t phase;              /* tick inside the step, 0 .. SEQ_STEP_TICKS-1 */
    uint32_t slot;              /* steps since start; odd ones are swung */
    uint8_t swing;              /* 50 (straight) .. 75 % */
    uint32_t rng;
    uint16_t scale_mask;        /* the scale as pitch classes (bit n = n semitones above C): set by the caller */
    uint8_t scale_root;         /* 0-11 */
    seq_song_t song;
    int8_t song_pos;            /* the section playing, -1 before the first */
    uint8_t song_left;          /* bars of it still to come */
    bool song_end;              /* a song set to play once has reached its end: the caller stops the transport */
    seq_opts_t opts;
    seq_out_t cvo[SEQ_TRACKS], gto[SEQ_TRACKS];     /* what each CV and gate output carries (the CV/Gate assignment page) */
    seq_perf_t perf;
} seq_t;

int seq_modsrc_value(const seq_t *s, int t, int src);               /* 0-1000: the LFO, the last lock or a lane of track t */

void seq_perf_reset(seq_t *s);                      /* neutral: nothing muted, no fx, macros centred, nothing queued */
bool seq_perf_muted(const seq_t *s, int t);         /* silent because of the performance mutes or solo */
bool seq_perf_neutral(const seq_t *s);
#define SEQ_CYC_RATIOS 5
#define SEQ_CYC_UNITS  8                            /* 1/2 step, 1 step, 2 steps, 1 beat, 2 beats, 1 bar, 2 bars, 4 bars */
#define SEQ_CYC_UNIT_DEFAULT 5                      /* 1 bar */
void seq_cycle_ratio(int r, int *play, int *stop);  /* ratio 1-5: 1:1, 2:1, 3:1, 1:2, 1:3 */
int seq_cycle_unit_ticks(int unit);                 /* 12 ... 1536 */
void seq_cycle_set(seq_t *s, int t, int ratio);     /* ratio 0 = off; else it plays first, from the next unit boundary */

void seq_mod_data_default(seq_mdata_t *d);
void seq_mod_route_default(seq_mroute_t *r, int lane);
#define SEQ_MOD_TAIL_MAX    (SEQ_TRACKS * (1u + SEQ_MODL * (2u + SEQ_MOD_STEPS)))
unsigned seq_mod_pack(const seq_t *s, uint8_t *out);        /* the lanes of the live pattern (0 bytes when all are blank), for saving */
bool seq_mod_unpack(seq_t *s, const uint8_t *in, unsigned len);     /* len 0 = all blank; false (and all blank) when the data is bad */
int seq_mod_value(const seq_t *s, int t, int lane);         /* the lane's value now, 0-1000 (a macro's value while it holds) */
int seq_mod_pos(const seq_t *s, int t, int lane);           /* the step it is on */
int seq_mod_cv(const seq_t *s, int out);                    /* what CV output out (0-7) carries, 0-1000, or -1 when no lane drives it */
void seq_mod_live(seq_t *s, int t, int lane, int value);    /* set the lane by hand (0-127) until it reaches its next step */
const char *seq_mod_type_name(int type);
const char *seq_mod_target_name(int target);
void seq_bank_clear(seq_bank_t *b);
bool seq_pattern_select(seq_t *s, int n);                   /* false: no pool, or the pool is full (nothing changes) */
bool seq_pattern_copy(seq_t *s, int from, int to);          /* false: the pool is full */
bool seq_pattern_wipe(seq_t *s, int n);                     /* make the pattern empty (the live one keeps each track's length and direction) */
bool seq_pattern_used(const seq_t *s, int n);               /* holds any notes or locks */
unsigned seq_pattern_pack(const seq_t *s, uint8_t *out);    /* the live pattern, packed (at most SEQ_PAT_MAX bytes) */
bool seq_pattern_unpack(seq_t *s, const uint8_t *in, unsigned len);
#define SEQ_PAT_MAX         (SEQ_TRACKS * (14u + SEQ_MAX_STEPS * 15u + 90u + 1u + SEQ_MODL * (2u + SEQ_MOD_STEPS)))
/* A pool read back from the flash must hold together before it is used. */
bool seq_bank_valid(const seq_bank_t *b);

/* Re-roll one step / the whole track from the track's stochastic settings. */
void seq_stoch_roll_step(seq_t *s, int t, int step);
void seq_stoch_fill(seq_t *s, int t);

/* The Random button on a step track. */
typedef struct {
    int8_t density;             /* chance of a step getting notes, 0-100 %; SEQ_RND_AUTO = 35-64 %, drawn per roll */
    uint8_t max_notes;          /* 1..SEQ_POLY: each filled step gets 1..this many different notes of the pool */
    uint8_t vel_lo, vel_hi;     /* velocity range, 1-127 */
} seq_rnd_t;
#define SEQ_RND_AUTO (-1)
/* Rewrites every step within the length with notes drawn from pool[0..n-1] (values above 127 are never placed). */
void seq_random_fill(seq_t *s, seq_pattern_t *p, const seq_rnd_t *r, const uint8_t *pool, int n);

/* A cell value made valid: levels 0-7, and only the NOTE matrix may carry an octave (0-2, bits 3-4)
 * and a ratchet code (0-7, bits 5-7: OFF 2X 3X 4X 2X+ 4X+ 2X- 4X-). A PROB cell is a level 0-7 (a percentage), or a
 * trig condition code (SEQ_COND_BASE..SEQ_COND_MAX: 1:2, 1ST, PRE, NEI ...) which the percentage levels cannot reach. */
static inline uint8_t seq_mx_clean(int which, uint8_t v)
{
    if (which == MX_PROB && v >= SEQ_COND_BASE) {
        return v > SEQ_COND_MAX ? 7 : v;
    }
    uint8_t oct = (uint8_t)((v >> 3) & 3);
    return (uint8_t)((v & 7) | (which == MX_NOTE ? (oct > 2 ? 2 : oct) << 3 | (v & 0xE0) : 0));
}
/* The choices of a PROB cell: the 8 percentages, then every trig condition. */
int seq_mx_prob_count(void);
uint8_t seq_mx_prob_value(int index);           /* a cell value */
int seq_mx_prob_index(uint8_t cell);
void seq_mx_prob_name(uint8_t cell, char out[9]);
#define SEQ_MX_RAT(cell)    (((cell) >> 5) & 7)
#define SEQ_MX_RAT_CODES    8
const char *seq_mx_rat_name(int code);

void seq_matrix_default(seq_matrix_t *m);
const char *seq_mx_speed_name(int speed);
int seq_mx_period(int speed);                       /* ticks between steps */
int seq_mx_index(const seq_t *s, int t, int which); /* the cell a matrix is on now */
int seq_mx_root_note(const seq_t *s, int t);        /* degree 0 of the NOTE matrix */
void seq_mx_randomize(seq_t *s, int t, int which);

/* CV output modes of a track: its pitch (the default), its LFO, or the steps' lock values. The last two
 * are 0-1000 (permille of the range 0 to +5 V) from seq_cv_mod(). */
enum { SEQ_CV_PITCH, SEQ_CV_LFO, SEQ_CV_LOCK, SEQ_CV_MODES };
int seq_cv_mod(const seq_t *s, int t);
const char *seq_cv_mode_name(int mode);
const char *seq_ratchet_name(const seq_step_t *st, char out[8]);

/* Clock division and song helpers. */
int seq_div_period(int div);                        /* ticks per step */
int seq_gate_ticks(uint8_t gate, int period);       /* a step's gate code in ticks, `period` = the track's ticks per step */
uint8_t seq_gate_from_ticks(int ticks, int period); /* the nearest gate code (a recorded note) */
uint8_t seq_gate_step(uint8_t gate, int d, bool fast);  /* turn the gate by d clicks; fast: 8 at a time */
void seq_gate_text(uint8_t gate, char out[9]);      /* "18" (ticks) or "12ST" (steps) */
const char *seq_div_name(int div);
void seq_song_default(seq_song_t *s);
void seq_song_restart(seq_t *s);                    /* begin at the first section on the next bar */
int seq_step_put(seq_pattern_t *p, int mode, int step, uint8_t note);   /* record: add/replace, never remove. +1 put, 0 nothing */

/* Arpeggiator and LFO helpers. */
void seq_arp_default(seq_arp_t *a);
void seq_lfo_default(seq_lfo_t *l);
bool seq_arp_applies(const seq_track_t *tr);        /* the arp is on and this mode can use it */
const char *seq_arp_pattern_name(int pattern);
const char *seq_arp_rate_name(int rate);
const char *seq_lfo_shape_name(int shape);
const char *seq_lfo_rate_name(int rate);
const char *seq_lfo_dest_name(int dest);
int seq_lfo_value(const seq_t *s, int t);           /* -1000 .. 1000 now, depth applied */

/* Notes played on the keyboard go through the arp: add while a pad is down, remove when it ends. */
void seq_live_add(seq_t *s, int t, uint8_t note, uint8_t vel);
void seq_live_remove(seq_t *s, int t, uint8_t note);
void seq_live_clear(seq_t *s, int t);

int seq_drift_root(const seq_t *s, const seq_pattern_t *p);    /* the pitch class of the chord now */
void seq_init(seq_t *s, seq_io_t io);
void seq_pattern_clear(seq_pattern_t *p);

/* Back to the first step, all notes off. */
void seq_reset(seq_t *s);
void seq_release_track(seq_t *s, int track);    /* all notes of a track off */
void seq_release_all(seq_t *s);

/* Advance one tick: sends the note-offs and note-ons that are due. */
void seq_tick(seq_t *s);

uint32_t seq_random(seq_t *s);

/*
 * Fill a run of steps with one note: every step from a to b (inclusive, either
 * order). If the note is already on both end steps, remove it from the whole
 * run instead. Existing steps keep their velocity and gate; new ones get the
 * defaults. A step that already holds SEQ_POLY other notes is skipped.
 * Returns how many steps changed; *removed says which way it went.
 */
int seq_range_fill(seq_pattern_t *p, int a, int b, uint8_t note, bool *removed);

/*
 * Move every note of the track (all 64 steps, chords included) by `semitones`.
 * If any note would leave 0-127, nothing changes and it returns false, so a
 * transpose never clips and can always be undone exactly.
 */
bool seq_pattern_transpose(seq_pattern_t *p, int semitones);

/* Same for the 16 steps of one page only. */
bool seq_page_transpose(seq_pattern_t *p, int page, int semitones);

/* Pages are 16 steps, 0-3. Paste never changes the track length. */
void seq_page_copy(const seq_pattern_t *p, int page, seq_page_t *out);
void seq_page_paste(seq_pattern_t *p, int page, const seq_page_t *in);
bool seq_page_has_notes(const seq_pattern_t *p, int page);
/*
 * Copy a page onto the next one, and lengthen the track to include it.
 * False (nothing changed) on the last page.
 */
bool seq_page_duplicate(seq_pattern_t *p, int page);

bool seq_step_empty(const seq_step_t *st);
/* MULTI: writes one lane from a rhythm of `n` cells (repeated across the length); the other lanes stay. */
void seq_lane_rhythm(seq_pattern_t *p, int lane, const bool *hits, int n);

/* The notes of a step that count in this mode (stored notes, not chord-expanded). Returns how many. */
int seq_step_notes(const seq_step_t *st, int mode, uint8_t out[SEQ_POLY]);

/* A chord from its root: ascending, at most SEQ_POLY notes, none above 127. Returns how many. */
int seq_chord_notes(uint8_t root, const seq_chord_t *c, uint8_t out[SEQ_POLY]);
const char *seq_chord_name(int type);

/* Mode-aware editing. Poly adds or removes a note; mono and chord put exactly this note on the step
 * (replacing what was there) or clear the step if it already is that note. +1 added, -1 removed, 0 refused. */
int seq_step_toggle_mode(seq_pattern_t *p, int mode, int step, uint8_t note);
int seq_range_fill_mode(seq_pattern_t *p, int mode, int a, int b, uint8_t note, bool *removed);
int seq_step_find(const seq_step_t *st, uint8_t note);      /* slot or -1 */
/* Put the note on the step or take it off. +1 added, -1 removed, 0 step full. */
int seq_step_toggle(seq_pattern_t *p, int step, uint8_t note);

#endif

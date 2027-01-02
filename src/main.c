/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * OXIDE: a 8-track polyphonic step sequencer for the OXI ONE (MK1).
 * See README.md for the controls. Nothing is saved: patterns live in RAM
 * only, so this firmware never touches the external flash (your projects
 * from the official firmware stay intact).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "clock.h"
#include "controls.h"
#include "cv.h"
#include "debug.h"
#include "display.h"
#include "euclid.h"
#include "gfx.h"
#include "leds.h"
#include "midi.h"
#include "mext.h"
#include "monome_usb.h"
#include "persist.h"
#include "backup.h"
#include "ble.h"
#include "scales.h"
#include "undo.h"
#include "storage.h"
#include "seq.h"
#include "system.h"
#include "ui.h"

/* ------------------------------------------------------------------ state */

typedef enum { CLK_INT, CLK_MIDI, CLK_JACK4, CLK_JACK24, CLK_COUNT } clock_src_t;
static const char *const clock_names[CLK_COUNT] = {"INT", "MIDI", "JACK4", "JACK24"};
static const char *const dir_names[SEQ_DIR_COUNT] = {"FWD", "REV", "PING", "RAND"};

static seq_t seq;
static int cur;                     /* selected track */
static int page;                    /* visible 16 steps */
static int base_deg = 14;           /* scale degree of the bottom pad row (14 = C3 in a 7-note scale) */
static int scale_i, root;
static int bpm = 120;
static clock_src_t src = CLK_INT;
static bool running;

/* Config menu settings: saved with Save, applied by apply_config(). */
static uint8_t chan[SEQ_TRACKS] = {0, 1, 2, 3, 4, 5, 6, 7};     /* MIDI channel per track */
#define COLOR_COUNT 12
static const uint8_t color_palette[COLOR_COUNT][3] = {
    {76, 4, 4}, {76, 34, 0}, {66, 66, 0}, {30, 76, 0}, {0, 70, 12}, {0, 66, 40},
    {0, 66, 66}, {10, 30, 76}, {36, 12, 76}, {70, 0, 56}, {76, 16, 40}, {60, 60, 60},
};
static const char *const color_names[COLOR_COUNT] = {"RED", "ORANGE", "YELLOW", "LIME", "GREEN", "TEAL",
                                                      "CYAN", "BLUE", "VIOLET", "MAGENTA", "PINK", "WHITE"};
static uint8_t track_color[SEQ_TRACKS][3];                 /* what the pads use: the track's own colour or the chosen one */
static uint8_t tcol[SEQ_TRACKS];
static void apply_track_colors(void);                                  /* LED colour per track: 0 = the track's own, 1-12 = the palette */
static bool gate10;                                             /* gate level: 5 V or 10 V */
static uint8_t pad_led_pct = 100, btn_led = 1, screen_level = 16;
static bool menu_open;
static int menu_sel;

typedef enum { CONFIRM_NONE, CONFIRM_CLEAR, CONFIRM_LOAD, CONFIRM_GATE10, CONFIRM_DUPLICATE, CONFIRM_OVERWRITE,
               CONFIRM_DELETE } confirm_t;
static confirm_t confirm;

static int popup_enc = -1;          /* encoder just turned: its value is shown large for a moment */
static uint32_t popup_until;

static seq_pattern_t clip_buf;
static undo_t history;              /* 10 levels of undo and redo */
static seq_page_t page_clip;
static bool page_clip_valid;
static bool clip_valid;
static seq_step_t step_clip;           /* one step with all its settings: hold a step + Copy / Paste */
static bool step_clip_valid;
static int step_clip_note = -1;       /* the copied note that lands on the row you paste at (-1: an empty step) */
static bool copy_down, paste_down;    /* Copy / Paste held: a step tapped now takes the action instead of the track */
static bool paste_used;

/* Euclidean mode (Shift+Random): the encoders set hits, steps and rotation of the
 * selected track, and every change rewrites its notes. In a Multi track they work on one lane. */
typedef struct { uint8_t hits, steps; int8_t rot; uint8_t note; } euclid_state_t;
static euclid_state_t eu[SEQ_TRACKS];
static bool euclid_mode;
static euclid_state_t eul[SEQ_TRACKS][SEQ_LANES];    /* Multi: one rhythm per lane */
static uint8_t eu_lane[SEQ_TRACKS];                  /* the lane the encoders work on */
static bool eu_undo_taken;                           /* one undo level per lane edited */

/* The pad being held: encoders edit its step, releasing it toggles its note. */
/* Right, while a step with notes is held, turns the encoders to its repeat page, then its accumulator page (`page`);
 * `paged` keeps the release from toggling the note and `changed` marks the gesture's undo level as taken. */
static struct { bool valid, edited; int x, y; uint8_t page; bool paged, changed; } held;
enum { HELD_MAIN, HELD_REPEAT, HELD_ACCUM, HELD_PAGES, HELD_STAGE };     /* HELD_STAGE: Saga's second page */
static int8_t audition[PADS_COLUMNS * PADS_ROWS];   /* note playing from a pad press, or -1 */

/*
 * Keyboard (the Keyboard button): the pads play live instead of editing steps. Shift+Keyboard toggles
 * Preview, which makes a pad press in the step view sound. Shift+Arp is Hold: keyboard notes stay on
 * after the pad is let go. In a Chord track the next chord replaces the latched one; otherwise tapping
 * a latched pad again turns it off.
 */
typedef struct { uint8_t n; uint8_t note[SEQ_POLY]; uint8_t track; bool down, latched, arp; } kbd_pad_t;
static kbd_pad_t kbd[PADS_ROWS][PADS_COLUMNS];
static bool kbd_view, preview = true, hold_on;
static bool pat_open;                           /* the pattern page: the bottom pad row is the 16 patterns */
static bool mod_open;                           /* the modulation page (Step/Chord button): 4 lanes of the selected track */
static bool asg_open;                           /* the CV / gate assignment page (Config > CV/GATE) */
static bool grid_open;                          /* the Grid page (Config > GRID): the pads and encoders as a MIDI grid controller */
static uint8_t grid_led[PADS_ROWS][PADS_COLUMNS];   /* what the host lit: bits 4-6 hue, bits 0-3 level (0 = off) */
static uint32_t grid_rx, grid_tx;
static bool grid_serial;                        /* the Grid page speaks the monome serial protocol over a USB serial port, not MIDI */
static mext_t grid_mext;
#define GRID_CH 15                              /* MIDI channel 16 */
static void grid_in(const uint8_t *data);
static uint8_t asg_sel;                         /* its selected output: 0-7 = CV 1-8, 8-15 = gate 1-8 */
typedef struct { seq_out_t cv[SEQ_TRACKS], gt[SEQ_TRACKS]; } asg_snap_t;
static asg_snap_t asg_undo[10], asg_redo[10];   /* the page's own undo / redo: 10 levels each way, of the whole assignment */
static int asg_un, asg_rn;
static bool perf_open;                          /* the Perform page (Shift + Mod): mutes, pattern launch, repeats, fx, macros */
static uint8_t perf_rate = 1;                   /* the repeat pads' rate: 0 = 1/8, 1 = 1/16, 2 = 1/32 */
static int mod_lane, mod_sel, mod_page;         /* the lane being edited, its parameter row, the 16 steps on the pads */
static int pat_clip = -1;                       /* the pattern Copy picked, for Paste */
static int pat_arm_n = -1, pat_arm_act;         /* a copy or empty waiting for its second tap */
static uint32_t pat_arm_until;
static uint8_t pat_gen_seen;
static seq_bank_t pattern_bank __attribute__((section(".ccmram")));     /* the other patterns, in CCM RAM */
static int mx_held = -1;                        /* the NOTE cell (column) being held on a Matrix track, or -1 */
static bool mx_held_edited;
static int mx_held_track;
enum { KL_SCALE, KL_CHROM, KL_PIANO, KL_SCALE_OCT, KL_COUNT };     /* the layouts of the keyboard view */
static uint8_t kbd_layout = KL_SCALE;

/* Arp and LFO buttons: a tap switches the effect on or off for the selected track; while one is held the
 * four encoders edit its settings (and then letting go changes nothing). */
static bool arp_down, arp_turned, lfo_down, lfo_turned;
/* Division works the same way: held, Enc1 edits the selected track's clock division; with Shift, the encoders edit the sync settings. */
static bool div_down, div_turned, clk_down, clk_turned;
/* Random too: a tap rolls; held, the encoders set what the roll draws (all tracks, not saved). */
static bool rnd_down, rnd_turned;
static seq_rnd_t rnd_set = {SEQ_RND_AUTO, 1, 70, 127};

/* Record (the Rec button): notes played on the pads in Keyboard view, or on a MIDI keyboard, go into the steps. */
static bool rec_armed;
/* Count-in for recording: with Rec armed, Play first counts `countin_bars` bars (a click on the screen and, if CLICK is on, on MIDI
 * channel 10) before the sequencer starts; arming Rec while it runs holds the recording back the same way. Packed into the
 * spare bits of the saved button-LED setting (bits 3-4 = count-in, bit 5 = click). */
static const uint8_t countin_bars[4] = {0, 1, 2, 4};
static uint8_t countin_set;                     /* 0 OFF, 1 = 1 bar, 2 = 2 bars, 3 = 4 bars */
static bool click_on;
#define BLE_BAUD 115200u                        /* the serial speed of the open Bluetooth firmware (examples/ble_midi in the SDK) */
static bool ble_on;
static uint8_t click_note = 37;                 /* the metronome note on channel 10 (saved in the spare bits of the gate-level byte); the bar's first beat is louder */
static uint32_t click_audition_off_ms;          /* when the note played by changing CLICK NOTE ends (0 = none) */
static uint32_t countin_left, countin_len;      /* ticks of the count-in still to run, and its whole length */
static uint32_t rec_hold_until, rec_hold_from;  /* armed while running: no recording before this tick (0 = none); the bar the clicks count from */
static bool countin_from_start;
static void kbd_release_all(void);
static void rec_midi(const uint8_t *d);
static bool matrix_track(void);

/* Arranger editor (the Arranger button): the song's sections as a list. */
static bool arr_open;
static int arr_sel;         /* 0 = song on/off, 1..len = a section, len+1 = "add" */

/* ------------------------------------------------------------ MIDI and CV */

/* While a key from a MIDI keyboard is played, what it sends is kept off the port it came in on. */
static enum { ECHO_ALL, ECHO_NOT_USB, ECHO_NOT_BLE } midi_echo;
static bool backup_on;          /* Config > BACKUP: the computer may read and restore projects (off at every start) */

/* Every message goes out on the TRS jack, over USB and over Bluetooth (when it is on). */
static void midi_out(const uint8_t *msg, size_t n)
{
    midi_write(MIDI_TRS_OUT, msg, n);
    if (midi_echo != ECHO_NOT_USB) {
        midi_write(MIDI_USB, msg, n);
    }
    if (midi_echo != ECHO_NOT_BLE) {
        ble_write(msg, n);
    }
}

static void midi_send3(uint8_t status, uint8_t a, uint8_t b)
{
    const uint8_t msg[3] = {status, a, b};
    midi_out(msg, 3);
}

static void midi_send2(uint8_t status, uint8_t a)
{
    const uint8_t msg[2] = {status, a};
    midi_out(msg, 2);
}

static void midi_send1(uint8_t status)
{
    midi_out(&status, 1);
}

/*
 * Outputs. MIDI: notes on the track's channel (the lane's in a Multitrack). CV n and gate n: what the CV/Gate assignment says
 * (seq.cvo[n], seq.gto[n]): by default the pitch of the lowest held note of track n, 1 V/oct, 0 V = C2, and a gate that is
 * high while a note is held. All 8 CV outputs and 8 gates are used.
 */
typedef struct {
    uint8_t notes[8];                   /* what a track holds now */
    uint8_t count;
    uint8_t last;                       /* the last note it started, for a pitch output that has nothing held */
} voice_out_t;
static voice_out_t vout[SEQ_TRACKS];

typedef struct {                        /* one CV output */
    int32_t last_mv;                    /* what the DAC holds (INT32_MIN = unknown) */
    bool env_on;
    uint32_t env_t0_us, env_upd_us;
} cv_state_t;
static cv_state_t cvs[SEQ_TRACKS];
static bool cv_lane[SEQ_TRACKS];        /* this output is driven by a modulation lane */

typedef struct {                        /* one gate output */
    uint8_t notes[8];                   /* the notes that opened it (a gate that is held) */
    uint8_t count;
    bool gate, pending, pulse, thr;
    uint32_t at_us, fell_us, off_us;
} gate_state_t;
static gate_state_t gout[SEQ_TRACKS];

static void cv_write(int o, int32_t mv)
{
    if (mv != cvs[o].last_mv) {
        cvs[o].last_mv = mv;
        cv_set_mv(o, mv);
    }
}

/* What a CV output really does: a pitch output on a track whose CV MODE says LFO or LOCK follows that instead (the older setting). */
static uint8_t cv_eff_mode(int o, uint8_t *src_a)
{
    const seq_out_t *c = &seq.cvo[o];
    *src_a = c->a;
    if (c->mode == SEQ_CVM_PITCH && seq.track[c->src].cv_mode != SEQ_CV_PITCH) {
        *src_a = seq.track[c->src].cv_mode == SEQ_CV_LFO ? 0 : 1;
        return SEQ_CVM_MOD;
    }
    return c->mode;
}

static void cv_pitch(int o)
{
    const seq_out_t *c = &seq.cvo[o];
    const voice_out_t *v = &vout[c->src];
    int note;
    if (v->count > 0) {
        uint8_t srt[8];
        memcpy(srt, v->notes, v->count);
        for (int i = 1; i < v->count; i++) {                    /* a few notes: insertion sort */
            for (int k = i; k > 0 && srt[k - 1] > srt[k]; k--) {
                uint8_t x = srt[k]; srt[k] = srt[k - 1]; srt[k - 1] = x;
            }
        }
        note = srt[c->a == 0 ? 0 : (c->a - 1 < v->count ? c->a - 1 : v->count - 1)];
    } else {
        note = v->last ? v->last : 36;           /* nothing played yet: 0 V */
    }
    cv_write(o, seq_pitch_mv(c->c, note + (int)c->b - 24));
}

/* A note has started on track t: the pitch, velocity and envelope outputs that follow it. */
static void cv_note_on(int t, uint8_t vel)
{
    for (int o = 0; o < SEQ_TRACKS; o++) {
        uint8_t a;
        if (seq.cvo[o].src != t || cv_lane[o]) {
            continue;
        }
        switch (cv_eff_mode(o, &a)) {
        case SEQ_CVM_PITCH:
            cv_pitch(o);
            break;
        case SEQ_CVM_VEL:
            cv_write(o, (int32_t)vel * 5000 / 127);
            break;
        case SEQ_CVM_ENV:
            cvs[o].env_on = true;
            cvs[o].env_t0_us = system_micros();
            break;
        default:
            break;
        }
    }
}

/* Puts every CV output on what its assignment says now (after a project loads or the assignment changes). */
static void cv_refresh_all(void)
{
    for (int o = 0; o < SEQ_TRACKS; o++) {
        uint8_t a;
        cvs[o].last_mv = INT32_MIN;
        cvs[o].env_on = false;
        switch (cv_eff_mode(o, &a)) {
        case SEQ_CVM_PITCH: cv_pitch(o); break;
        case SEQ_CVM_VEL:
        case SEQ_CVM_ENV:   cv_write(o, 0); break;
        default: break;                                         /* MOD: the service below sets it */
        }
    }
}

/* Outputs that carry a modulation or an envelope; they only change when the value does. */
static void cv_mod_service(void)
{
    uint32_t now = system_micros();
    for (int o = 0; o < SEQ_TRACKS; o++) {
        int lane = seq_mod_cv(&seq, o);
        if (lane >= 0) {                /* a modulation lane is routed here: 0 to +5 V */
            cv_lane[o] = true;
            cv_write(o, lane * 5);
            continue;
        }
        if (cv_lane[o]) {               /* the lane let go of it: back to what the assignment says */
            cv_lane[o] = false;
            cvs[o].last_mv = INT32_MIN;
            if (seq.cvo[o].mode == SEQ_CVM_PITCH) {
                cv_pitch(o);
            }
        }
        uint8_t a;
        uint8_t mode = cv_eff_mode(o, &a);
        if (mode == SEQ_CVM_MOD) {
            cv_write(o, seq_modsrc_value(&seq, seq.cvo[o].src, a) * 5);
        } else if (mode == SEQ_CVM_ENV && cvs[o].env_on && (int32_t)(now - cvs[o].env_upd_us) >= 1000) {
            cvs[o].env_upd_us = now;
            uint32_t dt = now - cvs[o].env_t0_us;
            uint32_t atk = (uint32_t)seq_env_ms(seq.cvo[o].a) * 1000u, dec = (uint32_t)seq_env_ms(seq.cvo[o].b) * 1000u;
            if (dt < atk) {
                cv_write(o, (int32_t)((uint64_t)5000 * dt / atk));
            } else if (dt < atk + dec) {
                cv_write(o, (int32_t)((uint64_t)5000 * (atk + dec - dt) / dec));
            } else {
                cvs[o].env_on = false;
                cv_write(o, 0);
            }
        }
    }
}

/* Drives a gate output: "active" is high, except for an S-trigger, whose idle level is high and whose pulse is low. */
static void gate_drive(int g, bool active)
{
    bool strig = seq.gto[g].mode == SEQ_GTM_GATE && seq.gto[g].a == SEQ_GK_STRIG;
    gate_set(g, strig ? !active : active);
}

static bool gate_is_trig(int g) { return seq.gto[g].mode == SEQ_GTM_GATE && seq.gto[g].a != SEQ_GK_GATE; }

/* Every gate back to idle and its state cleared (after a project loads or an assignment changes). */
static void gates_idle_all(void)
{
    for (int g = 0; g < SEQ_TRACKS; g++) {
        memset(&gout[g], 0, sizeof(gout[g]));
        gate_drive(g, false);
    }
}

/* The MIDI channel a note goes out on: the track's, or in a Multitrack the channel of the lane that has this note. */
static uint8_t note_chan(int t, uint8_t note)
{
    const seq_track_t *tk = &seq.track[t];
    if (tk->out_ch) {                           /* a Drift lane's own channel */
        return (uint8_t)(tk->out_ch - 1);
    }
    if (tk->mode == SEQ_MODE_MULTI) {
        for (int l = 0; l < SEQ_LANES; l++) {
            if (tk->lane_note[l] == note && tk->lane_chan[l]) {
                return (uint8_t)(tk->lane_chan[l] - 1);
            }
        }
    }
    return chan[t];
}

static uint32_t act_ms[SEQ_TRACKS];             /* when each track last started a note, and how hard: the Perform page's activity pads */
static uint8_t act_vel[SEQ_TRACKS];

/* Whether a note of track t opens gate g: a gate or accent output that follows t, for this lane and at least this hard. */
static bool gate_wants(int g, int t, uint8_t note, uint8_t vel)
{
    const seq_out_t *o = &seq.gto[g];
    if (o->src != t || (o->mode != SEQ_GTM_GATE && o->mode != SEQ_GTM_ACCENT)) {
        return false;
    }
    if (o->c > 0 && seq.track[t].mode == SEQ_MODE_MULTI && seq.track[t].lane_note[o->c - 1] != note) {
        return false;
    }
    return o->mode != SEQ_GTM_ACCENT || vel >= o->a;
}

static void out_note_on(void *ctx, int t, uint8_t note, uint8_t vel)
{
    (void)ctx;
    act_ms[t] = system_millis();
    act_vel[t] = vel;
    midi_send3((uint8_t)(0x90 | note_chan(t, note)), note, vel);
    voice_out_t *v = &vout[t];
    if (v->count < sizeof(v->notes)) {
        v->notes[v->count++] = note;
    }
    v->last = note;
    cv_note_on(t, vel);
    uint32_t now = system_micros();
    for (int g = 0; g < SEQ_TRACKS; g++) {
        gate_state_t *s = &gout[g];
        if (!gate_wants(g, t, note, vel)) {
            continue;
        }
        if (gate_is_trig(g)) {                  /* a pulse for every note, after the CV has settled */
            s->at_us = now + 400;
            s->pending = true;
            continue;
        }
        if (s->count < sizeof(s->notes)) {
            s->notes[s->count++] = note;
        }
        if (!s->gate && !s->pending) {
            /* Let the CV settle (and give envelopes a clean edge) before the gate rises. */
            uint32_t at = now + 400;
            if ((int32_t)(s->fell_us + 1000 - at) > 0) {
                at = s->fell_us + 1000;
            }
            s->at_us = at;
            s->pending = true;
        }
    }
}

static void out_cc(void *ctx, int t, uint8_t cc, uint8_t value)
{
    (void)ctx;
    midi_send3((uint8_t)(0xB0 | chan[t]), cc, value);
}

/* Pitch bend, channel aftertouch and program change from the modulation lanes. */
static void out_msg(void *ctx, int t, uint8_t kind, uint8_t d1, uint8_t d2)
{
    (void)ctx;
    if (kind == 0) {
        midi_send3((uint8_t)(0xE0 | chan[t]), d1, d2);
    } else if (kind == 1) {
        midi_send2((uint8_t)(0xD0 | chan[t]), d1);
    } else {
        midi_send2((uint8_t)(0xC0 | chan[t]), d1);
    }
}

static void out_note_off(void *ctx, int t, uint8_t note)
{
    (void)ctx;
    midi_send3((uint8_t)(0x80 | note_chan(t, note)), note, 0);
    voice_out_t *v = &vout[t];
    for (int i = 0; i < v->count; i++) {
        if (v->notes[i] == note) {
            v->notes[i] = v->notes[--v->count];
            break;
        }
    }
    for (int g = 0; g < SEQ_TRACKS; g++) {
        gate_state_t *s = &gout[g];
        if (seq.gto[g].src != t || gate_is_trig(g)) {
            continue;
        }
        for (int i = 0; i < s->count; i++) {
            if (s->notes[i] == note) {
                s->notes[i] = s->notes[--s->count];
                if (s->count == 0) {
                    s->pending = false;
                    if (s->gate) {
                        s->gate = false;
                        gate_drive(g, false);
                        s->fell_us = system_micros();
                    }
                }
                break;
            }
        }
    }
}

static void gates_service(void)
{
    uint32_t now = system_micros();
    for (int g = 0; g < SEQ_TRACKS; g++) {
        gate_state_t *s = &gout[g];
        const seq_out_t *o = &seq.gto[g];
        if (s->pending && (int32_t)(now - s->at_us) >= 0) {
            s->pending = false;
            if (gate_is_trig(g)) {
                gate_drive(g, true);
                s->pulse = true;
                s->off_us = now + (uint32_t)o->b * 1000u;
            } else if (s->count > 0) {
                s->gate = true;
                gate_drive(g, true);
            }
        }
        if (s->pulse && (int32_t)(now - s->off_us) >= 0) {
            s->pulse = false;
            gate_drive(g, false);
        }
        if (o->mode == SEQ_GTM_THRESH) {            /* high while the modulation is above the threshold */
            bool active = seq_modsrc_value(&seq, o->src, o->a) * 100 / 1000 > o->b;
            if (active != s->thr) {
                s->thr = active;
                gate_drive(g, active);
            }
        }
    }
}

/* ----------------------------------------------------------------- clocks */

static uint32_t clock_pulse_off_us;
static bool clock_pulse;

static const uint8_t clk_ppqn[SEQ_CLK_OUTS] = {1, 2, 4, 8, 24};     /* the jack clock out's choices */
static const char *const mclk_names[3] = {"OFF", "INT", "ALWAYS"};

/* The gate outputs set to CLOCK: a 5 ms pulse on the chosen number of pulses per quarter note. */
static void gate_clock_tick(uint32_t elapsed)
{
    for (int g = 0; g < SEQ_TRACKS; g++) {
        if (seq.gto[g].mode == SEQ_GTM_CLOCK && elapsed % (uint32_t)(SEQ_PPQN / clk_ppqn[seq.gto[g].a % SEQ_CLK_OUTS]) == 0) {
            gate_drive(g, true);
            gout[g].pulse = true;
            gout[g].off_us = system_micros() + 5000;
        }
    }
}

/* Whether this unit sends MIDI clock and start/stop now: never, only as the master, or always. */
static bool midi_clock_on(void)
{
    return seq.opts.midi_clock == 2 || (seq.opts.midi_clock == 1 && src == CLK_INT);
}

static void set_status(const char *msg);
static void countin_finish(void);

/* One click of the count-in, on every beat: a MIDI metronome note (accent on the bar) and the beats left on the screen. */
static void click_beat(uint32_t pos, uint32_t left_ticks)
{
    char msg[24];
    if (pos % SEQ_PPQN == 0) {
        if (click_on) {
            midi_send3(0x99, click_note, (pos / SEQ_PPQN) % 4 == 0 ? 127 : 80);     /* the bar's first beat louder */
        }
        snprintf(msg, sizeof(msg), "COUNT-IN %u", (unsigned)((left_ticks + SEQ_PPQN - 1) / SEQ_PPQN));
        set_status(msg);
    } else if (click_on && pos % SEQ_PPQN == 12) {
        midi_send3(0x89, click_note, 0);
    }
}

static void run_tick(void)
{
    uint32_t counting = countin_left;
    uint32_t elapsed = counting ? countin_len - countin_left : seq.slot * SEQ_STEP_TICKS + seq.phase;
    if (elapsed % (uint32_t)(SEQ_PPQN / clk_ppqn[seq.opts.clk_out % SEQ_CLK_OUTS]) == 0) {
        clock_out(true);            /* pulses per quarter note: 4 unless set otherwise */
        clock_pulse = true;
        clock_pulse_off_us = system_micros() + 5000;
    }
    gate_clock_tick(elapsed);
    if (midi_clock_on() && elapsed % (SEQ_PPQN / 24) == 0) {       /* 24 PPQN MIDI clock */
        midi_send1(0xF8);
    }
    if (counting) {                                                 /* the sequencer waits; the clock above keeps running */
        click_beat(elapsed, countin_left);
        if (--countin_left == 0) {
            countin_finish();
        }
        return;
    }
    {                           /* the scale for stochastic tracks: the pitch classes it contains */
        const scale_t *sc = &scales[scale_i];
        uint16_t mask = 0;
        for (int i = 0; i < sc->count; i++) {
            mask |= (uint16_t)(1u << ((root + sc->interval[i]) % 12));
        }
        seq.scale_mask = mask;
        seq.scale_root = (uint8_t)root;
    }
    seq_tick(&seq);
    if (rec_hold_until) {                                           /* armed while running: clicks until the recording may start */
        uint32_t nt = seq.slot * SEQ_STEP_TICKS + seq.phase;
        if (nt >= rec_hold_until) {
            rec_hold_until = 0;
            set_status("RECORDING");
        } else {
            click_beat(nt - rec_hold_from, rec_hold_until - nt);
        }
    }
}

/* Internal clock. */
static uint32_t next_tick_us, tick_rem;

/* The Perform page's tape stop: the internal tempo slows to 3 % in about 0.8 s and comes back in 0.2 s (tape_q: 100000 = full speed). */
static uint32_t tape_q = 100000, tape_ms;

static void tape_update(void)
{
    uint32_t ms = system_millis();
    uint32_t dt = ms - tape_ms;
    tape_ms = ms;
    dt = dt > 100 ? 100 : dt;
    if (seq.perf.fx2 & SEQ_PF2_TAPE) {
        uint32_t d = dt * 125u;
        tape_q = tape_q - 3000u > d ? tape_q - d : 3000u;
    } else if (tape_q < 100000u) {
        tape_q = tape_q + dt * 500u > 100000u ? 100000u : tape_q + dt * 500u;
    }
}

static void int_clock_service(uint32_t now)
{
    tape_update();
    for (int guard = 0; guard < 8 && (int32_t)(now - next_tick_us) >= 0; guard++) {
        run_tick();
        uint32_t den = (uint32_t)((uint64_t)bpm * SEQ_PPQN * tape_q / 100000u);
        uint32_t num = 60000000u + tick_rem;
        next_tick_us += num / den;
        tick_rem = num % den;
    }
}

/*
 * External clock: one pulse is `k` ticks. The first goes out at once, the
 * rest are spread over the time the last pulse took, so note lengths stay
 * accurate on a slow clock.
 */
static uint32_t ext_last_us, ext_period_us, ext_next_us;
static int ext_left, ext_k;

static void ext_flush(void)
{
    while (ext_left > 0) {
        run_tick();
        ext_left--;
    }
}

static void ext_pulse(int k)
{
    uint32_t now = system_micros();
    ext_flush();
    uint32_t gap = now - ext_last_us;
    ext_period_us = (ext_last_us != 0 && gap < 2000000u) ? gap : 0;
    ext_last_us = now;
    run_tick();
    if (ext_period_us == 0 || k <= 1) {
        for (int i = 1; i < k; i++) {
            run_tick();
        }
        return;
    }
    ext_k = k;
    ext_left = k - 1;
    ext_next_us = now + ext_period_us / (uint32_t)k;
}

static void ext_service(uint32_t now)
{
    while (ext_left > 0 && (int32_t)(now - ext_next_us) >= 0) {
        run_tick();
        ext_left--;
        ext_next_us += ext_period_us / (uint32_t)ext_k;
    }
}

/* Bank select (control changes 0 and 32) and program change for one channel; settings that are off are skipped. */
static void send_program(uint8_t channel, const seq_track_t *tk)
{
    if (tk->bank_msb <= 127) {
        midi_send3((uint8_t)(0xB0 | channel), 0, tk->bank_msb);
    }
    if (tk->bank_lsb <= 127) {
        midi_send3((uint8_t)(0xB0 | channel), 32, tk->bank_lsb);
    }
    if (tk->program <= 127) {
        midi_send2((uint8_t)(0xC0 | channel), tk->program);
    }
}

/* Every track's bank and program, on its channel (a Multitrack also on each lane's own channel). Sent once when playing starts. */
static void send_programs(void)
{
    for (int t = 0; t < SEQ_TRACKS; t++) {
        const seq_track_t *tk = &seq.track[t];
        if (tk->bank_msb > 127 && tk->bank_lsb > 127 && tk->program > 127) {
            continue;
        }
        send_program(chan[t], tk);
        if (tk->mode == SEQ_MODE_MULTI) {
            for (int l = 0; l < SEQ_LANES; l++) {
                uint8_t lc = tk->lane_chan[l];
                bool seen = lc == 0 || lc - 1 == chan[t];
                for (int k = 0; k < l && !seen; k++) {
                    seen = tk->lane_chan[k] == lc;
                }
                if (!seen) {
                    send_program((uint8_t)(lc - 1), tk);
                }
            }
        }
    }
}

static void transport_start(bool from_start)
{
    if (running) {
        return;
    }
    send_programs();                    /* before the first note, so the sounds are ready */
    if (from_start) {
        seq_reset(&seq);
    }
    rec_hold_until = 0;
    running = true;
    ext_left = 0;
    ext_last_us = 0;
    next_tick_us = system_micros();
    tick_rem = 0;
    if (rec_armed && countin_set && src == CLK_INT) {   /* count in first; the start signals go out when it ends */
        countin_len = countin_left = (uint32_t)countin_bars[countin_set] * SEQ_BAR_TICKS;
        countin_from_start = from_start;
        return;
    }
    start_stop_out(true);
    if (midi_clock_on() && seq.opts.start_stop) {
        midi_send1(from_start ? 0xFA : 0xFB);
    }
}

/* The count-in is over: now the sequencer starts, and so does whatever follows its start signal. */
static void countin_finish(void)
{
    start_stop_out(true);
    if (midi_clock_on() && seq.opts.start_stop) {
        midi_send1(countin_from_start ? 0xFA : 0xFB);
    }
    set_status("RECORDING");
}

static void transport_stop(void)
{
    countin_left = 0;
    rec_hold_until = 0;
    if (running) {
        running = false;
        ext_left = 0;
        seq_release_all(&seq);
        start_stop_out(false);
        if (midi_clock_on() && seq.opts.start_stop) {
            midi_send1(0xFC);
        }
    } else {
        seq_reset(&seq);
    }
}

static uint32_t jack_seen;

static void set_clock_source(clock_src_t s)
{
    if (running) {
        transport_stop();
    }
    src = s;
    jack_seen = clock_in_count();
}

/* Keys held on a MIDI keyboard: they play the track that was selected when they went down. */
static struct { bool on, arp; uint8_t track, from; } ext_key[128];

static void ext_key_off(int note)
{
    if (!ext_key[note].on) {
        return;
    }
    ext_key[note].on = false;
    midi_echo = ext_key[note].from;
    if (ext_key[note].arp) {
        seq_live_remove(&seq, ext_key[note].track, (uint8_t)note);
    } else {
        out_note_off(NULL, ext_key[note].track, (uint8_t)note);
    }
    midi_echo = ECHO_ALL;
}

/* A note on the selected track's channel plays that track: its MIDI channel(s), CV and gates, and its arpeggiator. */
static void ext_key_play(const uint8_t *d, uint8_t from)
{
    int note = d[1] & 0x7F;
    if ((d[0] & 0xF0) != 0x90 || d[2] == 0) {
        ext_key_off(note);
        return;
    }
    if ((d[0] & 0x0F) != chan[cur] || matrix_track()) {
        return;
    }
    ext_key_off(note);
    ext_key[note].on = true;
    ext_key[note].track = (uint8_t)cur;
    ext_key[note].from = from;
    ext_key[note].arp = running && seq_arp_applies(&seq.track[cur]);
    midi_echo = from;
    if (ext_key[note].arp) {
        seq_live_add(&seq, cur, (uint8_t)note, d[2]);
    } else {
        out_note_on(NULL, cur, (uint8_t)note, d[2]);
    }
    midi_echo = ECHO_ALL;
}

static void backup_send(const uint8_t *msg, size_t n)
{
    midi_write(MIDI_USB, msg, n);
}

/* A complete message from USB, the TRS jack or Bluetooth. */
static void midi_in_msg(const uint8_t *data, size_t len, uint8_t from)
{
    if (grid_open && !grid_serial && len == 3 && (data[0] & 0x0F) == GRID_CH && (data[0] & 0xF0) >= 0x80 && (data[0] & 0xF0) <= 0xB0) {
        grid_in(data);                          /* on the Grid page, channel 16 is the host lighting the pads */
        return;
    }
    if (len == 3 && (data[0] & 0xF0) >= 0x80 && (data[0] & 0xF0) <= 0x90) {
        ext_key_play(data, from);
        rec_midi(data);                         /* a key on a MIDI keyboard: recorded if Rec is armed */
        return;
    }
    if (src != CLK_MIDI || len != 1) {
        return;
    }
    switch (data[0]) {
    case 0xF8:
        if (running) {
            ext_pulse(SEQ_PPQN / 24);
        }
        break;
    case 0xFA:
        running = false;
        transport_start(true);
        break;
    case 0xFB:
        transport_start(false);
        break;
    case 0xFC:
        running = true;
        transport_stop();
        break;
    default:
        break;
    }
}

/* The bytes that come in over Bluetooth, put together into messages (running status, real-time bytes, SysEx skipped). */
static void ble_in_service(void)
{
    static uint8_t msg[3], have, need, status;
    static bool sysex;
    uint8_t b;
    while (ble_read_byte(&b)) {
        if (b >= 0xF8) {                        /* real-time: complete at once, even inside another message */
            midi_in_msg(&b, 1, ECHO_NOT_BLE);
        } else if (b == 0xF0) {
            sysex = true;
            status = 0;
        } else if (b == 0xF7) {
            sysex = false;
        } else if (b & 0x80) {
            sysex = false;
            status = b;
            msg[0] = b;
            have = 1;
            need = (b & 0xF0) == 0xC0 || (b & 0xF0) == 0xD0 ? 2 : (b & 0xF0) == 0xF0 ? 0 : 3;
            if (b >= 0xF0) {
                status = 0;
            }
        } else if (!sysex && status && need) {
            msg[have++] = b;
            if (have == need) {
                midi_in_msg(msg, need, ECHO_NOT_BLE);
                have = 1;                       /* running status: the next data bytes reuse the status */
            }
        }
    }
}

static void midi_in_service(void)
{
    midi_msg_t m;
    while (midi_read(&m)) {
        if (m.port == MIDI_USB && backup_sysex(m.data, m.len, backup_on, running, backup_send)) {
            if (backup_on && !running) {
                set_status(m.data[4] >= BK_BEGIN ? "RESTORING..." : "BACKUP...");
            }
            continue;
        }
        midi_in_msg(m.data, m.len, m.port == MIDI_USB ? ECHO_NOT_USB : ECHO_ALL);
    }
    ble_in_service();
}

static void jack_service(void)
{
    uint32_t n = clock_in_count();
    if (src != CLK_JACK4 && src != CLK_JACK24) {
        jack_seen = n;
        return;
    }
    int k = SEQ_PPQN / (src == CLK_JACK4 ? 4 : 24);
    while (jack_seen != n) {
        jack_seen++;
        if (running) {
            ext_pulse(k);
        }
    }
}

/* ------------------------------------------------------------------ notes */

/* Pitch of a scale degree: degree 0 is the root in the lowest octave (C1 + root). */
static int deg_note(int deg)
{
    const scale_t *sc = &scales[scale_i];
    return 24 + root + (deg / sc->count) * 12 + sc->interval[deg % sc->count];
}

static int base_deg_max(void) { return 9 * scales[scale_i].count; }

static int pad_note(int y)
{
    int n = deg_note(base_deg + (PADS_ROWS - 1 - y));
    return n > 127 ? -1 : n;
}

/*
 * What a pad row means. Normally a pitch from the scale; in a Multitrack track a row is a drum lane
 * (the bottom row is lane 0). row_note() is what gets stored in a step, row_pitch() what you hear.
 */
static bool multi_track(void);
static int row_note(int y)
{
    return multi_track() ? PADS_ROWS - 1 - y : pad_note(y);
}

static int row_pitch(int y)
{
    return multi_track() ? seq.track[cur].lane_note[PADS_ROWS - 1 - y] : pad_note(y);
}

/* After the scale or root changes, keep the bottom pad at (about) the same pitch. */
static int deg_at_or_below(int note)
{
    int d = 0;
    while (d < base_deg_max() && deg_note(d + 1) <= note) {
        d++;
    }
    return d;
}

static const char *const note_names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

static int note_str(char *out, int note)
{
    return sprintf(out, "%s%d", note_names[note % 12], note / 12 - 1);
}

static seq_pattern_t *cur_pat(void) { return &seq.track[cur].pat; }
static bool multi_track(void) { return seq.track[cur].mode == SEQ_MODE_MULTI; }
static bool matrix_track(void) { return seq.track[cur].mode == SEQ_MODE_MATRIX; }
static bool domino_track(void) { return seq.track[cur].mode == SEQ_MODE_DOMINO; }
/* The step being held: in the step view a column of the page, in Domino (two layers, no pages) the step itself. */
static bool saga_track(void) { return seq.track[cur].mode == SEQ_MODE_SAGA; }
static bool drift_track(void) { return seq.track[cur].mode == SEQ_MODE_DRIFT; }
static bool layered_track(void) { return domino_track() || saga_track() || drift_track(); }   /* their pads are not one page of steps */
static const char *const drift_roles[SEQ_DRIFT_ROLES] = {"DRONE", "PAD", "MELO", "SPARK"};   /* a cell fits 5 letters */
static int held_step(void) { return layered_track() ? held.x : page * 16 + held.x; }
static bool held_note_step(void) { return domino_track() && held.y < 2; }
/* How far a held step may lie: a Domino note step does not depend on the trigger length. */
static int held_limit(const seq_pattern_t *p)
{
    return held_note_step() ? SEQ_DOM_STEPS : saga_track() ? SEQ_MAX_STEPS : p->length;
}
static int mx_sel;                              /* the matrix shown on the pads */
static const char *const mx_names[SEQ_MX] = {"NOTE", "INTRVL", "VELOC", "GATE", "PROB"};

/*
 * What the selected track actually plays, for the screen and the pads. In Mono and Chord only the
 * first stored note of a step counts; any others stay stored (a switch back to Poly brings them back)
 * but are not shown, so the display never disagrees with what you hear.
 */
static const seq_pattern_t *view_pat(bool pitches)
{
    static seq_pattern_t view[2];
    const seq_track_t *tk = &seq.track[cur];
    const seq_pattern_t *p = cur_pat();
    if (tk->mode == SEQ_MODE_POLY || (tk->mode == SEQ_MODE_MULTI && !pitches)) {
        return p;
    }
    seq_pattern_t *v = &view[pitches ? 1 : 0];
    *v = *p;
    if (tk->mode == SEQ_MODE_DRIFT) {                   /* nothing written down to show */
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            memset(v->steps[i].note, SEQ_NOTE_NONE, SEQ_POLY);
        }
        return v;
    }
    if (tk->mode == SEQ_MODE_SAGA) {                    /* a column per stage, with its first note */
        v->length = SEQ_MAX_STEPS;
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            uint8_t have[SEQ_POLY];
            bool shown = seq_saga_on(&p->steps[i]) && !seq_saga_muted(&p->steps[i])
                         && seq_step_notes(&p->steps[i], SEQ_MODE_SAGA, have);
            memset(v->steps[i].note, SEQ_NOTE_NONE, SEQ_POLY);
            if (shown) {
                v->steps[i].note[0] = have[0];
            }
        }
        return v;
    }
    if (tk->mode == SEQ_MODE_DOMINO) {
        for (int i = 0, n = 0; i < SEQ_MAX_STEPS; i++) {
            uint8_t have[SEQ_POLY];
            memset(v->steps[i].note, SEQ_NOTE_NONE, SEQ_POLY);
            if (seq_dom_trig(&p->steps[i]) && seq_step_notes(&p->steps[n++ % seq_dom_len(tk)], SEQ_MODE_DOMINO, have)) {
                v->steps[i].note[0] = have[0];
            }
        }
        return v;
    }
    for (int i = 0; i < SEQ_MAX_STEPS; i++) {
        bool seen = false;
        for (int n = 0; n < SEQ_POLY; n++) {
            uint8_t *nt = &v->steps[i].note[n];
            if (*nt > 127) {
                *nt = SEQ_NOTE_NONE;
                continue;
            }
            if (tk->mode == SEQ_MODE_MULTI) {           /* lane number -> the lane's MIDI note */
                *nt = *nt < SEQ_LANES ? tk->lane_note[*nt] : SEQ_NOTE_NONE;
            } else if (seen) {
                *nt = SEQ_NOTE_NONE;
            }
            seen = true;
        }
    }
    return v;
}

static const char *const mode_names[SEQ_MODE_COUNT] = {"MONO", "POLY", "CHORD", "MULTI", "STOCH", "MATRIX", "DOMINO", "SAGA", "DRIFT"};

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ------------------------------------------------------- save and load */

static char status[24];
static uint32_t status_until;

static void set_status(const char *msg)
{
    snprintf(status, sizeof(status), "%s", msg);
    status_until = system_millis() + 2500;
}

static const char *persist_text(persist_result_t r, const char *ok)
{
    switch (r) {
    case PERSIST_OK:            return ok;
    case PERSIST_NO_FLASH:      return "NO FLASH";
    case PERSIST_ERASE_REFUSED: return "SAVE WAIT, RETRY";
    case PERSIST_WRITE_FAILED:  return "WRITE FAILED";
    case PERSIST_VERIFY_FAILED: return "VERIFY FAILED";
    case PERSIST_LOCKED:        return "SLOT LOCKED";
    case PERSIST_BAD_SLOT:      return "BAD SLOT";
    case PERSIST_TOO_BIG:       return "PROJECT TOO BIG";
    default:                    return "NOTHING SAVED";
    }
}

static void apply_config(void)
{
    leds_buttons_brightness(btn_led);
    display_contrast((uint8_t)(screen_level * 16 - 1));
    gates_10v(gate10);
}

/* ------------------------------------------------------------- projects */

/*
 * Up to 20 named projects in the external flash. Flash is written only when the
 * user confirms a save in the dialog; loading and listing only read.
 */
typedef enum { PROJ_NONE, PROJ_SAVE, PROJ_LOAD } proj_mode_t;
static proj_mode_t proj_mode;
static project_info_t proj_info[PROJECT_COUNT];
static int proj_sel;                            /* slot picked in the dialog */
static char proj_name[PROJECT_NAME_LEN + 1];    /* the name being typed, space padded */
static int proj_cursor;
static int kbd_down = -1;                       /* the keyboard pad being pressed, as a key index */
static bool proj_name_typed;
static int cur_slot = -1;                       /* the project being edited: last loaded or saved */
static char cur_name[PROJECT_NAME_LEN + 1];

static void proj_refresh(void)
{
    uint32_t t0 = system_millis();
    if (persist_list(proj_info) != PERSIST_OK) {
        memset(proj_info, 0, sizeof(proj_info));
    }
#ifdef OXIDE_DEBUG
    int used = 0, locked = 0;
    for (int i = 0; i < PROJECT_COUNT; i++) {
        used += proj_info[i].state == SLOT_USED;
        locked += proj_info[i].state == SLOT_LOCKED;
    }
    debug_printf("project scan %lu ms: %d used, %d locked", (unsigned long)(system_millis() - t0), used, locked);
#endif
}

static void proj_set_name(const char *name)     /* pad with spaces to the full width */
{
    memset(proj_name, ' ', PROJECT_NAME_LEN);
    proj_name[PROJECT_NAME_LEN] = 0;
    for (int i = 0; i < PROJECT_NAME_LEN && name[i]; i++) {
        proj_name[i] = name[i];
    }
}

static void apply_settings(const persist_settings_t *set)
{
    bpm = clampi(set->bpm, 20, 300);
    seq.swing = (uint8_t)clampi(set->swing, 50, 75);
    scale_i = clampi(set->scale, 0, SCALE_COUNT - 1);
    root = clampi(set->root, 0, 11);
    base_deg = clampi(set->octave, 0, 7) * scales[scale_i].count;   /* saved as an octave */
    for (int t = 0; t < SEQ_TRACKS; t++) {
        chan[t] = set->channel[t] & 15;                 /* the high nibble holds the LED colour (0 in older projects) */
        tcol[t] = (uint8_t)clampi(set->channel[t] >> 4, 0, COLOR_COUNT);
    }
    apply_track_colors();
    /* The gate level is NOT taken from a project: loading must never switch the gates to
     * 10 V by itself. Choose it in the Config menu, which asks first. */
    pad_led_pct = (uint8_t)clampi(set->pad_led_pct, 10, 100);
    btn_led = (uint8_t)clampi(set->button_led & 7, 0, 7);        /* bits 3-5 hold the count-in and click (0 in older projects) */
    countin_set = (uint8_t)((set->button_led >> 3) & 3);
    click_note = set->gate_10v & 0x80 ? (uint8_t)(set->gate_10v & 0x7F) : 37;     /* older projects keep 0 or 1 here: the default note */
    click_on = (set->button_led >> 5) & 1;
    ble_on = (set->button_led >> 6) & 1;             /* the Bluetooth chip's firmware must be the open one for this to do anything */
    ble_set(ble_on ? BLE_BAUD : 0);
    screen_level = (uint8_t)clampi(set->screen_level, 1, 16);
    if (set->clock_src < CLK_COUNT && set->clock_src != src) {
        set_clock_source((clock_src_t)set->clock_src);
    }
    apply_config();
    gates_idle_all();                           /* a project may carry another CV / gate assignment: every output back to its idle level */
    cv_refresh_all();
}

static bool load_slot(int slot, bool quiet)
{
    persist_settings_t set;
    char name[PROJECT_NAME_LEN + 1];
    persist_result_t r = persist_load(slot, &seq, &set, name);
    if (r == PERSIST_OK) {
        apply_settings(&set);
        cur_slot = slot;
        memcpy(cur_name, name, sizeof(cur_name));
        page = clampi(page, 0, (cur_pat()->length - 1) / 16);
        undo_clear(&history);               /* the history belongs to the project that was replaced */
        asg_un = asg_rn = 0;
        pat_gen_seen = seq.pattern_gen;
        euclid_mode = false;
        seq_perf_reset(&seq);
    }
    if (!quiet || r == PERSIST_OK) {
        char msg[24];
        snprintf(msg, sizeof(msg), "LOADED %02d %s", slot + 1, name);
        set_status(r == PERSIST_OK ? msg : persist_text(r, ""));
    }
    return r == PERSIST_OK;
}

static void project_open_save(void)
{
    proj_refresh();
    proj_mode = PROJ_SAVE;
    held.valid = false;
    proj_sel = cur_slot;
    if (proj_sel < 0) {                         /* a new project: the first free slot */
        proj_sel = 0;
        for (int i = 0; i < PROJECT_COUNT; i++) {
            if (proj_info[i].state == SLOT_EMPTY) {
                proj_sel = i;
                break;
            }
        }
    }
    proj_set_name(cur_slot >= 0 ? cur_name : "UNTITLED");
    proj_cursor = 0;
    for (int i = 0; i < PROJECT_NAME_LEN; i++) {
        if (proj_name[i] != ' ') {
            proj_cursor = i + 1;
        }
    }
    proj_cursor = clampi(proj_cursor, 0, PROJECT_NAME_LEN - 1);
    proj_name_typed = false;
}

static void project_open_load(void)
{
    proj_refresh();
    proj_mode = PROJ_LOAD;
    held.valid = false;
    proj_sel = cur_slot >= 0 ? cur_slot : 0;
    for (int i = 0; cur_slot < 0 && i < PROJECT_COUNT; i++) {   /* start on the newest project */
        if (proj_info[i].state == SLOT_USED && proj_info[i].counter > proj_info[proj_sel].counter) {
            proj_sel = i;
        }
    }
}

static void proj_slot_moved(void)               /* until you type, the name follows the slot */
{
    if (proj_mode == PROJ_SAVE && !proj_name_typed && proj_info[proj_sel].state == SLOT_USED) {
        proj_set_name(proj_info[proj_sel].name);
    }
}

/* Writes the flash: only ever reached from the save dialog, after the user confirms. */
static void project_save_now(void)
{
    persist_settings_t set = {(uint16_t)bpm, seq.swing, (uint8_t)scale_i, (uint8_t)root,
                              (uint8_t)(base_deg / scales[scale_i].count),
                              (uint8_t)src, (uint8_t)(0x80 | click_note), pad_led_pct, (uint8_t)(btn_led | (countin_set << 3) | (click_on ? 32 : 0) | (ble_on ? 64 : 0)), screen_level, {0}};
    for (int t = 0; t < SEQ_TRACKS; t++) {
        set.channel[t] = (uint8_t)(chan[t] | (tcol[t] << 4));
    }
    persist_result_t r = persist_save(proj_sel, proj_name, &seq, &set);
    if (r == PERSIST_OK) {
        proj_refresh();
        cur_slot = proj_sel;
        memcpy(cur_name, proj_info[proj_sel].name, sizeof(cur_name));
        char msg[24];
        snprintf(msg, sizeof(msg), "SAVED %02d %s", proj_sel + 1, cur_name);
        set_status(msg);
        proj_mode = PROJ_NONE;
    } else {
        if (r == PERSIST_LOCKED) {
            proj_info[proj_sel].state = SLOT_LOCKED;    /* the quick listing can miss this */
        }
        set_status(persist_text(r, ""));        /* the dialog stays open so nothing typed is lost */
    }
}

static void project_save_request(void)
{
    if (proj_info[proj_sel].state == SLOT_LOCKED) {
        set_status("SLOT LOCKED");
    } else if (proj_info[proj_sel].state == SLOT_USED && proj_sel != cur_slot) {
        confirm = CONFIRM_OVERWRITE;            /* another project lives there: ask first */
    } else {
        project_save_now();
    }
}

static void project_load_request(void)
{
    if (proj_info[proj_sel].state == SLOT_USED) {
        confirm = CONFIRM_LOAD;
    } else {
        set_status(proj_info[proj_sel].state == SLOT_LOCKED ? "SLOT LOCKED" : "EMPTY SLOT");
    }
}

/* Erases a project from the flash: only ever reached from the load list, after the user confirms. */
static void project_delete_now(void)
{
    char msg[24];
    persist_result_t r = persist_delete(proj_sel);
    if (r == PERSIST_OK) {
        snprintf(msg, sizeof(msg), "DELETED %02d %s", proj_sel + 1, proj_info[proj_sel].name);
        if (proj_sel == cur_slot) {
            cur_slot = -1;                      /* what is on screen is no longer saved anywhere */
            cur_name[0] = 0;
        }
        proj_refresh();
        set_status(msg);
    } else {
        set_status(r == PERSIST_ERASE_REFUSED ? "DELETE WAIT, RETRY" : r == PERSIST_LOCKED ? "SLOT LOCKED" : "NOTHING TO DELETE");
        proj_refresh();
    }
}

/* The keyboard key of the character under the cursor, or -1. */
static int save_cursor_key(void)
{
    const char *at = proj_name[proj_cursor] ? strchr(UI_KEYS, proj_name[proj_cursor]) : NULL;
    return at ? (int)(at - UI_KEYS) : -1;
}

static void proj_type(char c)
{
    proj_name[proj_cursor] = c;
    proj_cursor = clampi(proj_cursor + 1, 0, PROJECT_NAME_LEN - 1);
    proj_name_typed = true;
}

/* ----------------------------------------------------- menu and confirm */

/* Sections follow the official firmware's Config menu: MIDI, ANALOG, SYSTEM. */
enum { MENU_CHAN0 = 0, MENU_GATEV = SEQ_TRACKS, MENU_CLOCK, MENU_CLKOUT, MENU_MCLK, MENU_MSS,
       MENU_COUNTIN, MENU_CLICK, MENU_CLICKNOTE, MENU_ASSIGN, MENU_GRID, MENU_MONOME, MENU_BLE, MENU_BLEIO, MENU_PADLED, MENU_BTNLED, MENU_SCREEN, MENU_BACKUP, MENU_VERSION, MENU_COUNT,
       /* the selected track's own settings, listed first */
       MENU_MODE = MENU_COUNT, MENU_CTYPE, MENU_CVOICE, MENU_CSPREAD, MENU_CSTRUM, MENU_LFOCC, MENU_ARPLEN, MENU_ARPGATE,
       MENU_DIV, MENU_HUMT, MENU_HUMV, MENU_TSWING, MENU_CVMODE, MENU_LOCKCC,
       MENU_BMSB, MENU_BLSB, MENU_PROG, MENU_SENDPC, MENU_HARM, MENU_COLOR,
       MENU_ACCHI, MENU_ACCLO, MENU_ACCMODE, MENU_ACCTRIG,
       MENU_LANE0,                                      /* ...a note per lane */
       MENU_LCHAN0 = MENU_LANE0 + SEQ_LANES,            /* ...and a MIDI channel per lane */
       MENU_LLVL0 = MENU_LCHAN0 + SEQ_LANES,            /* ...and a level per lane */
       MENU_STOCH0 = MENU_LLVL0 + SEQ_LANES };          /* ...and the stochastic ones */
#define MENU_MAXROWS (MENU_STOCH0 + 9 + MENU_COUNT)
#define STOCH_ROWS 9

static const char *const weight_names[SEQ_W_COUNT] = {"FLAT", "ROOT", "WALK"};

static const char *const voicing_names[SEQ_VOICINGS] = {"ROOT", "INV 1", "INV 2", "INV 3"};
static const char *const spread_names[SEQ_SPREADS] = {"CLOSE", "OPEN 1", "OPEN 2", "WIDE"};

/* The rows on screen, in order: the track's own settings first (chord ones only for a chord track). */
static int menu_ids(int ids[MENU_MAXROWS])
{
    int n = 0;
    ids[n++] = MENU_MODE;
    ids[n++] = MENU_COLOR;                      /* this track's pad colour */
    if (seq.track[cur].mode != SEQ_MODE_MULTI) {
        ids[n++] = MENU_HARM;                   /* follow another track's chord */
    }
    if (seq.track[cur].mode == SEQ_MODE_CHORD) {
        ids[n++] = MENU_CTYPE;
        ids[n++] = MENU_CVOICE;
        ids[n++] = MENU_CSPREAD;
        ids[n++] = MENU_CSTRUM;
    }
    if (seq_rep_applies(seq.track[cur].mode)) {
        ids[n++] = MENU_ACCHI;                  /* the accumulator's limits and behaviour */
        ids[n++] = MENU_ACCLO;
        ids[n++] = MENU_ACCMODE;
        ids[n++] = MENU_ACCTRIG;
    }
    if (seq.track[cur].mode == SEQ_MODE_MULTI) {
        for (int l = 0; l < SEQ_LANES; l++) {
            ids[n++] = MENU_LANE0 + l;
            ids[n++] = MENU_LCHAN0 + l;
            ids[n++] = MENU_LLVL0 + l;
        }
    }
    if (seq.track[cur].mode == SEQ_MODE_STOCH) {
        for (int i = 0; i < STOCH_ROWS; i++) {
            ids[n++] = MENU_STOCH0 + i;
        }
    }
    if (seq.track[cur].mode != SEQ_MODE_MATRIX) {
        ids[n++] = MENU_DIV;                    /* a matrix track has its own speeds */
    }
    if (seq.track[cur].mode != SEQ_MODE_MULTI && seq.track[cur].mode != SEQ_MODE_MATRIX) {
        ids[n++] = MENU_ARPLEN;                 /* the arp only works in the other modes */
        ids[n++] = MENU_ARPGATE;
    }
    ids[n++] = MENU_HUMT;
    ids[n++] = MENU_HUMV;
    ids[n++] = MENU_TSWING;
    ids[n++] = MENU_CVMODE;
    if (seq.track[cur].mode != SEQ_MODE_MATRIX) {
        ids[n++] = MENU_LOCKCC;                 /* a matrix track has no steps to lock */
    }
    ids[n++] = MENU_BMSB;
    ids[n++] = MENU_BLSB;
    ids[n++] = MENU_PROG;
    ids[n++] = MENU_SENDPC;
    ids[n++] = MENU_LFOCC;
    for (int i = 0; i < MENU_COUNT; i++) {
        ids[n++] = i;
    }
    return n;
}

/* The arp's length, short enough for an encoder cell (5 characters) and a menu row. */
static void arp_len_text(char out[9], int len)
{
    if (len == 0) {
        snprintf(out, 9, "GATE");
    } else if (len >= SEQ_ARP_LEN_NEXT) {
        snprintf(out, 9, "NEXT");
    } else {
        snprintf(out, 9, "%d ST", len);
    }
}

static void menu_text(int i, char *name, char *value, char *section)
{
    if (i < MENU_GATEV) {
        snprintf(name, 12, "T%d CHANNEL", i + 1);
        snprintf(value, 9, "%d", chan[i] + 1);
        snprintf(section, 12, "MIDI");
        return;
    }
    const char *sec = "SYSTEM";
    name[0] = value[0] = 0;
    const seq_track_t *tk = &seq.track[cur];
    if (i >= MENU_MODE) {
        snprintf(section, 12, "TRACK %d", cur + 1);
        if (i >= MENU_STOCH0) {
            char nn[8] = "";
            switch (i - MENU_STOCH0) {
            case 0:
                snprintf(name, 12, "DENSITY");
                snprintf(value, 9, "%d%%", tk->stoch.density);
                break;
            case 1:
                snprintf(name, 12, "LOW NOTE");
                note_str(nn, tk->stoch.low);
                snprintf(value, 9, "%s", nn);
                break;
            case 2:
                snprintf(name, 12, "HIGH NOTE");
                note_str(nn, tk->stoch.high);
                snprintf(value, 9, "%s", nn);
                break;
            case 3:
                snprintf(name, 12, "WEIGHTS");
                snprintf(value, 9, "%s", weight_names[tk->stoch.weights % SEQ_W_COUNT]);
                break;
            case 4:
                snprintf(name, 12, "MUTATE");
                snprintf(value, 9, "%d%%", tk->stoch.mutate);
                break;
            case 5:
                snprintf(name, 12, "VEL LOW");
                snprintf(value, 9, "%d", tk->svel_lo);
                break;
            case 6:
                snprintf(name, 12, "VEL HIGH");
                if (tk->svel_hi) {
                    snprintf(value, 9, "%d", tk->svel_hi);
                } else {
                    snprintf(value, 9, "OFF");          /* off: the main screen's VEL */
                }
                break;
            case 7:
                snprintf(name, 12, "GATE LOW");
                snprintf(value, 9, "%d", tk->sgate_lo);
                break;
            default:
                snprintf(name, 12, "GATE HIGH");
                if (tk->sgate_hi) {
                    snprintf(value, 9, "%d", tk->sgate_hi);
                } else {
                    snprintf(value, 9, "OFF");          /* off: the main screen's GATE */
                }
                break;
            }
            return;
        }
        if (i >= MENU_LLVL0) {
            snprintf(name, 12, "LANE %d LVL", i - MENU_LLVL0 + 1);
            snprintf(value, 9, "%d%%", 100 + tk->lane_trim[i - MENU_LLVL0]);
            return;
        }
        if (i >= MENU_LCHAN0) {
            snprintf(name, 12, "LANE %d CHAN", i - MENU_LCHAN0 + 1);
            uint8_t c = tk->lane_chan[i - MENU_LCHAN0];
            if (c) {
                snprintf(value, 9, "%d", c);
            } else {
                snprintf(value, 9, "TRACK");
            }
            return;
        }
        if (i >= MENU_LANE0) {
            char nn[8] = "";
            note_str(nn, tk->lane_note[i - MENU_LANE0]);
            snprintf(name, 12, "LANE %d NOTE", i - MENU_LANE0 + 1);
            snprintf(value, 9, "%s", nn);
            return;
        }
        switch (i) {
        case MENU_MODE:
            snprintf(name, 12, "TRACK MODE");
            snprintf(value, 9, "%s", mode_names[tk->mode]);
            break;
        case MENU_ARPLEN:
            snprintf(name, 12, "ARP LENGTH");
            arp_len_text(value, tk->arp.len);
            break;
        case MENU_ARPGATE:
            snprintf(name, 12, "ARP GATE");
            snprintf(value, 9, "%d%%", tk->arp.gate);
            break;
        case MENU_DIV:
            snprintf(name, 12, "CLOCK DIV");
            snprintf(value, 9, "%s", seq_div_name(tk->div));
            break;
        case MENU_LFOCC:
            snprintf(name, 12, "LFO CC");
            snprintf(value, 9, "%d", tk->lfo.cc);
            break;
        case MENU_HUMT:
            snprintf(name, 12, "HUMAN TIME");
            snprintf(value, 9, tk->hum_time ? "%d%%" : "OFF", tk->hum_time);
            break;
        case MENU_HUMV:
            snprintf(name, 12, "HUMAN VEL");
            snprintf(value, 9, tk->hum_vel ? "%d%%" : "OFF", tk->hum_vel);
            break;
        case MENU_TSWING:
            snprintf(name, 12, "TRK SWING");
            if (tk->swing >= 50) {
                snprintf(value, 9, "%d%%", tk->swing);
            } else {
                snprintf(value, 9, "GLOBAL");
            }
            break;
        case MENU_CVMODE:
            snprintf(name, 12, "CV MODE");
            snprintf(value, 9, "%s", seq_cv_mode_name(tk->cv_mode));
            break;
        case MENU_LOCKCC:
            snprintf(name, 12, "LOCK CC");
            snprintf(value, 9, "%d", tk->lock_cc);
            break;
        case MENU_BMSB:
            snprintf(name, 12, "BANK MSB");
            snprintf(value, 9, tk->bank_msb <= 127 ? "%d" : "OFF", tk->bank_msb);
            break;
        case MENU_BLSB:
            snprintf(name, 12, "BANK LSB");
            snprintf(value, 9, tk->bank_lsb <= 127 ? "%d" : "OFF", tk->bank_lsb);
            break;
        case MENU_PROG:
            snprintf(name, 12, "PROGRAM");
            snprintf(value, 9, tk->program <= 127 ? "%d" : "OFF", tk->program + 1);      /* shown 1-128 like most synths */
            break;
        case MENU_COLOR:
            snprintf(name, 12, "COLOR");
            snprintf(value, 9, "%s", tcol[cur] ? color_names[tcol[cur] - 1] : "DEFAULT");
            break;
        case MENU_HARM:
            snprintf(name, 12, "HARMONIZE");
            snprintf(value, 9, tk->harm ? "TRACK %d" : "OFF", tk->harm);
            break;
        case MENU_ACCHI:
            snprintf(name, 12, "ACC HIGH");
            snprintf(value, 9, "+%d", tk->accum.hi);
            break;
        case MENU_ACCLO:
            snprintf(name, 12, "ACC LOW");
            snprintf(value, 9, "%d", tk->accum.lo);
            break;
        case MENU_ACCMODE: {
            static const char *const names[SEQ_ACC_MODES] = {"WRAP", "CLIP", "BOUNCE", "HOLD"};
            snprintf(name, 12, "ACC MODE");
            snprintf(value, 9, "%s", names[tk->accum.mode % SEQ_ACC_MODES]);
            break;
        }
        case MENU_ACCTRIG: {
            static const char *const names[SEQ_ACC_TRIGS] = {"ALL", "STEPS", "REPEATS"};
            snprintf(name, 12, "ACC COUNTS");
            snprintf(value, 9, "%s", names[tk->accum.trig % SEQ_ACC_TRIGS]);
            break;
        }
        case MENU_SENDPC:
            snprintf(name, 12, "SEND NOW");
            snprintf(value, 9, "TURN");
            break;
        case MENU_CTYPE:
            snprintf(name, 12, "CHORD TYPE");
            snprintf(value, 9, "%s", seq_chord_name(tk->chord.type));
            break;
        case MENU_CVOICE:
            snprintf(name, 12, "VOICING");
            snprintf(value, 9, "%s", voicing_names[tk->chord.voicing % SEQ_VOICINGS]);
            break;
        case MENU_CSPREAD:
            snprintf(name, 12, "SPREAD");
            snprintf(value, 9, "%s", spread_names[tk->chord.spread % SEQ_SPREADS]);
            break;
        default:
            snprintf(name, 12, "STRUM");
            if (tk->chord.strum == 0) {
                snprintf(value, 9, "OFF");
            } else {
                snprintf(value, 9, "%d TK", tk->chord.strum);
            }
            break;
        }
        return;
    }
    switch (i) {
    case MENU_GATEV:
        snprintf(name, 12, "GATE V OUT");
        snprintf(value, 9, gate10 ? "10V" : "5V");
        sec = "ANALOG";
        break;
    case MENU_CLOCK:
        snprintf(name, 12, "CLOCK SRC");
        snprintf(value, 9, "%s", clock_names[src]);
        break;
    case MENU_CLKOUT:
        snprintf(name, 12, "CLK OUT PPQ");
        snprintf(value, 9, "%d", clk_ppqn[seq.opts.clk_out]);
        break;
    case MENU_MCLK:
        snprintf(name, 12, "MIDI CLOCK");
        snprintf(value, 9, "%s", mclk_names[seq.opts.midi_clock % 3]);
        break;
    case MENU_MSS:
        snprintf(name, 12, "MIDI START");
        snprintf(value, 9, "%s", seq.opts.start_stop ? "ON" : "OFF");
        break;
    case MENU_COUNTIN: {
        static const char *const ci_names[4] = {"OFF", "1 BAR", "2 BARS", "4 BARS"};
        snprintf(name, 12, "REC COUNT");
        snprintf(value, 9, "%s", ci_names[countin_set & 3]);
        break;
    }
    case MENU_CLICK:
        snprintf(name, 12, "COUNT CLICK");
        snprintf(value, 9, "%s", click_on ? "MIDI 10" : "OFF");
        break;
    case MENU_ASSIGN:
        snprintf(name, 12, "CV/GATE");
        snprintf(value, 9, "OPEN");
        break;
    case MENU_GRID:
        snprintf(name, 12, "GRID MIDI");
        snprintf(value, 9, "OPEN");
        break;
    case MENU_MONOME:
        snprintf(name, 12, "GRID MONOME");
        snprintf(value, 9, "OPEN");
        break;
    case MENU_BLE:
        snprintf(name, 12, "BLUETOOTH");
        snprintf(value, 9, "%s", ble_on ? "ON" : "OFF");
        break;
    case MENU_BLEIO:
        snprintf(name, 12, "BT IN/OUT");
        snprintf(value, 9, "%lu/%lu", (unsigned long)ble_rx_count() % 1000, (unsigned long)ble_tx_count() % 1000);
        break;
    case MENU_CLICKNOTE: {
        char nn[8];
        note_str(nn, click_note);
        snprintf(name, 12, "CLICK NOTE");
        snprintf(value, 9, "%d %s", click_note, nn);
        break;
    }
    case MENU_PADLED:
        snprintf(name, 12, "PAD LEDS");
        snprintf(value, 9, "%d%%", pad_led_pct);
        break;
    case MENU_BTNLED:
        snprintf(name, 12, "BUTTON LED");
        snprintf(value, 9, "%d", btn_led);
        break;
    case MENU_SCREEN:
        snprintf(name, 12, "SCREEN");
        snprintf(value, 9, "%d", screen_level);
        break;
    case MENU_BACKUP:
        snprintf(name, 12, "BACKUP");
        snprintf(value, 9, "%s", backup_on ? "ON" : "OFF");
        break;
    default:
        snprintf(name, 12, "FIRMWARE");
        snprintf(value, 9, "OXIDE2.6");
        break;
    }
    snprintf(section, 12, "%s", sec);
}

/* A bank or program value: OFF (0xFF), then 0-127; turning down from 0 goes back to OFF. */
static uint8_t pc_step(uint8_t v, int d)
{
    if (v > 127) {
        return d > 0 ? 0 : SEQ_PC_OFF;
    }
    int n = v + d;
    return n < 0 ? SEQ_PC_OFF : (uint8_t)(n > 127 ? 127 : n);
}

static void menu_change(int i, int d)
{
    if (i < MENU_GATEV) {
        seq_release_track(&seq, i);     /* no note left hanging on the old channel */
        chan[i] = (uint8_t)clampi(chan[i] + d, 0, 15);
        return;
    }
    seq_track_t *tk = &seq.track[cur];
    if (i >= MENU_STOCH0) {
        seq_stoch_t *st = &tk->stoch;
        switch (i - MENU_STOCH0) {
        case 0: st->density = (uint8_t)clampi(st->density + d * 5, 0, 100); break;
        case 1: st->low = (uint8_t)clampi(st->low + d, 0, 127); break;
        case 2: st->high = (uint8_t)clampi(st->high + d, 0, 127); break;
        case 3: st->weights = (uint8_t)clampi(st->weights + d, 0, SEQ_W_COUNT - 1); break;
        case 4: st->mutate = (uint8_t)clampi(st->mutate + d * 5, 0, 100); break;
        case 5: tk->svel_lo = (uint8_t)clampi(tk->svel_lo + d, 0, 127); break;
        case 6: tk->svel_hi = (uint8_t)clampi(tk->svel_hi + d, 0, 127); break;
        case 7: tk->sgate_lo = (uint8_t)clampi(tk->sgate_lo + d, 0, SEQ_GATE_TICKS_MAX); break;
        default: tk->sgate_hi = (uint8_t)clampi(tk->sgate_hi + d, 0, SEQ_GATE_TICKS_MAX); break;
        }
        return;
    }
    if (i >= MENU_LLVL0) {
        int8_t *tm = &tk->lane_trim[i - MENU_LLVL0];
        *tm = (int8_t)clampi(*tm + d * 5, SEQ_TRIM_MIN, SEQ_TRIM_MAX);
        return;
    }
    if (i >= MENU_LCHAN0) {
        seq_release_track(&seq, cur);           /* the notes end on the channel they started on */
        kbd_release_all();
        uint8_t *lc = &tk->lane_chan[i - MENU_LCHAN0];
        *lc = (uint8_t)clampi(*lc + d, 0, 16);
        return;
    }
    if (i >= MENU_LANE0) {
        uint8_t *ln = &tk->lane_note[i - MENU_LANE0];
        seq_release_track(&seq, cur);
        *ln = (uint8_t)clampi(*ln + d, 0, 127);
        return;
    }
    switch (i) {
    case MENU_MODE:
        seq_release_track(&seq, cur);   /* nothing left sounding in the old mode */
        tk->mode = (uint8_t)clampi(tk->mode + d, 0, SEQ_MODE_COUNT - 1);
        euclid_mode = false;
        break;
    case MENU_ARPLEN:
        tk->arp.len = (uint8_t)clampi(tk->arp.len + d, 0, SEQ_ARP_LEN_NEXT);
        break;
    case MENU_ARPGATE:
        tk->arp.gate = (uint8_t)clampi(tk->arp.gate + d * 5, 10, 100);
        break;
    case MENU_DIV:
        tk->div = (uint8_t)clampi(tk->div + d, 0, SEQ_DIVS - 1);
        break;
    case MENU_CLKOUT:
        seq.opts.clk_out = (uint8_t)clampi(seq.opts.clk_out + d, 0, SEQ_CLK_OUTS - 1);
        break;
    case MENU_MCLK:
        seq.opts.midi_clock = (uint8_t)clampi(seq.opts.midi_clock + d, 0, 2);
        break;
    case MENU_MSS:
        seq.opts.start_stop = d > 0;
        break;
    case MENU_LFOCC:
        tk->lfo.cc = (uint8_t)clampi(tk->lfo.cc + d, 0, 127);
        tk->lfo_cc = -1;
        break;
    case MENU_HUMT:
        tk->hum_time = (uint8_t)clampi(tk->hum_time + d * 5, 0, 100);
        break;
    case MENU_HUMV:
        tk->hum_vel = (uint8_t)clampi(tk->hum_vel + d * 5, 0, 100);
        break;
    case MENU_TSWING:                           /* 49 stands for "global", then 50-75 % */
        tk->swing = (uint8_t)clampi((tk->swing >= 50 ? tk->swing : 49) + d, 49, 75);
        tk->swing = tk->swing < 50 ? 0 : tk->swing;
        break;
    case MENU_CVMODE:
        tk->cv_mode = (uint8_t)clampi(tk->cv_mode + d, 0, SEQ_CV_MODES - 1);
        cv_refresh_all();                       /* back to carrying the pitch, or the LFO / lock */
        break;
    case MENU_LOCKCC:
        tk->lock_cc = (uint8_t)clampi(tk->lock_cc + d, 0, 127);
        break;
    case MENU_BMSB:
        tk->bank_msb = pc_step(tk->bank_msb, d);
        break;
    case MENU_BLSB:
        tk->bank_lsb = pc_step(tk->bank_lsb, d);
        break;
    case MENU_PROG:
        tk->program = pc_step(tk->program, d);
        break;
    case MENU_COLOR:
        tcol[cur] = (uint8_t)clampi(tcol[cur] + d, 0, COLOR_COUNT);
        apply_track_colors();
        break;
    case MENU_HARM: {                           /* 0 = off, else the track whose last notes this one's notes snap to (not itself) */
        int h = clampi(tk->harm + d, 0, SEQ_TRACKS);
        if (h == cur + 1) {
            h = clampi(h + (d > 0 ? 1 : -1), 0, SEQ_TRACKS);
        }
        tk->harm = (uint8_t)h;
        break;
    }
    case MENU_ACCHI:
        tk->accum.hi = (int8_t)clampi(tk->accum.hi + d, 0, SEQ_ACC_MAX);
        break;
    case MENU_ACCLO:
        tk->accum.lo = (int8_t)clampi(tk->accum.lo + d, -SEQ_ACC_MAX, 0);
        break;
    case MENU_ACCMODE:
        tk->accum.mode = (uint8_t)clampi(tk->accum.mode + d, 0, SEQ_ACC_MODES - 1);
        break;
    case MENU_ACCTRIG:
        tk->accum.trig = (uint8_t)clampi(tk->accum.trig + d, 0, SEQ_ACC_TRIGS - 1);
        break;
    case MENU_SENDPC:                           /* send this track's bank and program right now */
        send_program(chan[cur], tk);
        set_status(tk->bank_msb > 127 && tk->bank_lsb > 127 && tk->program > 127 ? "NOTHING SET" : "SENT");
        break;
    case MENU_CTYPE:
        seq_release_track(&seq, cur);
        tk->chord.type = (uint8_t)clampi(tk->chord.type + d, 0, SEQ_CHORD_TYPES - 1);
        break;
    case MENU_CVOICE:
        tk->chord.voicing = (uint8_t)clampi(tk->chord.voicing + d, 0, SEQ_VOICINGS - 1);
        break;
    case MENU_CSPREAD:
        tk->chord.spread = (uint8_t)clampi(tk->chord.spread + d, 0, SEQ_SPREADS - 1);
        break;
    case MENU_CSTRUM:
        tk->chord.strum = (uint8_t)clampi(tk->chord.strum + d, 0, SEQ_STRUM_MAX);
        break;
    case MENU_GATEV:
        if (d > 0 && !gate10) {
            confirm = CONFIRM_GATE10;   /* 10 V can hurt some gear: ask first */
        } else if (d < 0) {
            gate10 = false;
            apply_config();
        }
        break;
    case MENU_CLOCK:
        set_clock_source((clock_src_t)clampi((int)src + d, 0, CLK_COUNT - 1));
        break;
    case MENU_COUNTIN:
        countin_set = (uint8_t)clampi(countin_set + d, 0, 3);
        break;
    case MENU_CLICK:
        click_on = d > 0;
        break;
    case MENU_BLE:
        ble_on = d > 0;
        ble_set(ble_on ? BLE_BAUD : 0);
        break;
    case MENU_BLEIO:
        break;
    case MENU_GRID:                             /* turn it: the Grid page */
        menu_open = false;
        grid_open = true;
        memset(grid_led, 0, sizeof(grid_led));
        kbd_release_all();
        held.valid = false;
        set_status("GRID: CH16");
        break;
    case MENU_MONOME:                           /* turn it: the Grid page as a monome grid on a USB serial port */
        menu_open = false;
        grid_open = true;
        grid_serial = true;
        grid_rx = grid_tx = 0;
        mext_init(&grid_mext, "OXIDE2.6");
        kbd_release_all();
        held.valid = false;
        monome_usb_enable(true);
        set_status("MONOME GRID");
        break;
    case MENU_ASSIGN:                           /* turn it: the CV / gate assignment page */
        menu_open = false;
        asg_open = true;
        kbd_release_all();
        held.valid = false;
        set_status("CV/GATE ASSIGN");
        break;
    case MENU_CLICKNOTE: {
        uint8_t nn = (uint8_t)clampi(click_note + d, 0, 127);
        if (click_audition_off_ms) {            /* cut the one still sounding */
            midi_send3(0x89, click_note, 0);
        }
        click_note = nn;
        midi_send3(0x99, click_note, 110);      /* hear it now, to pick the instrument */
        click_audition_off_ms = system_millis() + 120;
        break;
    }
    case MENU_PADLED:
        pad_led_pct = (uint8_t)clampi(pad_led_pct + d * 10, 10, 100);
        break;
    case MENU_BTNLED:
        btn_led = (uint8_t)clampi(btn_led + d, 0, 7);
        apply_config();
        break;
    case MENU_SCREEN:
        screen_level = (uint8_t)clampi(screen_level + d, 1, 16);
        apply_config();
        break;
    case MENU_BACKUP:
        backup_on = d > 0;
        set_status(backup_on ? "USE THE INSTALLER" : "BACKUP OFF");
        break;
    default:
        break;
    }
}

static void clear_track(void);
static void duplicate_page(void);

static void confirm_yes(void)
{
    confirm_t c = confirm;
    confirm = CONFIRM_NONE;
    switch (c) {
    case CONFIRM_CLEAR:
        clear_track();
        break;
    case CONFIRM_LOAD:
        seq_release_all(&seq);
        if (load_slot(proj_sel, false)) {
            proj_mode = PROJ_NONE;
        }
        break;
    case CONFIRM_OVERWRITE:
        project_save_now();
        break;
    case CONFIRM_DELETE:
        project_delete_now();
        break;
    case CONFIRM_GATE10:
        gate10 = true;
        apply_config();
        break;
    case CONFIRM_DUPLICATE:
        duplicate_page();
        break;
    default:
        break;
    }
}

/* ---------------------------------------------------------------- editing */

/* Call just before changing the selected track's notes or matrices: Undo brings this state back. */
static void snapshot(void)
{
    undo_record(&history, &seq, cur);
}

/* For a stream of small changes (turning an encoder): one level per burst, not one per click. */
static int last_cur_for_burst = -1;

static void snapshot_burst(int what)
{
    static int last_what = -1;
    static uint32_t last_ms;
    uint32_t now = system_millis();
    if (what != last_what || cur != last_cur_for_burst || now - last_ms > 800) {
        snapshot();
    }
    last_what = what;
    last_cur_for_burst = cur;
    last_ms = now;
}

static void audition_on(int x, int y, int note)
{
    if (running || !preview) {          /* only what we start is stopped again */
        return;
    }
    audition[y * PADS_COLUMNS + x] = (int8_t)note;
    out_note_on(NULL, cur, (uint8_t)note, cur_pat()->def_vel);
}

static void audition_off(int x, int y)
{
    int8_t *a = &audition[y * PADS_COLUMNS + x];
    if (*a >= 0) {
        out_note_off(NULL, cur, (uint8_t)*a);
    }
    *a = -1;
}

/*
 * ---- keyboard view. The layout decides what the pad at (x, y) plays (y = 0 is the top row):
 *  SCALE      scale degree base + x + 3 per row up (rows are thirds)
 *  CHROM      every semitone: +1 per pad, +5 (a fourth) per row up, like a guitar or a Linnstrument
 *  PIANO      pairs of rows: the lower row of a pair holds the white keys (16 of them), the upper row the black keys
 *             above them; every pair is an octave higher. It starts on the C at or below the bottom pad
 *  SCALE OCT  scale degree base + x + one octave of the scale per row up
 */
static const char *const kbd_layout_names[KL_COUNT] = {"SCALE", "CHROMATIC", "PIANO", "SCALE OCT"};

static int kbd_degree(int x, int y)
{
    int row = PADS_ROWS - 1 - y;
    return base_deg + x + (kbd_layout == KL_SCALE_OCT ? scales[scale_i].count : 3) * row;
}

/* The note a keyboard pad plays, or -1 for a pad that plays nothing. *black is set for a black piano key. */
static int kbd_note(int x, int y, bool *black)
{
    static const uint8_t white[7] = {0, 2, 4, 5, 7, 9, 11};
    int row = PADS_ROWS - 1 - y, n;
    if (black) {
        *black = false;
    }
    if (kbd_layout == KL_CHROM) {
        n = deg_note(base_deg) + x + 5 * row;
    } else if (kbd_layout == KL_PIANO) {
        int c = deg_note(base_deg) / 12 * 12 + 12 * (row / 2);
        if (row % 2 == 0) {
            n = c + (x / 7) * 12 + white[x % 7];
        } else {
            int w = x % 7;                              /* a black key sits above the white key's right edge */
            if (w == 2 || w == 6) {
                return -1;                              /* no black key after E and B */
            }
            n = c + (x / 7) * 12 + white[w] + 1;
            if (black) {
                *black = true;
            }
        }
    } else {
        n = deg_note(kbd_degree(x, y));
    }
    return n < 0 || n > 127 ? -1 : n;
}

static int kbd_pad_notes(int x, int y, uint8_t out[SEQ_POLY])
{
    const seq_track_t *tr = &seq.track[cur];
    if (tr->mode == SEQ_MODE_MULTI) {                   /* a drum pad per row */
        out[0] = tr->lane_note[PADS_ROWS - 1 - y];
        return 1;
    }
    int n = kbd_note(x, y, NULL);
    if (n < 0) {
        return 0;
    }
    if (tr->mode == SEQ_MODE_CHORD) {                   /* the whole chord, no strum */
        return seq_chord_notes((uint8_t)n, &tr->chord, out);
    }
    out[0] = (uint8_t)n;
    return 1;
}

static void kbd_release_pad(kbd_pad_t *k)
{
    for (int i = 0; i < k->n; i++) {
        if (k->arp) {
            seq_live_remove(&seq, k->track, k->note[i]);        /* the arp stops playing it */
        } else {
            out_note_off(NULL, k->track, k->note[i]);
        }
    }
    k->n = 0;
    k->latched = false;
    k->arp = false;
}

static void kbd_release_all(void)
{
    for (int y = 0; y < PADS_ROWS; y++) {
        for (int x = 0; x < PADS_COLUMNS; x++) {
            kbd_release_pad(&kbd[y][x]);
            kbd[y][x].down = false;
        }
    }
}

/* Leave what Hold keeps latched, let go of the rest. */
static void kbd_release_loose(void)
{
    for (int y = 0; y < PADS_ROWS; y++) {
        for (int x = 0; x < PADS_COLUMNS; x++) {
            if (!kbd[y][x].latched) {
                kbd_release_pad(&kbd[y][x]);
            }
            kbd[y][x].down = false;
        }
    }
}

static void kbd_release_latched(void)
{
    for (int y = 0; y < PADS_ROWS; y++) {
        for (int x = 0; x < PADS_COLUMNS; x++) {
            if (kbd[y][x].latched) {
                kbd_release_pad(&kbd[y][x]);
            }
        }
    }
}

/* ---- recording */
typedef struct { bool on, new_step; int16_t step; uint8_t track; uint32_t start; } rec_hold_t;
static rec_hold_t rec_pad[PADS_ROWS][PADS_COLUMNS], rec_key[128];

static uint32_t now_ticks(void) { return seq.slot * SEQ_STEP_TICKS + seq.phase; }

/* Recording is live: armed, the transport runs and the count-in (if any) is over. */
static bool rec_live(void)
{
    return rec_armed && running && countin_left == 0 && (rec_hold_until == 0 || now_ticks() >= rec_hold_until);
}

/* The step a note played now belongs to: the one that is playing, or the next if the note is in its second half. */
static int rec_target_step(void)
{
    const seq_track_t *tk = &seq.track[cur];
    int len = tk->pat.length;
    int pos = tk->ppos < 0 ? 0 : tk->ppos >= len ? len - 1 : tk->ppos;
    int period = seq_div_period(tk->div);
    if ((int)(now_ticks() % (uint32_t)period) * 2 >= period) {
        if (tk->pat.dir == SEQ_FWD) {
            pos = (pos + 1) % len;
        } else if (tk->pat.dir == SEQ_REV) {
            pos = (pos + len - 1) % len;
        }
    }
    return pos;
}

static void rec_begin(rec_hold_t *h, int value)
{
    if (!rec_live() || matrix_track() || layered_track() || value < 0 || value > 127) {
        return;
    }
    int mode = seq.track[cur].mode;
    int step = rec_target_step();
    seq_pattern_t *p = cur_pat();
    seq_step_t *st = &p->steps[step];
    uint8_t cur_notes[SEQ_POLY];
    bool same = (mode == SEQ_MODE_POLY || mode == SEQ_MODE_MULTI)
                    ? seq_step_find(st, (uint8_t)value) >= 0
                    : seq_step_notes(st, mode, cur_notes) == 1 && cur_notes[0] == value;
    bool was_empty = seq_step_empty(st);
    if (!same) {
        snapshot_burst(5);                      /* a take is one undo level while the notes keep coming */
        if (seq_step_put(p, mode, step, (uint8_t)value) == 0) {
            return;                             /* a full step */
        }
    }
    *h = (rec_hold_t){true, was_empty && !same, (int16_t)step, (uint8_t)cur, now_ticks()};
}

/* The note ends: a new step takes the length the key was held for. */
static void rec_end(rec_hold_t *h)
{
    if (!h->on) {
        return;
    }
    h->on = false;
    if (h->new_step && running && h->track == cur && !multi_track()) {
        int ticks = (int)(now_ticks() - h->start);
        seq.track[cur].pat.steps[h->step].gate = seq_gate_from_ticks(ticks < 6 ? 6 : ticks, seq_div_period(seq.track[cur].div));
    }
}

static void rec_midi(const uint8_t *d)
{
    if ((d[0] & 0x0F) != chan[cur]) {
        return;
    }
    int status = d[0] & 0xF0, note = d[1] & 0x7F;
    if (status == 0x90 && d[2] > 0) {
        int value = note;
        if (multi_track()) {                    /* a drum key: the lane that has this note */
            value = -1;
            for (int l = 0; l < SEQ_LANES; l++) {
                if (seq.track[cur].lane_note[l] == note) {
                    value = l;
                    break;
                }
            }
        }
        rec_begin(&rec_key[note], value);
    } else {
        rec_end(&rec_key[note]);
    }
}

static void kbd_pad(const control_event_t *e)
{
    kbd_pad_t *k = &kbd[e->y][e->x];
    if (!e->pressed) {
        rec_end(&rec_pad[e->y][e->x]);
        bool had = k->down;
        k->down = false;
        if (had && k->n) {
            if (hold_on) {
                k->latched = true;              /* stays on until tapped again (or replaced) */
            } else {
                kbd_release_pad(k);
            }
        }
        return;
    }
    if (k->n && k->latched) {                   /* a second tap turns a latched note off */
        kbd_release_pad(k);
        k->down = true;
        return;
    }
    uint8_t notes[SEQ_POLY];
    int n = kbd_pad_notes(e->x, e->y, notes);
    if (n <= 0) {
        return;
    }
    if (hold_on && seq.track[cur].mode == SEQ_MODE_CHORD) {
        kbd_release_latched();                  /* a chord replaces the last one */
    }
    k->track = (uint8_t)cur;
    k->n = (uint8_t)n;
    memcpy(k->note, notes, (size_t)n);
    k->down = true;
    k->latched = false;
    k->arp = running && seq_arp_applies(&seq.track[cur]);      /* the arp needs the clock */
    for (int i = 0; i < n; i++) {
        if (k->arp) {
            seq_live_add(&seq, cur, notes[i], cur_pat()->def_vel);
        } else {
            out_note_on(NULL, cur, notes[i], cur_pat()->def_vel);
        }
    }
    rec_begin(&rec_pad[e->y][e->x], multi_track() ? PADS_ROWS - 1 - e->y : kbd_note(e->x, e->y, NULL));
}

static int root_note(void) { return clampi(deg_note(base_deg), 0, 127); }   /* bottom pad */

/* What the encoders are editing: the track's rhythm, or the selected lane's in Multi. */
static euclid_state_t *euclid_cur(void)
{
    return multi_track() ? &eul[cur][eu_lane[cur]] : &eu[cur];
}

/* Multi: pick a lane. Nothing is written; unless its last rhythm is still there, start from its hit count. */
static void euclid_select_lane(int lane)
{
    eu_lane[cur] = (uint8_t)lane;
    eu_undo_taken = false;
    euclid_state_t *s = &eul[cur][lane];
    const seq_pattern_t *p = view_pat(false);
    bool hits[EUCLID_MAX_STEPS];
    if (s->steps == 0) {
        s->steps = 16;
    }
    euclid_pattern(hits, s->steps, s->hits, s->rot);
    bool same = true;
    int count = 0;
    for (int i = 0; i < p->length; i++) {
        bool has = false;
        for (int n = 0; n < SEQ_POLY; n++) {
            has |= p->steps[i].note[n] == lane;
        }
        same &= has == hits[i % s->steps];
        count += has && i < s->steps;
    }
    if (!same) {
        s->hits = (uint8_t)count;
        s->rot = 0;
    }
}

/* Replace the selected track's notes (Multi: the selected lane) with the Euclidean pattern. */
static void euclid_apply(void)
{
    seq_pattern_t *p = cur_pat();
    euclid_state_t *s = euclid_cur();
    bool hits[EUCLID_MAX_STEPS];
    euclid_pattern(hits, s->steps, s->hits, s->rot);
    seq_release_track(&seq, cur);
    if (multi_track()) {
        if (!eu_undo_taken) {
            snapshot();
            eu_undo_taken = true;
        }
        seq_lane_rhythm(cur_pat(), eu_lane[cur], hits, s->steps);
        return;
    }
    for (int i = 0; i < p->length; i++) {
        seq_step_t *st = &p->steps[i];
        memset(st->note, SEQ_NOTE_NONE, SEQ_POLY);
        if (hits[i % s->steps]) {
            st->note[0] = s->note;
            st->vel = p->def_vel;
            st->gate = p->def_gate;
            st->prob = 100;
        }
    }
}

/* Entering the mode: pitch = the track's first note, or the scale root. */
static void euclid_enter(void)
{
    if (multi_track()) {                /* nothing changes until an encoder is turned */
        euclid_mode = true;
        held.valid = false;
        euclid_select_lane(eu_lane[cur]);
        return;
    }
    euclid_state_t *s = &eu[cur];
    if (s->steps == 0) {
        s->hits = 4;
        s->steps = 16;
        s->rot = 0;
        s->note = 0xFF;
    }
    if (s->note > 127) {
        const seq_pattern_t *p = view_pat(false);
        for (int i = 0; i < p->length && s->note > 127; i++) {
            for (int n = 0; n < SEQ_POLY; n++) {
                if (p->steps[i].note[n] != SEQ_NOTE_NONE) {
                    s->note = p->steps[i].note[n];
                    break;
                }
            }
        }
        if (s->note > 127) {
            s->note = (uint8_t)clampi(root_note(), 0, 127);
        }
    }
    snapshot();                 /* Undo brings the old notes back */
    euclid_mode = true;
    euclid_apply();
}

/* Pads currently down, for the range fill: two pads of one row held together. */
static bool pad_down[PADS_ROWS][PADS_COLUMNS];
static bool pad_used[PADS_ROWS][PADS_COLUMNS];      /* took part in a fill: no toggle on release */

/* The row has another pad held: fill (or clear) every step between them with that row's note. */
static bool try_range_fill(int x, int y)
{
    int lo = x, hi = x;
    for (int i = 0; i < PADS_COLUMNS; i++) {
        if (pad_down[y][i]) {
            lo = i < lo ? i : lo;
            hi = i > hi ? i : hi;
        }
    }
    if (lo == hi) {
        return false;
    }
    for (int i = lo; i <= hi; i++) {            /* every pad of this gesture is "used" */
        if (pad_down[y][i]) {
            pad_used[y][i] = true;
        }
    }
    pad_used[y][x] = true;
    held.valid = false;

    int note = row_note(y);
    int a = page * 16 + lo, b = page * 16 + hi;
    if (note < 0 || b >= cur_pat()->length) {
        return true;
    }
    seq_pattern_t probe = *cur_pat();
    bool removed;
    int n = seq_range_fill_mode(&probe, seq.track[cur].mode, a, b, (uint8_t)note, &removed);
    if (n > 0) {
        snapshot();
        *cur_pat() = probe;
        char msg[24];
        snprintf(msg, sizeof(msg), "%s %d-%d", removed ? "CLEARED" : "FILLED", a + 1, b + 1);
        set_status(msg);
    }
    return true;
}

/* ------------------------------------------------------------ arranger */

static int arr_rows(void) { return 1 + seq.song.len + (seq.song.len < SEQ_SONG_MAX ? 1 : 0); }

static seq_song_entry_t *arr_entry(void)
{
    int i = arr_sel - 1;
    return i >= 0 && i < seq.song.len ? &seq.song.e[i] : NULL;
}

static void arr_song_on(bool on)
{
    if (on == (seq.song.on != 0)) {
        return;
    }
    seq.song.on = on;
    if (on) {
        seq_song_restart(&seq);                 /* it begins with the first section on the next bar */
    }
    set_status(!on ? "SONG OFF" : seq.song.len ? "SONG ON" : "SONG ON - ADD SECTIONS");
}

static void arr_button(button_t b, bool shift)
{
    seq_song_entry_t *e = arr_entry();
    switch (b) {
    case BTN_PLAY:  transport_start(shift); break;
    case BTN_STOP:  transport_stop(); break;
    case BTN_BACK:
    case BTN_ARRANGER:
        arr_open = false;
        break;
    case BTN_ENC1:
        if (arr_sel == 0) {
            arr_song_on(!seq.song.on);
        } else if (arr_sel > seq.song.len && seq.song.len < SEQ_SONG_MAX) {     /* "add": a copy of the last section */
            seq.song.e[seq.song.len] = seq.song.len ? seq.song.e[seq.song.len - 1]
                                                    : (seq_song_entry_t){0, 4, SEQ_SONG_ALL, 0, 0};
            seq.song.e[seq.song.len].jump = 0;
            seq.song.len++;
            arr_sel = seq.song.len;
        }
        break;
    case BTN_COPY:                              /* duplicate the section after itself */
        if (e && seq.song.len < SEQ_SONG_MAX) {
            int i = arr_sel - 1;
            memmove(&seq.song.e[i + 2], &seq.song.e[i + 1], (size_t)(seq.song.len - i - 1) * sizeof(seq.song.e[0]));
            seq.song.e[i + 1] = *e;
            seq.song.e[i + 1].jump = 0;
            seq.song.len++;
            arr_sel++;
        }
        break;
    case BTN_INIT:                              /* delete the section */
        if (e) {
            int i = arr_sel - 1;
            memmove(&seq.song.e[i], &seq.song.e[i + 1], (size_t)(seq.song.len - i - 1) * sizeof(seq.song.e[0]));
            seq.song.len--;
            for (int k = 0; k < seq.song.len; k++) {        /* a jump to the removed section goes back to "next", later targets move up */
                uint8_t *j = &seq.song.e[k].jump;
                *j = *j == i + 1 ? 0 : *j > i + 1 ? (uint8_t)(*j - 1) : *j;
            }
            arr_sel = clampi(arr_sel, 0, arr_rows() - 1);
        } else {
            set_status("SELECT A SECTION");
        }
        break;
    default:
        break;
    }
}

static void arr_encoders(void)
{
    int d;
    if ((d = enc_read(0)) != 0) {               /* encoder 1: the row */
        arr_sel = clampi(arr_sel + d, 0, arr_rows() - 1);
    }
    seq_song_entry_t *e = arr_entry();
    bool shift = button_pressed(BTN_SHIFT);
    if ((d = enc_read(1)) != 0) {               /* encoder 2: the page the section plays (or the song on/off) */
        if (arr_sel == 0) {
            arr_song_on(d > 0);
        } else if (e && shift) {                /* Shift: its transpose, -12 to +12 semitones */
            e->transpose = (int8_t)clampi(e->transpose + d, -12, 12);
        } else if (e && button_pressed(BTN_MOD)) {      /* Mod: its pattern (0 = leave as it is) */
            e->pat1 = (uint8_t)clampi(e->pat1 + d, 0, SEQ_PATTERNS);
        } else if (e) {
            e->page = (uint8_t)clampi(e->page + d, 0, SEQ_SONG_ALL);
        }
    }
    if ((d = enc_read(2)) != 0) {               /* encoder 3: how many bars it lasts */
        if (arr_sel == 0) {
            seq.song.once = d > 0;              /* the song loops, or plays once and stops */
        } else if (e && shift) {                /* Shift: where it goes when it ends (0 = the next section) */
            e->jump = (uint8_t)clampi(e->jump + d, 0, seq.song.len);
        } else if (e) {
            e->bars = (uint8_t)clampi(e->bars + d, 1, 32);
        }
    }
    if ((d = enc_read(3)) != 0 && e) {          /* encoder 4: move it up or down the list */
        int i = arr_sel - 1, j = i + (d > 0 ? 1 : -1);
        if (j >= 0 && j < seq.song.len) {
            seq_song_entry_t tmp = seq.song.e[i];
            seq.song.e[i] = seq.song.e[j];
            seq.song.e[j] = tmp;
            arr_sel = j + 1;
        }
    }
}

static void arr_pad(const control_event_t *e)
{
    seq_song_entry_t *en = arr_entry();
    if (!e->pressed || !en) {
        return;
    }
    if (e->y == PADS_ROWS - 1) {                /* the bottom row: the pattern this section plays (tap it again for "leave as is") */
        en->pat1 = en->pat1 == e->x + 1 ? 0 : (uint8_t)(e->x + 1);
        char msg[24];
        if (en->pat1) {
            snprintf(msg, sizeof(msg), "SECTION %d: PATTERN %d", arr_sel, en->pat1);
        } else {
            snprintf(msg, sizeof(msg), "SECTION %d: KEEP PATTERN", arr_sel);
        }
        set_status(msg);
        return;
    }
    if (e->x < SEQ_TRACKS) {                    /* a column per track: muted in this section */
        en->mutes ^= (uint8_t)(1u << e->x);
    } else if (e->x <= 11) {                    /* the page it plays: 1-4 */
        en->page = (uint8_t)(e->x - 8);
    } else if (e->x == 12) {
        en->page = SEQ_SONG_ALL;
    }
}

/* The pattern page: tap a pad of the bottom row to play that pattern; hold Copy and tap to copy the current pattern there;
 * hold Init and tap to empty it. Overwriting or emptying a pattern that holds notes asks for a second tap. */

static void pat_changed(void)
{
    undo_clear(&history);               /* the history is of the pattern that was there */
    held.valid = false;
    pat_gen_seen = seq.pattern_gen;
    page = clampi(page, 0, (cur_pat()->length - 1) / 16);
}

static void pat_pad(const control_event_t *e)
{
    if (!e->pressed || e->y != PADS_ROWS - 1) {
        return;
    }
    int n = e->x;
    char msg[24];
    int act = button_pressed(BTN_COPY) ? 1 : button_pressed(BTN_PASTE) ? 3 : button_pressed(BTN_INIT) ? 2 : 0;
    if (act == 0) {
        pat_arm_n = -1;
        if (n == seq.pattern) {
            snprintf(msg, sizeof(msg), "PATTERN %d", n + 1);
        } else if (seq_pattern_select(&seq, n)) {
            pat_changed();
            snprintf(msg, sizeof(msg), "PATTERN %d%s", n + 1, seq_pattern_used(&seq, n) ? "" : " (EMPTY)");
        } else {
            snprintf(msg, sizeof(msg), "PATTERN MEMORY FULL");
        }
        set_status(msg);
        return;
    }
    if (act == 1) {                             /* Copy + a pattern: remember it */
        pat_arm_n = -1;
        pat_clip = n;
        snprintf(msg, sizeof(msg), "PATTERN %d COPIED", n + 1);
        set_status(msg);
        return;
    }
    bool used = seq_pattern_used(&seq, n);
    bool armed = pat_arm_n == n && pat_arm_act == act && (int32_t)(pat_arm_until - system_millis()) > 0;
    if (act == 3 && pat_clip < 0) {
        set_status("COPY A PATTERN FIRST");
        return;
    }
    if (act == 3 && n == pat_clip) {
        set_status("THAT IS THE COPIED ONE");
        return;
    }
    if (used && !armed) {
        pat_arm_n = n;
        pat_arm_act = act;
        pat_arm_until = system_millis() + 2500;
        snprintf(msg, sizeof(msg), "%s %d: TAP AGAIN", act == 3 ? "OVERWRITE" : "EMPTY", n + 1);
        set_status(msg);
        return;
    }
    pat_arm_n = -1;
    if (act == 3) {
        if (seq_pattern_copy(&seq, pat_clip, n)) {
            snprintf(msg, sizeof(msg), "PASTED TO PATTERN %d", n + 1);
        } else {
            snprintf(msg, sizeof(msg), "PATTERN MEMORY FULL");
        }
    } else {
        seq_pattern_wipe(&seq, n);
        snprintf(msg, sizeof(msg), "PATTERN %d EMPTIED", n + 1);
    }
    pat_changed();
    set_status(msg);
}

/*
 * The modulation page (Step/Chord button): the four lanes of the selected track. The pads draw the lane as a bar graph, 16 steps
 * at a time (Left/Right turn the page). Enc 1 picks a parameter, Enc 2 changes it (Shift: bigger steps), Enc 3 picks the lane
 * (push: mute it), Enc 4 is the live knob: it sets the lane's value now, and with Rec armed it also writes it into the step the lane is on.
 */
enum { MP_TYPE, MP_CC, MP_MIN, MP_MAX, MP_SMOOTH, MP_CV, MP_LEN, MP_SPEED, MP_T1, MP_A1, MP_O1, MP_T2, MP_A2, MP_O2, MP_COUNT };

static int mod_ids(int ids[MP_COUNT])
{
    const seq_mroute_t *r = &seq.track[cur].mroute[mod_lane];
    int n = 0;
    for (int i = 0; i < MP_COUNT; i++) {
        if ((i == MP_CC && r->type != SEQ_MT_CC) || (i == MP_SMOOTH && r->type == SEQ_MT_PROG) ||
            ((i == MP_A1 || i == MP_O1) && r->d[0].target == SEQ_MD_OFF) ||
            ((i == MP_A2 || i == MP_O2) && r->d[1].target == SEQ_MD_OFF)) {
            continue;
        }
        ids[n++] = i;
    }
    return n;
}

static void mod_change(int id, int d)
{
    seq_track_t *tk = &seq.track[cur];
    seq_mroute_t *r = &tk->mroute[mod_lane];
    seq_mdata_t *md = &tk->mdata[mod_lane];
    int big = button_pressed(BTN_SHIFT) ? 8 : 1;
    switch (id) {
    case MP_TYPE:   r->type = (uint8_t)clampi(r->type + d, 0, SEQ_MT_TYPES - 1); tk->mlast[mod_lane] = -1; break;
    case MP_CC:     r->cc = (uint8_t)clampi(r->cc + d * big, 0, 127); tk->mlast[mod_lane] = -1; break;
    case MP_MIN:    r->min = (uint8_t)clampi(r->min + d * big, 0, 127); tk->mlast[mod_lane] = -1; break;
    case MP_MAX:    r->max = (uint8_t)clampi(r->max + d * big, 0, 127); tk->mlast[mod_lane] = -1; break;
    case MP_SMOOTH: r->smooth = d > 0; break;
    case MP_CV:     r->cv = (uint8_t)clampi(r->cv + d, 0, SEQ_TRACKS); break;
    case MP_LEN:
        md->len = (uint8_t)clampi(md->len + d * big, 1, SEQ_MOD_STEPS);
        mod_page = clampi(mod_page, 0, (md->len - 1) / 16);
        break;
    case MP_SPEED:  md->div = (uint8_t)clampi(md->div + d, 0, SEQ_DIVS - 1); break;
    case MP_T1:     r->d[0].target = (uint8_t)clampi(r->d[0].target + d, 0, SEQ_MD_COUNT - 1); break;
    case MP_A1:     r->d[0].amount = (int8_t)clampi(r->d[0].amount + d * big, -100, 100); break;
    case MP_O1:     r->d[0].offset = (int8_t)clampi(r->d[0].offset + d * big, -100, 100); break;
    case MP_T2:     r->d[1].target = (uint8_t)clampi(r->d[1].target + d, 0, SEQ_MD_COUNT - 1); break;
    case MP_A2:     r->d[1].amount = (int8_t)clampi(r->d[1].amount + d * big, -100, 100); break;
    case MP_O2:     r->d[1].offset = (int8_t)clampi(r->d[1].offset + d * big, -100, 100); break;
    default: break;
    }
}

static void mod_text(int id, char *name, size_t nn, char *val, size_t nv)
{
    const seq_track_t *tk = &seq.track[cur];
    const seq_mroute_t *r = &tk->mroute[mod_lane];
    const seq_mdata_t *md = &tk->mdata[mod_lane];
    static const char *const names[MP_COUNT] = {"SEND AS", "CC NUMBER", "MIN", "MAX", "SMOOTH", "TO CV OUT", "LENGTH", "SPEED",
                                                "DEST 1", "  AMOUNT", "  OFFSET", "DEST 2", "  AMOUNT", "  OFFSET"};
    snprintf(name, nn, "%s", names[id]);
    switch (id) {
    case MP_TYPE:   snprintf(val, nv, "%s", seq_mod_type_name(r->type)); break;
    case MP_CC:     snprintf(val, nv, "%d", r->cc); break;
    case MP_MIN:    snprintf(val, nv, "%d", r->min); break;
    case MP_MAX:    snprintf(val, nv, "%d", r->max); break;
    case MP_SMOOTH: snprintf(val, nv, "%s", r->smooth ? "ON" : "OFF"); break;
    case MP_CV:     snprintf(val, nv, r->cv ? "CV%d" : "OFF", r->cv); break;
    case MP_LEN:    snprintf(val, nv, "%d", md->len); break;
    case MP_SPEED:  snprintf(val, nv, "%s", seq_div_name(md->div)); break;
    case MP_T1:     snprintf(val, nv, "%s", seq_mod_target_name(r->d[0].target)); break;
    case MP_A1:     snprintf(val, nv, "%+d%%", r->d[0].amount); break;
    case MP_O1:     snprintf(val, nv, "%+d%%", r->d[0].offset); break;
    case MP_T2:     snprintf(val, nv, "%s", seq_mod_target_name(r->d[1].target)); break;
    case MP_A2:     snprintf(val, nv, "%+d%%", r->d[1].amount); break;
    default:        snprintf(val, nv, "%+d%%", r->d[1].offset); break;
    }
}

static void mod_encoders(void)
{
    int ids[MP_COUNT];
    int rows = mod_ids(ids);
    mod_sel = clampi(mod_sel + enc_read(0), 0, rows - 1);
    int d = enc_read(1);
    if (d != 0) {
        mod_change(ids[mod_sel], d);
        rows = mod_ids(ids);                    /* a type or a destination changes which rows there are */
        mod_sel = clampi(mod_sel, 0, rows - 1);
    }
    if ((d = enc_read(2)) != 0) {
        mod_lane = clampi(mod_lane + d, 0, SEQ_MODL - 1);
        rows = mod_ids(ids);
        mod_sel = clampi(mod_sel, 0, rows - 1);
        mod_page = clampi(mod_page, 0, (seq.track[cur].mdata[mod_lane].len - 1) / 16);
    }
    if ((d = enc_read(3)) != 0) {               /* the live knob */
        seq_track_t *tk = &seq.track[cur];
        int pos = seq_mod_pos(&seq, cur, mod_lane);
        int now = tk->mlive[mod_lane] >= 0 && tk->mlive_step[mod_lane] == pos ? tk->mlive[mod_lane] : tk->mdata[mod_lane].val[pos];
        now = clampi(now + d * (button_pressed(BTN_SHIFT) ? 8 : 2), 0, 127);
        seq_mod_live(&seq, cur, mod_lane, now);
        if (rec_live()) {
            tk->mdata[mod_lane].val[pos] = (uint8_t)now;
        }
        char msg[24];
        snprintf(msg, sizeof(msg), "L%d %d%s", mod_lane + 1, now, rec_live() ? " REC" : "");
        set_status(msg);
    }
}

static void mod_pad(const control_event_t *e)
{
    seq_mdata_t *md = &seq.track[cur].mdata[mod_lane];
    int i = mod_page * 16 + e->x;
    if (!e->pressed || i >= md->len) {
        return;
    }
    md->val[i] = e->y == 0 ? 127 : (uint8_t)((PADS_ROWS - 1 - e->y) * 18);
}

static void mod_button(button_t b, bool shift)
{
    seq_track_t *tk = &seq.track[cur];
    switch (b) {
    case BTN_PLAY:  transport_start(shift); break;
    case BTN_STOP:  transport_stop(); break;
    case BTN_BACK:
    case BTN_STEP_CHORD:
        mod_open = false;
        break;
    case BTN_LEFT:  mod_page = clampi(mod_page - 1, 0, (tk->mdata[mod_lane].len - 1) / 16); break;
    case BTN_RIGHT: mod_page = clampi(mod_page + 1, 0, (tk->mdata[mod_lane].len - 1) / 16); break;
    case BTN_ENC3:
        tk->mmuted[mod_lane] = !tk->mmuted[mod_lane];
        tk->mlast[mod_lane] = -1;
        set_status(tk->mmuted[mod_lane] ? "LANE MUTED" : "LANE ON");
        break;
    case BTN_INIT:                              /* blank the lane's steps */
        seq_mod_data_default(&tk->mdata[mod_lane]);
        mod_page = 0;
        set_status("LANE CLEARED");
        break;
    case BTN_SEQ1: case BTN_SEQ2: case BTN_SEQ3: case BTN_SEQ4: {      /* another track's lanes */
        int t = (b == BTN_SEQ1 ? 0 : b == BTN_SEQ2 ? 1 : b == BTN_SEQ3 ? 2 : 3) + (shift ? 4 : 0);
        cur = t;
        mod_page = clampi(mod_page, 0, (seq.track[cur].mdata[mod_lane].len - 1) / 16);
        break;
    }
    default:
        break;
    }
}

/* ------------------------------------------------------------ Perform page
 * Rows of pads (top to bottom):  0: tracks 1-8 mute (Shift = solo) | patterns 1-8, queued to the next bar
 *                                1: tracks 1-8 repeat while held  | patterns 9-16
 *                                2: half, double, reverse, all-steps-play | transpose -12 -5 +5 +12 (held)
 *                                3: repeat rate 1/8 1/16 1/32     | (7) back to neutral
 * The encoders are four macros (push = neutral): transpose, gate, density, humanize. Nothing here touches the
 * steps or is saved; leaving the page puts everything back.
 */
static const uint8_t perf_rates[3] = {48, 24, 12};
static const char *const perf_rate_names[3] = {"1/8", "1/16", "1/32"};
static const int8_t perf_trans[4] = {-12, -5, 5, 12};

static void perf_silence_muted(void)
{
    for (int t = 0; t < SEQ_TRACKS; t++) {
        if (seq_perf_muted(&seq, t)) {
            seq_release_track(&seq, t);
        }
    }
}

static void perf_enter(void)
{
    kbd_release_all();
    held.valid = false;
    perf_open = true;
    set_status("PERFORM");
}

static void perf_exit(void)
{
    perf_open = false;
    seq_perf_reset(&seq);
    set_status("PERFORM OFF");
}

/* A momentary effect pad: on while held, or toggled by a tap when Latch is on. Accent and Fade exclude each other. */
static void perf_fx_pad(bool pressed, uint8_t *field, uint8_t bit)
{
    seq_perf_t *pf = &seq.perf;
    if (pressed) {
        bool on = !(pf->latch && (*field & bit));
        if (on) {
            if (bit == SEQ_PF_ACCENT && field == &pf->fx) *field &= (uint8_t)~SEQ_PF_FADE;
            if (bit == SEQ_PF_FADE && field == &pf->fx) *field &= (uint8_t)~SEQ_PF_ACCENT;
            *field |= bit;
        } else {
            *field &= (uint8_t)~bit;
        }
    } else if (!pf->latch) {
        *field &= (uint8_t)~((bit == SEQ_PF_ACCENT || bit == SEQ_PF_FADE) && field == &pf->fx ? (SEQ_PF_ACCENT | SEQ_PF_FADE) : bit);
    }
}

/* One performance snapshot (kept in RAM until power-off, never saved): the mutes, solo and the four macros. */
static struct { bool valid; uint8_t mute, solo, m_gate, m_dens, m_hum; int8_t m_transpose; } perf_snap;

/* Queue pattern n for the next bar (at once when stopped), the same as a pattern pad. */
static void perf_launch(int n)
{
    seq_perf_t *pf = &seq.perf;
    char msg[24];
    if (!running) {
        if (n != seq.pattern && seq_pattern_select(&seq, n)) {
            pat_changed();
        }
        snprintf(msg, sizeof(msg), "PATTERN %d", n + 1);
    } else {
        pf->queued = (int8_t)(n == seq.pattern ? -1 : n);
        snprintf(msg, sizeof(msg), n == seq.pattern ? "LAUNCH CANCELLED" : "NEXT BAR: PATTERN %d", n + 1);
    }
    set_status(msg);
}

/* Pattern jump: a random other used pattern, or with Shift the next used one. */
static void perf_jump(void)
{
    int used[16], n = 0, next = -1;
    for (int i = 1; i <= 16; i++) {
        int p = (seq.pattern + i) % 16;
        if (p != seq.pattern && seq_pattern_used(&seq, p)) {
            used[n++] = p;
            if (next < 0) {
                next = p;
            }
        }
    }
    if (n == 0) {
        set_status("NO OTHER PATTERN");
        return;
    }
    perf_launch(button_pressed(BTN_SHIFT) ? next : used[seq_random(&seq) % (uint32_t)n]);
}

/* Row 7: random play per track (tap = on/off, Shift + tap = amount 25/50/75/100 %). Row 8: weights (columns 1-3) and range (4-6). */
static void perf_rows78(int y, int x)
{
    static uint8_t amount[SEQ_TRACKS];          /* the amount each track last used (0 = 50 %) */
    static const char *const w_names[3] = {"FLAT", "ROOT", "WALK"};
    static const char *const r_names[3] = {"PATTERN RANGE", "+/- OCTAVE", "WIDE"};
    seq_perf_t *pf = &seq.perf;
    char msg[28];
    if (y == 7) {
        if (x < 3) {
            pf->rnd_w = (uint8_t)x;
            snprintf(msg, sizeof(msg), "RANDOM %s", w_names[x]);
        } else if (x < 6) {
            pf->rnd_range = (uint8_t)(x - 3);
            snprintf(msg, sizeof(msg), "RANDOM %s", r_names[x - 3]);
        } else {
            return;
        }
        set_status(msg);
        return;
    }
    if (x >= SEQ_TRACKS) {
        return;
    }
    if (amount[x] < 1 || amount[x] > 4) {
        amount[x] = 2;
    }
    if (button_pressed(BTN_SHIFT)) {
        amount[x] = (uint8_t)(pf->rnd[x] ? amount[x] % 4 + 1 : amount[x]);
        pf->rnd[x] = amount[x];
    } else {
        pf->rnd[x] = pf->rnd[x] ? 0 : amount[x];
    }
    if (pf->rnd[x]) {
        snprintf(msg, sizeof(msg), "T%d RANDOM %d%%", x + 1, pf->rnd[x] * 25);
    } else {
        snprintf(msg, sizeof(msg), "T%d RANDOM OFF", x + 1);
    }
    set_status(msg);
}

/* Row 6: columns 1-8 switch a track's play/stop cycle on and off; Shift + tap picks its ratio. Columns 9-12: the unit. */
static void perf_row6(int x)
{
    static uint8_t ratio[SEQ_TRACKS];           /* the ratio each track last used (0 = 1:1) */
    static const char *const unit_names[SEQ_CYC_UNITS] = {"1/2 STEP", "1 STEP", "2 STEPS", "1 BEAT", "2 BEATS", "1 BAR", "2 BARS", "4 BARS"};
    seq_perf_t *pf = &seq.perf;
    char msg[28];
    if (x >= SEQ_TRACKS) {
        pf->cyc_unit = (uint8_t)(x - SEQ_TRACKS);
        for (int t = 0; t < SEQ_TRACKS; t++) {
            if (pf->cyc[t]) {
                seq_cycle_set(&seq, t, pf->cyc[t]);     /* start over from the next boundary of the new unit */
            }
        }
        snprintf(msg, sizeof(msg), "CYCLE UNIT %s", unit_names[pf->cyc_unit]);
        set_status(msg);
        return;
    }
    if (ratio[x] < 1 || ratio[x] > SEQ_CYC_RATIOS) {
        ratio[x] = 1;
    }
    if (button_pressed(BTN_SHIFT)) {
        ratio[x] = (uint8_t)(pf->cyc[x] ? ratio[x] % SEQ_CYC_RATIOS + 1 : ratio[x]);
        seq_cycle_set(&seq, x, ratio[x]);
    } else {
        seq_cycle_set(&seq, x, pf->cyc[x] ? 0 : ratio[x]);
    }
    if (pf->cyc[x]) {
        int p, q;
        seq_cycle_ratio(pf->cyc[x], &p, &q);
        snprintf(msg, sizeof(msg), "T%d PLAY %d STOP %d", x + 1, p, q);
    } else {
        snprintf(msg, sizeof(msg), "T%d CYCLE OFF", x + 1);
        seq_release_track(&seq, x);
        perf_silence_muted();
    }
    set_status(msg);
}

/* Row 5, columns 1-8: Kill, Latch, Accent (Shift: Fade), Scatter, Snapshot (Shift: store), Swing, Tape stop, Pattern jump. */
static void perf_row5(bool pressed, int x)
{
    seq_perf_t *pf = &seq.perf;
    switch (x) {
    case 0:
        perf_fx_pad(pressed, &pf->fx, SEQ_PF_KILL);
        perf_silence_muted();
        break;
    case 1:
        if (pressed) {
            pf->latch ^= 1;
            if (!pf->latch) {                   /* nothing is held any more */
                pf->fx = 0;
                pf->fx2 = 0;
                pf->transpose = 0;
                for (int t = 0; t < SEQ_TRACKS; t++) {
                    pf->retrig[t] = 0;
                }
            }
            set_status(pf->latch ? "LATCH ON" : "LATCH OFF");
        }
        break;
    case 2: perf_fx_pad(pressed, &pf->fx, button_pressed(BTN_SHIFT) ? SEQ_PF_FADE : SEQ_PF_ACCENT); break;
    case 3: perf_fx_pad(pressed, &pf->fx, SEQ_PF_SCATTER); break;
    case 4:
        if (!pressed) {
            break;
        }
        if (button_pressed(BTN_SHIFT)) {
            perf_snap.valid = true;
            perf_snap.mute = pf->mute; perf_snap.solo = pf->solo; perf_snap.m_transpose = pf->m_transpose;
            perf_snap.m_gate = pf->m_gate; perf_snap.m_dens = pf->m_dens; perf_snap.m_hum = pf->m_hum;
            set_status("SNAPSHOT STORED");
        } else if (perf_snap.valid) {
            pf->mute = perf_snap.mute; pf->solo = perf_snap.solo; pf->m_transpose = perf_snap.m_transpose;
            pf->m_gate = perf_snap.m_gate; pf->m_dens = perf_snap.m_dens; pf->m_hum = perf_snap.m_hum;
            perf_silence_muted();
            set_status("SNAPSHOT RECALLED");
        } else {
            set_status("SHIFT+TAP STORES");
        }
        break;
    case 5: perf_fx_pad(pressed, &pf->fx2, SEQ_PF2_SWING); break;
    case 6: perf_fx_pad(pressed, &pf->fx2, SEQ_PF2_TAPE); break;
    case 7:
        if (pressed) {
            perf_jump();
        }
        break;
    }
}

static void perf_pad(const control_event_t *e)
{
    seq_perf_t *pf = &seq.perf;
    int x = e->x, y = e->y;
    char msg[24];
    if (y == 0 && x < SEQ_TRACKS) {
        if (e->pressed) {
            if (button_pressed(BTN_SHIFT)) {
                pf->solo ^= (uint8_t)(1u << x);
                snprintf(msg, sizeof(msg), "T%d SOLO %s", x + 1, (pf->solo >> x) & 1 ? "ON" : "OFF");
            } else {
                pf->mute ^= (uint8_t)(1u << x);
                snprintf(msg, sizeof(msg), "T%d %s", x + 1, (pf->mute >> x) & 1 ? "MUTE" : "ON");
            }
            perf_silence_muted();
            set_status(msg);
        }
    } else if (y <= 1 && x >= SEQ_TRACKS) {
        if (!e->pressed) {
            return;
        }
        int n = y * 8 + (x - 8);
        if (!running) {                         /* nothing to wait for */
            if (n != seq.pattern && seq_pattern_select(&seq, n)) {
                pat_changed();
            }
            snprintf(msg, sizeof(msg), "PATTERN %d", n + 1);
        } else if (pf->queued == n) {
            pf->queued = -1;
            snprintf(msg, sizeof(msg), "LAUNCH CANCELLED");
        } else if (n == seq.pattern && pf->queued < 0) {
            snprintf(msg, sizeof(msg), "PATTERN %d PLAYS", n + 1);
        } else {
            pf->queued = (int8_t)(n == seq.pattern ? -1 : n);
            snprintf(msg, sizeof(msg), n == seq.pattern ? "LAUNCH CANCELLED" : "NEXT BAR: PATTERN %d", n + 1);
        }
        set_status(msg);
    } else if (y == 1 && x < SEQ_TRACKS) {
        if (e->pressed) {
            pf->retrig[x] = (pf->latch && pf->retrig[x]) ? 0 : perf_rates[perf_rate];
        } else if (!pf->latch) {
            pf->retrig[x] = 0;
        }
    } else if (y == 2 && x < 4) {
        static const uint8_t bit[4] = {SEQ_PF_HALF, SEQ_PF_DOUBLE, SEQ_PF_REVERSE, SEQ_PF_ALL};
        perf_fx_pad(e->pressed, &pf->fx, bit[x]);
    } else if (y == 2 && x < 8) {
        if (e->pressed) {
            pf->transpose = (pf->latch && pf->transpose == perf_trans[x - 4]) ? 0 : perf_trans[x - 4];
        } else if (!pf->latch && pf->transpose == perf_trans[x - 4]) {
            pf->transpose = 0;
        }
    } else if (y == 4 && x < 8) {               /* the effect pads of row 5 */
        perf_row5(e->pressed, x);
    } else if (y >= 6 && e->pressed) {          /* rows 7-8: random play */
        perf_rows78(y, x);
    } else if (y == 5 && e->pressed) {    /* row 6: the play/stop cycle of each track, and its unit */
        perf_row6(x);
    } else if (y == 3 && x == 3) {              /* FILL: the FILL / !FILL trig conditions */
        perf_fx_pad(e->pressed, &pf->fx2, SEQ_PF2_FILL);
    } else if (y == 3 && x < 3) {
        if (e->pressed) {
            perf_rate = (uint8_t)x;
            snprintf(msg, sizeof(msg), "REPEAT %s", perf_rate_names[x]);
            set_status(msg);
        }
    } else if (y == 3 && x == 7 && e->pressed) {
        seq_perf_reset(&seq);
        set_status("PERFORM RESET");
    }
}

static void perf_button(button_t b, bool shift)
{
    switch (b) {
    case BTN_PLAY:  transport_start(shift); break;
    case BTN_STOP:  transport_stop(); break;
    case BTN_BACK:  perf_exit(); break;
    case BTN_MOD:
        if (shift) {
            perf_exit();
        }
        break;
    case BTN_ENC1: seq.perf.m_transpose = 0; break;
    case BTN_ENC2: seq.perf.m_gate = 100; break;
    case BTN_ENC3: seq.perf.m_dens = 100; break;
    case BTN_ENC4: seq.perf.m_hum = 0; break;
    case BTN_SEQ1: case BTN_SEQ2: case BTN_SEQ3: case BTN_SEQ4:
        cur = (b == BTN_SEQ1 ? 0 : b == BTN_SEQ2 ? 1 : b == BTN_SEQ3 ? 2 : 3) + (shift ? 4 : 0);
        break;
    default:
        break;
    }
}

static void perf_encoders(void)
{
    seq_perf_t *pf = &seq.perf;
    pf->m_transpose = (int8_t)clampi(pf->m_transpose + enc_read(0), -12, 12);
    pf->m_gate = (uint8_t)clampi(pf->m_gate + enc_read(1) * 5, 25, 200);
    pf->m_dens = (uint8_t)clampi(pf->m_dens + enc_read(2) * 5, 0, 100);
    pf->m_hum = (uint8_t)clampi(pf->m_hum + enc_read(3) * 5, 0, 100);
}

static void perf_info(char *out, size_t n)
{
    const seq_perf_t *pf = &seq.perf;
    int k = snprintf(out, n, "PERF");
    if (pf->queued >= 0 && k < (int)n) {
        k += snprintf(out + k, n - (size_t)k, " Q>%d", pf->queued + 1);
    }
    if ((pf->fx & SEQ_PF_HALF) && k < (int)n) k += snprintf(out + k, n - (size_t)k, " HALF");
    if ((pf->fx & SEQ_PF_DOUBLE) && k < (int)n) k += snprintf(out + k, n - (size_t)k, " X2");
    if ((pf->fx & SEQ_PF_REVERSE) && k < (int)n) k += snprintf(out + k, n - (size_t)k, " REV");
    if ((pf->fx & SEQ_PF_ALL) && k < (int)n) k += snprintf(out + k, n - (size_t)k, " ALL");
    if ((pf->fx & SEQ_PF_KILL) && k < (int)n) k += snprintf(out + k, n - (size_t)k, " KILL");
    if ((pf->fx & SEQ_PF_ACCENT) && k < (int)n) k += snprintf(out + k, n - (size_t)k, " ACC");
    if ((pf->fx & SEQ_PF_FADE) && k < (int)n) k += snprintf(out + k, n - (size_t)k, " FADE");
    if ((pf->fx & SEQ_PF_SCATTER) && k < (int)n) k += snprintf(out + k, n - (size_t)k, " SCAT");
    if ((pf->fx2 & SEQ_PF2_SWING) && k < (int)n) k += snprintf(out + k, n - (size_t)k, " SWING");
    if ((pf->fx2 & SEQ_PF2_TAPE) && k < (int)n) k += snprintf(out + k, n - (size_t)k, " TAPE");
    if ((pf->fx2 & SEQ_PF2_FILL) && k < (int)n) k += snprintf(out + k, n - (size_t)k, " FILL");
    if (pf->latch && k < (int)n) k += snprintf(out + k, n - (size_t)k, " LATCH");
    if (pf->transpose && k < (int)n) k += snprintf(out + k, n - (size_t)k, " %+d", pf->transpose);
    if (k < (int)n) snprintf(out + k, n - (size_t)k, " R%s", perf_rate_names[perf_rate]);
}

static void perf_leds(int x, int y, int *r, int *g, int *b)
{
    const seq_perf_t *pf = &seq.perf;
    *r = *g = *b = 0;
    if ((y == 2 || y == 3) && x >= SEQ_TRACKS) {   /* activity, a column per track: the top pad flashes with each note (harder = brighter), the bottom one stays lit while it sounds */
        int t = x - SEQ_TRACKS;
        if (y == 2) {
            uint32_t age = system_millis() - act_ms[t];
            int k = age < 220 ? (int)(220 - age) * (int)act_vel[t] / 127 * 100 / 220 : 0;
            *r = track_color[t][0] * k / 100; *g = track_color[t][1] * k / 100; *b = track_color[t][2] * k / 100;
        } else if (vout[t].count > 0) {
            *r = track_color[t][0] / 2; *g = track_color[t][1] / 2; *b = track_color[t][2] / 2;
        } else {
            *r = *g = *b = 1;
        }
    } else if (y == 0 && x < SEQ_TRACKS) {      /* lit = plays; white = solo; dark = muted */
        bool sil = seq.track[x].muted || seq_perf_muted(&seq, x);
        if ((pf->solo >> x) & 1) {
            *r = *g = *b = 70;
        } else if (!sil) {
            *r = track_color[x][0]; *g = track_color[x][1]; *b = track_color[x][2];
        } else if ((pf->mute >> x) & 1) {
            *r = 6;
        } else {
            *r = *g = *b = 1;
        }
    } else if (y <= 1 && x >= SEQ_TRACKS) {     /* the patterns */
        int n = y * 8 + (x - 8);
        if (n == pf->queued) {
            if ((system_millis() / 150) % 2 == 0) { *r = 90; *g = 50; }
        } else if (n == seq.pattern) {
            *r = *g = *b = 60;
        } else if (seq_pattern_used(&seq, n)) {
            *r = track_color[cur][0] / 4; *g = track_color[cur][1] / 4; *b = track_color[cur][2] / 4;
        } else {
            *r = *g = *b = 2;
        }
    } else if (y == 1) {                        /* repeat */
        int d = pf->retrig[x] ? 1 : 5;
        *r = track_color[x][0] / d; *g = track_color[x][1] / d; *b = track_color[x][2] / d;
        if (!pf->retrig[x]) { *r /= 2; *g /= 2; *b /= 2; }
    } else if (y >= 2 && y <= 4 && x < 8) {     /* rows 3-5: each pad in the colour of its track, bright when on */
        bool on = false;
        int d;
        if (y == 2) {                           /* HALF, DOUBLE, REVERSE, ALL; transpose -12, -5, +5, +12 */
            static const uint8_t bit[4] = {SEQ_PF_HALF, SEQ_PF_DOUBLE, SEQ_PF_REVERSE, SEQ_PF_ALL};
            on = x < 4 ? (pf->fx & bit[x]) != 0 : pf->transpose == perf_trans[x - 4];
            d = on ? 1 : 6;
        } else if (y == 3) {                    /* repeat rates 1/8, 1/16, 1/32; column 8 = reset */
            on = x == 3 ? (pf->fx2 & SEQ_PF2_FILL) != 0 : x == perf_rate && x < 3;
            d = x < 3 ? (on ? 1 : 8) : x == 3 ? (on ? 1 : 6) : x == 7 ? 3 : 255;           /* column 4: Fill; columns 5-7 are unused: dark */
        } else {                                /* row 5: Kill, Latch, Accent (Fade dimmer), Scatter, Snapshot, Swing, Tape, Jump */
            switch (x) {
            case 0: on = pf->fx & SEQ_PF_KILL; break;
            case 1: on = pf->latch; break;
            case 2: on = pf->fx & (SEQ_PF_ACCENT | SEQ_PF_FADE); break;
            case 3: on = pf->fx & SEQ_PF_SCATTER; break;
            case 4: on = perf_snap.valid; break;
            case 5: on = pf->fx2 & SEQ_PF2_SWING; break;
            case 6: on = pf->fx2 & SEQ_PF2_TAPE; break;
            default: break;
            }
            d = on ? ((x == 2 && (pf->fx & SEQ_PF_FADE)) ? 3 : 1) : (x == 4 || x == 7 ? 4 : 7);
        }
        *r = track_color[x][0] / d; *g = track_color[x][1] / d; *b = track_color[x][2] / d;
    } else if (y == 6 && x < SEQ_TRACKS) {      /* row 7: random play, brighter for a larger amount */
        int d = !pf->rnd[x] ? 10 : 5 - pf->rnd[x];
        *r = track_color[x][0] / d; *g = track_color[x][1] / d; *b = track_color[x][2] / d;
    } else if (y == 7 && x < 6) {               /* row 8: weights, range */
        bool on = x < 3 ? pf->rnd_w == x : pf->rnd_range == x - 3;
        int d = on ? 1 : 6;
        *r = track_color[x][0] / d; *g = track_color[x][1] / d; *b = track_color[x][2] / d;
    } else if (y == 5) {                        /* row 6: a track's cycle (bright while it plays, dim while stopped), then the unit */
        if (x < SEQ_TRACKS) {
            int d = !pf->cyc[x] ? 10 : seq_perf_muted(&seq, x) ? 4 : 1;
            *r = track_color[x][0] / d; *g = track_color[x][1] / d; *b = track_color[x][2] / d;
        } else {
            *r = *g = *b = pf->cyc_unit == x - SEQ_TRACKS ? 60 : 4;
        }
    }
}

/* ---- the CV / gate assignment page: the left half of the pads is the 8 CV outputs, the right half the 8 gates.
 * Top four rows: the source track (1-4, with Shift 5-8). Bottom four rows: the output's mode. The encoders set its parameters. */
static seq_out_t *asg_out(void) { return asg_sel < SEQ_TRACKS ? &seq.cvo[asg_sel] : &seq.gto[asg_sel - SEQ_TRACKS]; }

static void asg_now(asg_snap_t *a)
{
    memcpy(a->cv, seq.cvo, sizeof(a->cv));
    memcpy(a->gt, seq.gto, sizeof(a->gt));
}

/* Call just before the assignment changes: Undo brings this state back, and a new change clears the redo side. */
static void asg_record(void)
{
    if (asg_un == 10) {
        memmove(&asg_undo[0], &asg_undo[1], 9 * sizeof(asg_undo[0]));
        asg_un--;
    }
    asg_now(&asg_undo[asg_un++]);
    asg_rn = 0;
}

static void asg_apply(void)
{
    gates_idle_all();
    cv_refresh_all();
}

static void asg_info(char *out, size_t n)
{
    const seq_out_t *o = asg_out();
    bool gate = asg_sel >= SEQ_TRACKS;
    snprintf(out, n, "%s%d T%d %s", gate ? "GATE" : "CV", (asg_sel % SEQ_TRACKS) + 1, o->src + 1,
             gate ? seq_gate_mode_label(o->mode) : seq_cv_mode_label(o->mode));
}

static void asg_pad(const control_event_t *e)
{
    if (!e->pressed) {
        return;
    }
    bool gate = e->x >= SEQ_TRACKS;
    seq_out_t *o = gate ? &seq.gto[e->x - SEQ_TRACKS] : &seq.cvo[e->x];
    asg_sel = (uint8_t)e->x;
    asg_record();
    if (e->y < 4) {
        o->src = (uint8_t)(e->y + (button_pressed(BTN_SHIFT) ? 4 : 0));
    } else if (e->y - 4 != o->mode) {
        seq_out_default(o, gate, e->y - 4, o->src);
    }
    {
        asg_snap_t now;
        asg_now(&now);
        if (asg_un > 0 && !memcmp(&now, &asg_undo[asg_un - 1], sizeof(now))) {
            asg_un--;                           /* nothing changed: no undo level */
        }
    }
    asg_apply();
    char msg[24];
    asg_info(msg, sizeof(msg));
    set_status(msg);
}

static void asg_button(button_t b, bool shift)
{
    switch (b) {
    case BTN_PLAY:  transport_start(shift); break;
    case BTN_STOP:  transport_stop(); break;
    case BTN_BACK:  asg_open = false; set_status("CV/GATE DONE"); break;
    case BTN_UNDO: {                            /* Undo steps back, Shift + Undo forward again */
        asg_snap_t cur_state;
        int *from = shift ? &asg_rn : &asg_un, *to = shift ? &asg_un : &asg_rn;
        asg_snap_t *src = shift ? asg_redo : asg_undo, *dst = shift ? asg_undo : asg_redo;
        if (*from == 0) {
            set_status(shift ? "NOTHING TO REDO" : "NOTHING TO UNDO");
            break;
        }
        asg_now(&cur_state);
        if (*to == 10) {
            memmove(&dst[0], &dst[1], 9 * sizeof(dst[0]));
            (*to)--;
        }
        dst[(*to)++] = cur_state;
        (*from)--;
        memcpy(seq.cvo, src[*from].cv, sizeof(seq.cvo));
        memcpy(seq.gto, src[*from].gt, sizeof(seq.gto));
        asg_apply();
        char msg[24];
        snprintf(msg, sizeof(msg), "%s  %d LEFT", shift ? "REDO" : "UNDO", *from);
        set_status(msg);
        break;
    }
    default:        break;
    }
}

static void asg_encoders(void)
{
    seq_out_t *o = asg_out();
    bool gate = asg_sel >= SEQ_TRACKS;
    int d0 = enc_read(0), d1 = enc_read(1), d2 = enc_read(2), d3 = enc_read(3);
    if (!(d0 || d1 || d2 || d3)) {
        return;
    }
    {                                           /* one undo level per burst of turns */
        static uint32_t last_ms;
        static int last_sel = -1;
        uint32_t now = system_millis();
        if (asg_sel != last_sel || now - last_ms > 800) {
            asg_record();
        }
        last_sel = asg_sel;
        last_ms = now;
    }
    if (d3) {
        o->src = (uint8_t)clampi(o->src + d3, 0, SEQ_TRACKS - 1);
    }
    if (!gate) {
        switch (o->mode) {
        case SEQ_CVM_PITCH:
            o->a = (uint8_t)clampi(o->a + d0, 0, SEQ_POLY);
            o->b = (uint8_t)clampi(o->b + d1, 0, 48);
            o->c = (uint8_t)clampi(o->c + d2, 0, 1);
            break;
        case SEQ_CVM_ENV:
            o->a = (uint8_t)clampi(o->a + d0, 0, 99);
            o->b = (uint8_t)clampi(o->b + d1, 0, 99);
            break;
        case SEQ_CVM_MOD:
            o->a = (uint8_t)clampi(o->a + d0, 0, SEQ_MODSRC_COUNT - 1);
            break;
        default:
            break;
        }
    } else {
        switch (o->mode) {
        case SEQ_GTM_GATE:
            o->a = (uint8_t)clampi(o->a + d0, 0, SEQ_GK_COUNT - 1);
            o->b = (uint8_t)clampi(o->b + d1, 1, 100);
            o->c = (uint8_t)clampi(o->c + d2, 0, SEQ_LANES);
            break;
        case SEQ_GTM_CLOCK:
            o->a = (uint8_t)clampi(o->a + d0, 0, SEQ_CLK_OUTS - 1);
            break;
        case SEQ_GTM_ACCENT:
            o->a = (uint8_t)clampi(o->a + d0, 1, 127);
            o->c = (uint8_t)clampi(o->c + d2, 0, SEQ_LANES);
            break;
        default:
            o->a = (uint8_t)clampi(o->a + d0, 0, SEQ_MODSRC_COUNT - 1);
            o->b = (uint8_t)clampi(o->b + d1, 0, 100);
            break;
        }
    }
    asg_apply();
}

/* A time that fits a cell (5 characters): "21MS", "1.5S". */
static void asg_time_text(char out[9], int ms)
{
    if (ms < 1000) {
        snprintf(out, 9, "%dMS", ms);
    } else {
        snprintf(out, 9, "%d.%dS", ms / 1000, ms % 1000 / 100);
    }
}

/* The four encoder cells for the selected output. */
static void asg_cells(const char *label[4], char value[4][9])
{
    static const char *const kinds[SEQ_GK_COUNT] = {"GATE", "VTRIG", "STRIG"};         /* a cell shows 5 characters */
    const seq_out_t *o = asg_out();
    bool gate = asg_sel >= SEQ_TRACKS;
    for (int i = 0; i < 4; i++) {
        label[i] = NULL;
        value[i][0] = 0;
    }
    label[3] = "SEQ";
    snprintf(value[3], 9, "%d", o->src + 1);
    if (!gate) {
        switch (o->mode) {
        case SEQ_CVM_PITCH:
            label[0] = "VOICE"; label[1] = "OFFST"; label[2] = "FMT";
            if (o->a) snprintf(value[0], 9, "%d", o->a); else snprintf(value[0], 9, "LOW");
            snprintf(value[1], 9, "%+d", (int)o->b - 24);
            snprintf(value[2], 9, "%s", o->c ? "1.2V" : "1V");
            break;
        case SEQ_CVM_ENV:
            label[0] = "ATTK"; label[1] = "DECAY";
            asg_time_text(value[0], seq_env_ms(o->a));
            asg_time_text(value[1], seq_env_ms(o->b));
            break;
        case SEQ_CVM_MOD:
            label[0] = "SRC";
            snprintf(value[0], 9, "%s", seq_modsrc_label(o->a));
            break;
        default:
            break;
        }
    } else {
        switch (o->mode) {
        case SEQ_GTM_GATE:
            label[0] = "KIND"; label[1] = "LEN"; label[2] = "LANE";
            snprintf(value[0], 9, "%s", kinds[o->a % SEQ_GK_COUNT]);
            snprintf(value[1], 9, "%dMS", o->b);
            if (o->c) snprintf(value[2], 9, "%d", o->c); else snprintf(value[2], 9, "ALL");
            break;
        case SEQ_GTM_CLOCK:
            label[0] = "PPQ";
            snprintf(value[0], 9, "%d", clk_ppqn[o->a % SEQ_CLK_OUTS]);
            break;
        case SEQ_GTM_ACCENT:
            label[0] = "THRSH"; label[2] = "LANE";
            snprintf(value[0], 9, "%d", o->a);
            if (o->c) snprintf(value[2], 9, "%d", o->c); else snprintf(value[2], 9, "ALL");
            break;
        default:
            label[0] = "SRC"; label[1] = "LEVEL";
            snprintf(value[0], 9, "%s", seq_modsrc_label(o->a));
            snprintf(value[1], 9, "%d%%", o->b);
            break;
        }
    }
}

static void asg_leds(int x, int y, int *r, int *g, int *b)
{
    bool gate = x >= SEQ_TRACKS;
    const seq_out_t *o = gate ? &seq.gto[x - SEQ_TRACKS] : &seq.cvo[x];
    bool sel = x == asg_sel;
    *r = *g = *b = sel ? 5 : 1;
    if (y < 4) {                                /* the source track: rows 1-4 are tracks 1-4, or tracks 5-8 while Shift is held */
        int base = button_pressed(BTN_SHIFT) ? 4 : 0;
        if (o->src >= base && o->src < base + 4 && o->src - base == y) {
            int d = sel ? 1 : 2;
            *r = track_color[o->src][0] / d; *g = track_color[o->src][1] / d; *b = track_color[o->src][2] / d;
        }
    } else if (o->mode == y - 4) {              /* the mode: blue for CV, orange for gates */
        int d = sel ? 1 : 2;
        *r = (gate ? 130 : 20) / d; *g = (gate ? 70 : 90) / d; *b = (gate ? 5 : 130) / d;
    }
}

/*
 * The Grid page: the 16 x 8 pads and the 4 encoders as a controller for a computer, norns, Max or Max for Live. Everything is on
 * MIDI channel 16 over USB and Bluetooth (never the TRS jack). Pad (column x 0-15, row y 0-7, top row first) is note y*16+x:
 *   out:  a press is note on velocity 127, a release note off; an encoder turn is CC 16-19 (64 + the turn, relative)
 *   in:   note on with velocity v lights the pad: bits 4-6 the hue (white red orange yellow green cyan blue magenta), bits 0-3 the
 *         level (0 = off); note off (or velocity 0) darkens it; CC 0 darkens every pad
 * The sequencer keeps running; Back leaves the page.
 */
static void grid_send(uint8_t status, uint8_t a, uint8_t b)
{
    const uint8_t msg[3] = {status, a, b};
    midi_write(MIDI_USB, msg, 3);
    ble_write(msg, 3);
    grid_tx++;
}

static void grid_in(const uint8_t *data)
{
    grid_rx++;
    uint8_t kind = data[0] & 0xF0;
    if (kind == 0xB0) {
        if (data[1] == 0) {
            memset(grid_led, 0, sizeof(grid_led));
        }
        return;
    }
    int x = data[1] & 15, y = (data[1] >> 4) & 7;
    grid_led[y][x] = kind == 0x90 ? (uint8_t)(data[2] & 0x7F) : 0;
}

static void grid_leds(int x, int y, int *r, int *g, int *b)
{
    if (grid_serial) {                          /* the monome LEDs: white, 16 levels under the grid's intensity */
        int v = mext_level(&grid_mext, x, y);
        *r = *g = *b = 120 * v / 15;
        return;
    }
    static const uint8_t hue[8][3] = {{120, 120, 120}, {120, 0, 0}, {120, 50, 0}, {110, 100, 0},
                                      {0, 120, 10}, {0, 100, 110}, {10, 20, 130}, {120, 0, 100}};
    int v = grid_led[y][x], level = v & 15, h = (v >> 4) & 7;
    *r = hue[h][0] * level / 15;
    *g = hue[h][1] * level / 15;
    *b = hue[h][2] * level / 15;
    if (!level) {
        *r = *g = *b = 1;                       /* a faint glow: the page is on */
    }
}

static void monome_reply(void *ctx, const uint8_t *data, size_t n)
{
    (void)ctx;
    monome_usb_write(data, n);
}

/* The monome host's bytes: messages are answered and the LEDs updated. */
static void monome_poll(void)
{
    uint8_t buf[64];
    size_t n;
    while ((n = monome_usb_read(buf, sizeof(buf))) > 0) {
        grid_rx += (uint32_t)n;
        mext_feed(&grid_mext, buf, n, monome_reply, NULL);
    }
}

static void grid_pad(const control_event_t *e)
{
    if (grid_serial) {
        uint8_t key[3];
        mext_key(key, e->x, e->y, e->pressed);
        monome_usb_write(key, 3);
        grid_tx++;
        return;
    }
    uint8_t note = (uint8_t)(e->y * 16 + e->x);
    if (e->pressed) {
        grid_send(0x90 | GRID_CH, note, 127);
    } else {
        grid_send(0x80 | GRID_CH, note, 0);
    }
}

static void grid_encoders(void)
{
    if (grid_serial) {
        for (int i = 0; i < 4; i++) {
            enc_read(i);                        /* a grid has no encoders */
        }
        return;
    }
    for (int i = 0; i < 4; i++) {
        int d = enc_read(i);
        if (d) {
            grid_send(0xB0 | GRID_CH, (uint8_t)(16 + i), (uint8_t)clampi(64 + d, 1, 127));
        }
    }
}

static void grid_button(button_t b, bool shift)
{
    switch (b) {
    case BTN_PLAY:  transport_start(shift); break;
    case BTN_STOP:  transport_stop(); break;
    case BTN_BACK:
        grid_open = false;
        if (grid_serial) {
            grid_serial = false;
            monome_usb_enable(false);           /* the normal USB names and MIDI again */
        } else {
            grid_send(0xB0 | GRID_CH, 123, 0);  /* all notes off: a pad held while leaving must not stick on the host */
        }
        set_status("GRID OFF");
        break;
    default:
        break;
    }
}

static void step_copy(int s, int y)
{
    char msg[24];
    if (!seq_rep_applies(seq.track[cur].mode) || layered_track()) {
        set_status("NO STEP COPY HERE");
    } else if (s < cur_pat()->length) {
        step_clip = cur_pat()->steps[s];
        step_clip_valid = true;
        step_clip_note = -1;                    /* the note on that row, else the step's lowest */
        int row = row_note(y);
        for (int i = 0; i < SEQ_POLY; i++) {
            int n = step_clip.note[i];
            if (n <= 127 && (step_clip_note < 0 || n == row || (step_clip_note != row && n < step_clip_note))) {
                step_clip_note = n;
            }
        }
        snprintf(msg, sizeof(msg), "COPIED STEP %d", s + 1);
        set_status(msg);
    }
}

/* The scale degree at or below a note, over the whole range (deg_at_or_below stops at the highest bottom row). */
static int deg_of(int note)
{
    int d = 0;
    while (deg_note(d + 1) <= note) {
        d++;
    }
    return d;
}

/* `st` moved so that the note `from` lands on the note `to`, by scale rows; false if a note would leave 0-127. */
static bool step_move(seq_step_t *st, int from, int to)
{
    int rows = deg_of(to) - deg_of(from);
    for (int i = 0; i < SEQ_POLY && rows; i++) {
        if (st->note[i] > 127) {
            continue;
        }
        int d = deg_of(st->note[i]);
        int n = d + rows < 0 ? -1 : deg_note(d + rows) + st->note[i] - deg_note(d);   /* off the scale: stays as far off */
        if (n < 0 || n > 127) {
            return false;
        }
        st->note[i] = (uint8_t)n;
    }
    return true;
}

static void step_paste(int s, int y)
{
    char msg[24];
    if (!seq_rep_applies(seq.track[cur].mode) || layered_track()) {
        set_status("NO STEP PASTE HERE");
    } else if (!step_clip_valid) {
        set_status("NO STEP COPIED");
    } else if (s < cur_pat()->length) {
        seq_step_t st = step_clip;
        int row = row_note(y);
        if (step_clip_note >= 0 && row >= 0 && !step_move(&st, step_clip_note, row)) {
            set_status("OUT OF RANGE");
            return;
        }
        snapshot();
        seq_release_track(&seq, cur);
        cur_pat()->steps[s] = st;
        snprintf(msg, sizeof(msg), "PASTED STEP %d", s + 1);
        set_status(msg);
    }
}

/*
 * Domino pads: rows 1-2 are the 32 note steps, rows 3-6 the 64 trigger steps, rows 7-8 a keyboard in the scale (the bottom
 * row lowest). Hold a note step and tap keys to set its notes.
 */
static struct { uint8_t note, track; bool on; } dom_key[2][PADS_COLUMNS];
static uint8_t dom_last = 60;       /* the last key played: what a tap on an empty note step puts there */

static int dom_key_note(int x, int y)
{
    return deg_note(base_deg + x + (y == PADS_ROWS - 2 ? scales[scale_i].count : 0));
}

static void dom_key_off(int x, int y)
{
    if (y >= PADS_ROWS - 2 && dom_key[y - (PADS_ROWS - 2)][x].on) {
        dom_key[y - (PADS_ROWS - 2)][x].on = false;
        out_note_off(NULL, dom_key[y - (PADS_ROWS - 2)][x].track, dom_key[y - (PADS_ROWS - 2)][x].note);
    }
}

/* A keyboard pad of Domino or Saga: sounds the note, and adds it to (or takes it from) step `into` if that is >= 0. */
static void layer_key(const control_event_t *e, int into)
{
    if (!e->pressed) {
        return;                                 /* on_pad has ended the note */
    }
    int note = dom_key_note(e->x, e->y);
    if (note > 127) {
        return;
    }
    dom_last = (uint8_t)note;
    if (into >= 0) {
        snapshot();
        held.edited = true;
        if (seq_dom_toggle_note(cur_pat(), into, (uint8_t)note) == 0) {
            set_status("STEP IS FULL");
        }
    }
    dom_key[e->y - (PADS_ROWS - 2)][e->x].on = true;
    dom_key[e->y - (PADS_ROWS - 2)][e->x].note = (uint8_t)note;
    dom_key[e->y - (PADS_ROWS - 2)][e->x].track = (uint8_t)cur;
    out_note_on(NULL, cur, (uint8_t)note, cur_pat()->def_vel);
}

/* Saga pads: rows 1-4 are the 64 stages, rows 7-8 the keyboard. */
static void saga_pad(const control_event_t *e)
{
    seq_pattern_t *p = cur_pat();
    if (e->y >= PADS_ROWS - 2) {
        layer_key(e, held.valid && held.y < 4 && seq_saga_on(&p->steps[held.x]) ? held.x : -1);
        return;
    }
    if (e->y >= 4) {
        return;
    }
    int stage = e->y * 16 + e->x;
    if (e->pressed) {
        if (!seq_saga_on(&p->steps[stage])) {           /* an empty pad: a new stage */
            snapshot();
            seq_saga_add(p, stage);
            return;                                     /* its release does nothing */
        }
        pad_down[e->y][e->x] = true;
        held.valid = true;
        held.edited = false;
        held.page = HELD_MAIN;
        held.paged = held.changed = false;
        held.x = stage;
        held.y = e->y;
        return;
    }
    if (!pad_down[e->y][e->x]) {
        return;
    }
    pad_down[e->y][e->x] = false;
    bool was_held = held.valid && held.x == stage && held.y == e->y;
    bool used = was_held && (held.edited || held.paged || held.changed);
    if (was_held) {
        held.valid = false;
    }
    if (!used && seq_saga_on(&p->steps[stage])) {       /* a tap: mute or unmute */
        snapshot();
        seq_release_track(&seq, cur);
        seq_saga_mute(p, stage);
    }
}

/* The keyboard rows' lights: the notes of step `shown` (or -1) and the keys being played white, the roots marked. */
static void key_leds(int x, int y, int shown, int *r, int *g, int *b)
{
    int note = dom_key_note(x, y);
    bool in_step = false;
    if (shown >= 0) {
        uint8_t n[SEQ_POLY];
        int count = seq_step_notes(&cur_pat()->steps[shown], SEQ_MODE_DOMINO, n);
        for (int i = 0; i < count; i++) {
            in_step |= n[i] == note;
        }
    }
    *r = *g = *b = 0;
    if (in_step || dom_key[y - (PADS_ROWS - 2)][x].on) {
        *r = *g = *b = 60;
    } else if (note <= 127) {
        bool is_root = (base_deg + x + (y == PADS_ROWS - 2 ? scales[scale_i].count : 0)) % scales[scale_i].count == 0;
        *r = is_root ? 20 : 5; *g = is_root ? 14 : 5; *b = is_root ? 0 : 7;
    }
}

static void saga_leds(int x, int y, int *r, int *g, int *b)
{
    const seq_track_t *tr = &seq.track[cur];
    const seq_pattern_t *p = cur_pat();
    const uint8_t *col = track_color[cur];
    *r = *g = *b = 0;
    if (y >= PADS_ROWS - 2) {
        key_leds(x, y, held.valid && held.y < 4 && seq_saga_on(&p->steps[held.x]) ? held.x : -1, r, g, b);
        return;
    }
    if (y >= 4) {
        return;
    }
    int stage = y * 16 + x;
    const seq_step_t *st = &p->steps[stage];
    if (!seq_saga_on(st)) {
        *r = *g = *b = x % 4 == 0 ? 2 : 1;
        return;
    }
    uint8_t n[SEQ_POLY];
    int pct = seq_step_notes(st, SEQ_MODE_SAGA, n) ? 80 : 30;       /* a stage without notes is a dim rest */
    if (seq_saga_muted(st)) {
        *r = 40; *g = *b = 0;
    } else {
        pct = tr->muted ? pct / 4 : pct;
        *r = col[0] * pct / 100; *g = col[1] * pct / 100; *b = col[2] * pct / 100;
    }
    if ((running && stage == tr->ppos) || (held.valid && held.y < 4 && held.x == stage)) {
        *r = *g = *b = 76;
    }
}

/* Drift pads: a row per lane. Tap it to switch the lane on or off; hold it to set its role, channel, octave and level. */
static void drift_pad(const control_event_t *e)
{
    seq_pattern_t *p = cur_pat();
    int lane = e->y;
    if (e->pressed) {
        pad_down[e->y][e->x] = true;
        held.valid = true;
        held.edited = false;
        held.page = HELD_MAIN;
        held.paged = held.changed = false;
        held.x = lane;
        held.y = e->y;
        return;
    }
    if (!pad_down[e->y][e->x]) {
        return;
    }
    pad_down[e->y][e->x] = false;
    bool was_held = held.valid && held.x == lane && held.y == e->y;
    bool used = was_held && (held.changed || held.paged);
    if (was_held) {
        held.valid = false;
    }
    if (!used) {
        seq_dlane_t l;
        snapshot();
        seq_release_track(&seq, cur);
        seq_drift_lane_get(p, lane, &l);
        l.on = !l.on;
        seq_drift_lane_set(p, lane, &l);
    }
}

/* A lane's row: how it is set (dim, brighter when on) and, while it sounds, its pitch from low (left) to high. */
static void drift_leds(int x, int y, int *r, int *g, int *b)
{
    static const uint8_t tint[SEQ_DRIFT_ROLES][3] = {{40, 0, 50}, {0, 30, 60}, {0, 55, 30}, {60, 45, 0}};
    const seq_track_t *tr = &seq.track[cur];
    const seq_voice_t *v = &tr->voice[y];
    seq_dlane_t l;
    seq_drift_lane_get(cur_pat(), y, &l);
    int pct = l.on ? 10 : 0;
    if (x == 0) {
        pct = l.on ? 60 : 12;
    }
    *r = tint[l.role][0] * pct / 100; *g = tint[l.role][1] * pct / 100; *b = tint[l.role][2] * pct / 100;
    if (running && v->remaining && x == clampi((v->note - 36) / 4, 0, 15)) {
        *r = tint[l.role][0] + 16; *g = tint[l.role][1] + 16; *b = tint[l.role][2] + 16;
    }
    if (held.valid && held.y == y && x == 0) {
        *r = *g = *b = 76;
    }
}

static void drift_freeze(void)
{
    seq_drift_t g;
    snapshot();
    seq_drift_get(cur_pat(), &g);
    g.frozen = !g.frozen;
    g.frozen_bar = (uint16_t)((running ? now_ticks() / (16 * SEQ_STEP_TICKS) : 0) & 0x3FFF);
    seq_drift_set(cur_pat(), &g);
    set_status(g.frozen ? "FROZEN" : "DRIFTING");
}

static void dom_pad(const control_event_t *e)
{
    seq_pattern_t *p = cur_pat();
    if (e->y >= PADS_ROWS - 2) {
        layer_key(e, held.valid && held.y < 2 ? held.x : -1);
        return;
    }
    bool notes = e->y < 2;
    int step = notes ? e->y * 16 + e->x : (e->y - 2) * 16 + e->x;
    if (e->pressed) {
        if (button_pressed(BTN_END)) {                          /* the last step of this layer */
            char msg[24];
            if (notes) {
                seq.track[cur].lane_len[0] = (uint8_t)(step + 1);
            } else {
                snapshot();
                p->length = (uint8_t)(step + 1);
                page = clampi(page, 0, (p->length - 1) / 16);
            }
            snprintf(msg, sizeof(msg), "%s LENGTH %d", notes ? "NOTE" : "TRIG", step + 1);
            set_status(msg);
            return;
        }
        if (!notes && step >= p->length) {
            return;
        }
        pad_down[e->y][e->x] = true;
        held.valid = true;
        held.edited = false;
        held.page = notes ? HELD_ACCUM : HELD_MAIN;             /* a note step has only its accumulator to turn */
        held.paged = held.changed = false;
        held.x = step;
        held.y = e->y;
        return;
    }
    if (!pad_down[e->y][e->x]) {
        return;
    }
    pad_down[e->y][e->x] = false;
    bool was_held = held.valid && held.x == step && held.y == e->y;
    bool used = was_held && (held.edited || held.paged);
    if (was_held) {
        held.valid = false;
    }
    if (used) {
        return;
    }
    snapshot();
    if (!notes) {
        seq_dom_toggle_trig(p, step);
    } else {                                                    /* a tap: clear the step, or put the last key there */
        seq_step_t *st = &p->steps[step];
        uint8_t have[SEQ_POLY];
        if (seq_step_notes(st, SEQ_MODE_DOMINO, have)) {
            memset(st->note, SEQ_NOTE_NONE, SEQ_DOM_NOTES);
            st->acc = 0;
        } else {
            seq_dom_toggle_note(p, step, dom_last);
        }
    }
}

static void dom_leds(int x, int y, int *r, int *g, int *b)
{
    const seq_track_t *tr = &seq.track[cur];
    const seq_pattern_t *p = cur_pat();
    const uint8_t *col = track_color[cur];
    uint8_t n[SEQ_POLY];
    int pct = 0;
    *r = *g = *b = 0;
    if (y >= PADS_ROWS - 2) {
        key_leds(x, y, held.valid && held.y < 2 ? held.x : -1, r, g, b);
        return;
    }
    bool notes = y < 2;
    int step = notes ? y * 16 + x : (y - 2) * 16 + x;
    bool inside = step < (notes ? seq_dom_len(tr) : p->length);
    bool head = running && step == (notes ? tr->dom_shown : tr->ppos);
    if (notes) {
        int count = seq_step_notes(&p->steps[step], SEQ_MODE_DOMINO, n);
        pct = count ? 40 + count * 15 : 0;
    } else if (seq_dom_trig(&p->steps[step])) {
        pct = 40 + p->steps[step].vel * 60 / 127;
    }
    if (pct) {
        pct = inside ? (tr->muted ? pct / 4 : pct) : pct / 10;
        if (notes) {                                            /* the notes paler than the triggers */
            *r = (col[0] + 40) * pct / 140; *g = (col[1] + 40) * pct / 140; *b = (col[2] + 40) * pct / 140;
        } else {
            *r = col[0] * pct / 100; *g = col[1] * pct / 100; *b = col[2] * pct / 100;
        }
    } else if (inside) {
        *r = *g = *b = x % 4 == 0 ? 3 : 1;
    }
    if (head) {
        *r = *g = *b = pct ? 76 : 10;
    }
}

static void on_pad(const control_event_t *e)
{
    if (!e->pressed) {
        dom_key_off(e->x, e->y);                /* a Domino key's note ends wherever you are */
    }
    if (!e->pressed && kbd[e->y][e->x].down) {  /* a keyboard note ends wherever you are */
        kbd_pad(e);
        return;
    }
    if (proj_mode != PROJ_NONE) {               /* in the save dialog the top three rows are a keyboard */
        int key = e->y * 16 + e->x;
        if (e->pressed && proj_mode == PROJ_SAVE && e->y < 3) {
            kbd_down = key;
            proj_type(UI_KEYS[key]);
        } else if (!e->pressed && kbd_down == key) {
            kbd_down = -1;
        }
        return;
    }
    if (grid_open) {
        grid_pad(e);
        return;
    }
    if (asg_open) {
        asg_pad(e);
        return;
    }
    if (perf_open) {
        perf_pad(e);
        return;
    }
    if (mod_open) {
        mod_pad(e);
        return;
    }
    if (arr_open) {
        arr_pad(e);
        return;
    }
    if (pat_open) {
        pat_pad(e);
        return;
    }
    if (menu_open || confirm != CONFIRM_NONE) {
        if (!e->pressed) {
            audition_off(e->x, e->y);
            pad_down[e->y][e->x] = pad_used[e->y][e->x] = false;
        }
        return;
    }
    /* Multi: Mute + tap a pad mutes that row's lane (Shift too: solos it); End + tap makes that step the lane's last. */
    static uint16_t lane_tap[PADS_ROWS];        /* pads used for that: their release does nothing */
    if (!e->pressed && (lane_tap[e->y] >> e->x & 1)) {
        lane_tap[e->y] &= (uint16_t)~(1u << e->x);
        return;
    }
    if (e->pressed && multi_track() && (button_pressed(BTN_MUTE) || button_pressed(BTN_END))) {
        seq_track_t *tk = &seq.track[cur];
        int lane = PADS_ROWS - 1 - e->y;
        uint8_t bit = (uint8_t)(1u << lane);
        char msg[24];
        lane_tap[e->y] |= (uint16_t)(1u << e->x);
        if (button_pressed(BTN_MUTE) && button_pressed(BTN_SHIFT)) {
            tk->lane_solo ^= bit;
            snprintf(msg, sizeof(msg), "LANE %d SOLO %s", lane + 1, (tk->lane_solo & bit) ? "ON" : "OFF");
        } else if (button_pressed(BTN_MUTE)) {
            tk->lane_mute ^= bit;
            snprintf(msg, sizeof(msg), "LANE %d %s", lane + 1, (tk->lane_mute & bit) ? "MUTED" : "ON");
        } else {
            int len = page * 16 + e->x + 1;
            if (len > cur_pat()->length) {
                return;
            }
            tk->lane_len[lane] = (uint8_t)(len == cur_pat()->length ? 0 : len);     /* the last step: back with the track */
            if (tk->lane_len[lane]) {
                snprintf(msg, sizeof(msg), "LANE %d LENGTH %d", lane + 1, len);
            } else {
                snprintf(msg, sizeof(msg), "LANE %d FULL LENGTH", lane + 1);
            }
        }
        set_status(msg);
        return;
    }
    if (kbd_view) {
        kbd_pad(e);
        return;
    }
    if (domino_track()) {
        dom_pad(e);
        return;
    }
    if (saga_track()) {
        saga_pad(e);
        return;
    }
    if (drift_track()) {
        drift_pad(e);
        return;
    }
    if (matrix_track()) {       /* the pads are the bars of the selected matrix: a column per cell */
        if (!e->pressed && mx_held == e->x) {
            mx_held = -1;
        }
        if (e->pressed) {
            mx_held = mx_sel == MX_NOTE || mx_sel == MX_PROB ? e->x : -1;   /* hold a NOTE cell and turn Enc 2: its ratchet; a PROB cell: its percentage or condition */
            mx_held_track = cur;
            mx_held_edited = false;
            uint8_t level = (uint8_t)(PADS_ROWS - 1 - e->y);
            uint8_t *cell = &seq.track[cur].mx.cell[mx_sel][e->x];
            uint8_t want = level;
            if (mx_sel == MX_NOTE) {
                uint8_t oct = (uint8_t)((*cell >> 3) & 3);      /* a plain tap keeps the octave... */
                if (button_pressed(BTN_MOD)) {
                    oct = (uint8_t)((oct + 1) % 3);             /* ...Mod + tap goes up one, then back to 0 */
                    char msg[24];
                    snprintf(msg, sizeof(msg), "CELL %d OCTAVE +%d", e->x + 1, oct);
                    set_status(msg);
                }
                want = (uint8_t)(level | oct << 3);
            }
            if (mx_sel == MX_PROB && *cell >= SEQ_COND_BASE) {
                char nm[9], msg[24];                            /* a condition stays until Enc 2 picks a percentage: a tap only shows it */
                seq_mx_prob_name(*cell, nm);
                snprintf(msg, sizeof(msg), "CELL %d %s", e->x + 1, nm);
                set_status(msg);
            } else if (*cell != want) {
                snapshot();
                *cell = want;
            }
        }
        return;
    }
    if (euclid_mode && multi_track()) {     /* a pad picks the lane */
        if (e->pressed) {
            euclid_select_lane(row_note(e->y));
            audition_on(e->x, e->y, row_pitch(e->y));
        } else {
            audition_off(e->x, e->y);
        }
        return;
    }
    if (euclid_mode) {          /* a pad picks the pitch of the hits */
        int note = pad_note(e->y);
        if (e->pressed && note >= 0) {
            eu[cur].note = (uint8_t)note;
            euclid_apply();
            audition_on(e->x, e->y, note);
        } else if (!e->pressed) {
            audition_off(e->x, e->y);
        }
        return;
    }
    int step = page * 16 + e->x;
    if (e->pressed && (copy_down || paste_down) && !kbd_view) {     /* Copy or Paste first, then the step */
        pad_down[e->y][e->x] = pad_used[e->y][e->x] = true;         /* its release does not toggle the note */
        if (copy_down) {
            step_copy(step, e->y);
            copy_down = false;
        } else {
            step_paste(step, e->y);               /* stays armed: more steps can be pasted before Paste is let go */
            paste_used = true;
        }
        return;
    }
    if (e->pressed) {
        int note = row_note(e->y);
        if (step < cur_pat()->length && note >= 0) {
            if (try_range_fill(e->x, e->y)) {
                pad_down[e->y][e->x] = true;
                return;                     /* a fill: no preview, nothing to hold */
            }
            pad_down[e->y][e->x] = true;
            held.valid = true;
            held.edited = false;
            held.page = HELD_MAIN;
            held.paged = held.changed = false;
            held.x = e->x;
            held.y = e->y;
            audition_on(e->x, e->y, row_pitch(e->y));
        }
        return;
    }
    audition_off(e->x, e->y);
    bool used = pad_used[e->y][e->x];
    pad_down[e->y][e->x] = pad_used[e->y][e->x] = false;
    bool was_held = held.valid && held.x == e->x && held.y == e->y;
    bool skip = used || (was_held && (held.edited || held.paged));
    if (was_held) {
        held.valid = false;
    }
    int note = row_note(e->y);
    if (!skip && step < cur_pat()->length && note >= 0) {
        snapshot();
        if (seq_step_toggle_mode(cur_pat(), seq.track[cur].mode, step, (uint8_t)note) == 0 && history.undo_n > 0) {
            history.undo_n--;           /* refused (the step is full): nothing changed, nothing to undo */
        }
    }
}

static void randomize_track(void)
{
    if (matrix_track()) {                           /* a new roll of the matrix on the pads */
        seq_mx_randomize(&seq, cur, mx_sel);
        return;
    }
    if (drift_track()) {                            /* a new idea with the same settings */
        seq_drift_t g;
        seq_drift_get(cur_pat(), &g);
        g.seed = (uint8_t)(seq_random(&seq) & 127);
        g.frozen = 0;
        seq_release_track(&seq, cur);
        seq_drift_set(cur_pat(), &g);
        return;
    }
    if (saga_track()) {                             /* a new set of 16 stages */
        seq_pattern_t *p = cur_pat();
        for (int i = 0; i < SEQ_MAX_STEPS; i++) {
            seq_saga_delete(p, i);
        }
        for (int i = 0; i < 16; i++) {
            int note = deg_note(base_deg + (int)(seq_random(&seq) % PADS_ROWS));
            seq_saga_add(p, i);
            seq_saga_set_dur(&p->steps[i], 1 + (int)(seq_random(&seq) % 4));
            if (note <= 127) {
                seq_dom_toggle_note(p, i, (uint8_t)note);
            }
        }
        return;
    }
    if (domino_track()) {                           /* new triggers and a new note sequence */
        seq_pattern_t *p = cur_pat();
        int density = rnd_set.density >= 0 ? rnd_set.density : 50;
        for (int i = 0; i < p->length; i++) {
            if (seq_dom_trig(&p->steps[i]) != ((int)(seq_random(&seq) % 100) < density)) {
                seq_dom_toggle_trig(p, i);
            }
        }
        for (int i = 0; i < seq_dom_len(&seq.track[cur]); i++) {
            int note = deg_note(base_deg + (int)(seq_random(&seq) % PADS_ROWS));
            memset(p->steps[i].note, SEQ_NOTE_NONE, SEQ_DOM_NOTES);
            if (note <= 127) {
                seq_dom_toggle_note(p, i, (uint8_t)note);
            }
        }
        return;
    }
    if (seq.track[cur].mode == SEQ_MODE_STOCH) {    /* a fresh roll from the track's own settings */
        seq_stoch_fill(&seq, cur);
        return;
    }
    uint8_t pool[32];           /* the lanes, or the notes of the pad rows on screen */
    int n = multi_track() ? SEQ_LANES : PADS_ROWS;
    for (int i = 0; i < n; i++) {
        int note = multi_track() ? i : deg_note(base_deg + i);
        pool[i] = (uint8_t)(note > 127 ? SEQ_NOTE_NONE : note);
    }
    seq_rnd_t r = rnd_set;
    if (!multi_track()) {
        r.max_notes = 1;
    }
    seq_random_fill(&seq, cur_pat(), &r, pool, n);
}

static void random_roll(void)
{
    euclid_mode = false;
    snapshot();
    randomize_track();
}

static void clear_track(void)
{
    snapshot();
    seq_release_track(&seq, cur);
    seq_pattern_t *p = cur_pat();
    uint8_t len = p->length, dir = p->dir, vel = p->def_vel, gate = p->def_gate;
    seq_pattern_clear(p);
    p->length = len; p->dir = dir; p->def_vel = vel; p->def_gate = gate;
    euclid_mode = false;
    if (matrix_track()) {
        seq_matrix_default(&seq.track[cur].mx);
    }
}

/* Page = the 16 steps on the pads. The notices appear in the info line. */
static void duplicate_page(void)
{
    char msg[24];
    snapshot();
    seq_release_track(&seq, cur);
    seq_page_duplicate(cur_pat(), page);
    euclid_mode = false;
    snprintf(msg, sizeof(msg), "PAGE %d COPIED TO %d", page + 1, page + 2);
    set_status(msg);
}

static void start_duplicate(void)
{
    if (layered_track()) {
        set_status("NOT IN THIS MODE");
    } else if (page + 1 >= SEQ_PAGES) {
        set_status("NO NEXT PAGE");
    } else if (page + 1 < (cur_pat()->length + 15) / 16 && seq_page_has_notes(cur_pat(), page + 1)) {
        confirm = CONFIRM_DUPLICATE;        /* the next page has notes: ask first */
    } else {
        duplicate_page();
    }
}

/* Shift + arrows: every note of the selected track moves; refused if any would leave 0-127. */
static void transpose(int semitones)
{
    char msg[24];
    if (drift_track()) {                        /* its note slots hold settings */
        set_status("NOT IN THIS MODE");
        return;
    }
    if (multi_track() || matrix_track()) {
        set_status(multi_track() ? "NOT IN MULTI" : "NOT IN MATRIX");     /* no pitches in the steps */
        return;
    }
    seq_pattern_t probe = *cur_pat();
    bool euclid_ok = !euclid_mode || (eu[cur].note + semitones >= 0 && eu[cur].note + semitones <= 127);
    if (!euclid_ok || !seq_pattern_transpose(&probe, semitones)) {
        set_status("OUT OF RANGE");
        return;
    }
    snapshot();
    seq_release_track(&seq, cur);
    *cur_pat() = probe;
    if (euclid_mode) {
        eu[cur].note = (uint8_t)(eu[cur].note + semitones);
    }
    snprintf(msg, sizeof(msg), "TRANSPOSE %+d", semitones);
    set_status(msg);
}

/* Mod + arrows: like transpose(), but only the 16 steps you are viewing. */
static void transpose_page(int semitones)
{
    char msg[24];
    if (multi_track() || matrix_track() || layered_track()) {
        set_status(multi_track() ? "NOT IN MULTI" : matrix_track() ? "NOT IN MATRIX" : "NOT IN THIS MODE");
        return;
    }
    seq_pattern_t probe = *cur_pat();
    if (!seq_page_transpose(&probe, page, semitones)) {
        set_status("OUT OF RANGE");
        return;
    }
    snapshot();
    seq_release_track(&seq, cur);
    *cur_pat() = probe;
    euclid_mode = false;        /* the Euclid pattern would overwrite the change */
    snprintf(msg, sizeof(msg), "PAGE %d %+d", page + 1, semitones);
    set_status(msg);
}

static void track_copy(void)
{
    char msg[24];
    clip_buf = *cur_pat();
    clip_valid = true;
    snprintf(msg, sizeof(msg), "COPIED TRACK %d", cur + 1);
    set_status(msg);
}

static void track_paste(void)
{
    char msg[24];
    if (!clip_valid) {
        set_status("NO TRACK COPIED");
        return;
    }
    snapshot();
    seq_release_track(&seq, cur);
    *cur_pat() = clip_buf;
    page = clampi(page, 0, (cur_pat()->length - 1) / 16);
    euclid_mode = false;
    snprintf(msg, sizeof(msg), "PASTED TRACK %d", cur + 1);
    set_status(msg);
}

static void on_button(button_t b)
{
    bool shift = button_pressed(BTN_SHIFT);
    if (confirm != CONFIRM_NONE) {              /* a yes/no box: nothing else works meanwhile */
        if (b == BTN_ENC1) {
            confirm_yes();
        } else if (b == BTN_BACK) {
            confirm = CONFIRM_NONE;
        }
        return;
    }
    if (proj_mode != PROJ_NONE) {               /* the save or load dialog */
        switch (b) {
        case BTN_PLAY:  transport_start(shift); break;
        case BTN_STOP:  transport_stop(); break;
        case BTN_BACK:  proj_mode = PROJ_NONE; break;
        case BTN_SAVE:
        case BTN_ENC1:
            if (proj_mode == PROJ_SAVE) {
                project_save_request();
            } else if (b == BTN_ENC1) {
                project_load_request();
            }
            break;
        case BTN_LOAD:
            if (proj_mode == PROJ_LOAD) {
                project_load_request();
            }
            break;
        case BTN_UNDO:                          /* backspace */
            if (proj_mode == PROJ_SAVE) {
                proj_cursor = clampi(proj_cursor - 1, 0, PROJECT_NAME_LEN - 1);
                proj_name[proj_cursor] = ' ';
                proj_name_typed = true;
            }
            break;
        case BTN_INIT:                          /* save: clear the name; load: delete the project */
            if (proj_mode == PROJ_SAVE) {
                proj_set_name("");
                proj_cursor = 0;
                proj_name_typed = true;
            } else if (proj_info[proj_sel].state == SLOT_USED) {
                confirm = CONFIRM_DELETE;
            } else {
                set_status(proj_info[proj_sel].state == SLOT_LOCKED ? "SLOT LOCKED" : "EMPTY SLOT");
            }
            break;
        default:
            break;
        }
        return;
    }
    if (grid_open) {
        grid_button(b, shift);
        return;
    }
    if (asg_open) {
        asg_button(b, shift);
        return;
    }
    if (perf_open) {
        perf_button(b, shift);
        return;
    }
    if (mod_open) {
        mod_button(b, shift);
        return;
    }
    if (arr_open) {
        arr_button(b, shift);
        return;
    }
    if (pat_open) {
        switch (b) {
        case BTN_PLAY:  transport_start(shift); break;
        case BTN_STOP:  transport_stop(); break;
        case BTN_BACK:
        case BTN_ARRANGER:
            pat_open = false;
            break;
        default:
            break;
        }
        return;
    }
    if (menu_open && b != BTN_BACK && b != BTN_PLAY && b != BTN_STOP) {
        return;
    }
    /* Euclid mode belongs to one track: switching track or undoing leaves it. */
    if (b == BTN_SEQ1 || b == BTN_SEQ2 || b == BTN_SEQ3 || b == BTN_SEQ4 || b == BTN_UNDO) {
        if (!(button_pressed(BTN_MUTE) && b != BTN_UNDO)) {     /* muting doesn't change track */
            euclid_mode = false;
        }
    }
    switch (b) {
    case BTN_PLAY:
        transport_start(shift);
        break;
    case BTN_STOP:
        transport_stop();
        break;
    case BTN_KEYBOARD:
        if (shift) {                            /* Shift + Keyboard = Preview */
            preview = !preview;
            set_status(preview ? "PREVIEW ON" : "PREVIEW OFF");
        } else {
            kbd_view = !kbd_view;
            kbd_release_loose();
            held.valid = false;
            set_status(kbd_view ? "KEYBOARD" : "STEP VIEW");
        }
        break;
    case BTN_ARP:
        if (shift) {                            /* Shift + Arp = Hold */
            if (drift_track() && !kbd_view) {       /* Hold freezes what Drift is playing */
                drift_freeze();
                break;
            }
            hold_on = !hold_on;
            if (!hold_on) {
                kbd_release_latched();
            }
            set_status(hold_on ? "HOLD ON" : "HOLD OFF");
        } else {
            arp_down = true;                    /* a tap toggles the arp; held, the encoders edit it */
            arp_turned = false;
        }
        break;
    case BTN_LFO:
        if (!shift) {
            lfo_down = true;
            lfo_turned = false;
        }
        break;
    case BTN_DIVISION:
        if (shift) {                            /* Shift + Division held: the clock source and the sync options */
            clk_down = true;
            clk_turned = false;
        } else {                                /* Division held: Enc1 sets this track's clock division */
            div_down = true;
            div_turned = false;
        }
        break;
    case BTN_REC:
        if (rec_armed) {
            rec_armed = false;
            rec_hold_until = 0;
            if (countin_left > 1) {
                countin_left = 1;               /* no recording to prepare: the count-in ends now */
            }
            set_status("REC OFF");
        } else if (matrix_track()) {
            set_status("NO REC IN MATRIX");
        } else if (layered_track()) {
            set_status("NO REC IN THIS MODE");
        } else {
            rec_armed = true;
            if (!kbd_view) {                    /* the pads are the keyboard you record with */
                kbd_view = true;
                kbd_release_all();
                held.valid = false;
            }
            if (running && countin_set && src == CLK_INT && countin_left == 0) {   /* from the next bar, after the count-in's bars */
                uint32_t bar = SEQ_BAR_TICKS, nt = now_ticks();
                rec_hold_from = nt / bar * bar;
                rec_hold_until = (nt / bar + 1) * bar + (uint32_t)(countin_bars[countin_set] - 1) * bar;
                set_status("COUNT-IN");
            } else {
                set_status(running ? "RECORDING" : "REC ARMED - PLAY");
            }
        }
        break;
    case BTN_MOD:                               /* Shift + Mod: the Perform page */
        if (shift) {
            perf_enter();
        }
        break;
    case BTN_STEP_CHORD:                        /* the modulation page */
        kbd_release_all();
        held.valid = false;
        mod_open = true;
        mod_sel = 0;
        mod_page = clampi(mod_page, 0, (seq.track[cur].mdata[mod_lane].len - 1) / 16);
        break;
    case BTN_ARRANGER:
        kbd_release_all();
        held.valid = false;
        if (shift) {                            /* Shift + Arranger: the pattern page */
            pat_open = true;
            pat_arm_n = -1;
        } else {
            arr_open = true;
            arr_sel = 0;
        }
        break;
    case BTN_SEQ1: case BTN_SEQ2: case BTN_SEQ3: case BTN_SEQ4: {
        /* SEQ 1-4 are tracks 1-4; with Shift, tracks 5-8. */
        int t = (b == BTN_SEQ1 ? 0 : b == BTN_SEQ2 ? 1 : b == BTN_SEQ3 ? 2 : 3) + (shift ? 4 : 0);
        if (button_pressed(BTN_MUTE)) {
            seq.track[t].muted = !seq.track[t].muted;
            if (seq.track[t].muted) {
                seq_release_track(&seq, t);
            }
        } else {
            if (t != cur) {
                kbd_release_all();
            }
            cur = t;
            held.valid = false;
            page = clampi(page, 0, (cur_pat()->length - 1) / 16);
        }
        break;
    }
    case BTN_LEFT: case BTN_UP: case BTN_DOWN: case BTN_RIGHT: {
        int i = b == BTN_LEFT ? 0 : b == BTN_UP ? 1 : b == BTN_DOWN ? 2 : 3;
        if (b == BTN_RIGHT && held.valid && !shift && drift_track() && !kbd_view) {     /* the held lane's next page */
            held.page = (uint8_t)(held.page == HELD_MAIN ? HELD_STAGE : held.page == HELD_STAGE ? HELD_REPEAT : HELD_MAIN);
            held.paged = true;
            break;
        }
        if (b == BTN_LEFT && shift && held.valid && saga_track() && !kbd_view) {     /* delete the held stage */
            if (seq_saga_on(&cur_pat()->steps[held.x])) {
                char msg[24];
                snapshot();
                seq_release_track(&seq, cur);
                seq_saga_delete(cur_pat(), held.x);
                held.valid = false;
                snprintf(msg, sizeof(msg), "STAGE %d DELETED", held.x + 1);
                set_status(msg);
            }
            break;
        }
        if (b == BTN_RIGHT && held.valid && !shift && !kbd_view && !euclid_mode && !button_pressed(BTN_MOD)
            && !button_pressed(BTN_END) && seq_rep_applies(seq.track[cur].mode) && !(domino_track() && held.y < 2)) {  /* the held step's next page */
            int s = held_step();
            if (s < (saga_track() ? SEQ_MAX_STEPS : cur_pat()->length) && !seq_step_empty(&cur_pat()->steps[s])) {
                if (saga_track()) {                     /* stage, stage 2, repeat, accumulator */
                    held.page = (uint8_t)(held.page == HELD_MAIN ? HELD_STAGE : held.page == HELD_STAGE ? HELD_REPEAT
                                          : held.page == HELD_REPEAT ? HELD_ACCUM : HELD_MAIN);
                } else {
                    held.page = (uint8_t)((held.page + 1) % HELD_PAGES);
                }
                held.paged = true;
                break;
            }
        }
        if (button_pressed(BTN_MOD)) {  /* Mod + arrows: transpose just this page */
            transpose_page(b == BTN_UP ? 1 : b == BTN_DOWN ? -1 : b == BTN_RIGHT ? 12 : -12);
        } else if (shift) {             /* the arrows printed on the buttons: transpose */
            transpose(b == BTN_UP ? 1 : b == BTN_DOWN ? -1 : b == BTN_RIGHT ? 12 : -12);
        } else if (button_pressed(BTN_END)) {   /* hold End, press 16/32/48/64: track length */
            cur_pat()->length = (uint8_t)((i + 1) * 16);
            page = clampi(page, 0, i);
        } else if (i * 16 < cur_pat()->length) {
            page = i;
        }
        break;
    }
    case BTN_BACK:              /* Shift+Back = Config, like the label on the panel */
        menu_open = shift ? !menu_open : false;
        held.valid = false;
        break;
    case BTN_INIT:              /* Init = clear the track; Shift+Init = "x2", as printed on the panel */
        if (shift) {
            start_duplicate();
        } else {
            confirm = CONFIRM_CLEAR;
        }
        break;
    case BTN_RANDOM:
        if (shift) {
            if (euclid_mode) {
                euclid_mode = false;
            } else if (matrix_track() || layered_track()) {
                set_status(matrix_track() ? "NOT IN MATRIX" : "NOT IN THIS MODE");    /* it would wipe the track */
            } else {
                euclid_enter();
            }
        } else if (matrix_track() || seq.track[cur].mode == SEQ_MODE_STOCH) {
            random_roll();                      /* they have their own settings */
        } else {
            rnd_down = true;                    /* rolls on release, unless the encoders were turned */
            rnd_turned = false;
        }
        break;
    case BTN_COPY:
        if (held.valid && !shift) {             /* a held step: copy just that one */
            held.paged = true;                  /* letting go of it must not toggle the note */
            step_copy(held_step(), held.y);
        } else if (shift && layered_track()) {
            set_status("NOT IN THIS MODE");
        } else if (shift) {
            char msg[24];
            seq_page_copy(cur_pat(), page, &page_clip);
            page_clip_valid = true;
            snprintf(msg, sizeof(msg), "COPIED PAGE %d", page + 1);
            set_status(msg);
        } else {
            copy_down = true;                   /* the track, on release, unless a step is tapped meanwhile */
        }
        break;
    case BTN_PASTE:
        if (held.valid && !shift) {             /* a held step: paste the copied one over it */
            held.paged = true;
            step_paste(held_step(), held.y);
        } else if (shift && layered_track()) {
            set_status("NOT IN THIS MODE");
        } else if (shift && !page_clip_valid) {
            set_status("NO PAGE COPIED");
        } else if (shift) {
            char msg[24];
            snapshot();
            seq_release_track(&seq, cur);
            seq_page_paste(cur_pat(), page, &page_clip);
            euclid_mode = false;
            snprintf(msg, sizeof(msg), "PASTED PAGE %d", page + 1);
            set_status(msg);
        } else {
            paste_down = true;                  /* the same: on release */
        }
        break;
    case BTN_UNDO: {            /* Undo steps back, Shift + Undo steps forward again (10 levels each way) */
        int t = shift ? undo_redo(&history, &seq) : undo_undo(&history, &seq);
        if (t < 0) {
            set_status(shift ? "NOTHING TO REDO" : "NOTHING TO UNDO");
        } else {
            char msg[24];
            cur = t;
            page = clampi(page, 0, (cur_pat()->length - 1) / 16);
            snprintf(msg, sizeof(msg), "%s T%d  %d LEFT", shift ? "REDO" : "UNDO", t + 1,
                     shift ? history.redo_n : history.undo_n);
            set_status(msg);
        }
        break;
    }
    case BTN_SAVE:              /* the save dialog: pick a slot, name the project */
        project_open_save();
        break;
    case BTN_LOAD:              /* the project list */
        project_open_load();
        break;
    case BTN_ENC2:
        base_deg = 2 * scales[scale_i].count;
        break;
    default:
        break;
    }
}

static void poke(int enc)
{
    popup_enc = enc;
    popup_until = system_millis() + 900;
}

/* Drift's encoders: the piece as a whole, or a held lane. */
static void drift_encoders(void)
{
    seq_pattern_t *p = cur_pat();
    for (int i = 0; i < ENC_COUNT; i++) {
        int d = enc_read(i);
        if (!d) {
            continue;
        }
        poke(i);
        if (held.valid) {
            seq_dlane_t l;
            seq_drift_lane_get(p, held.x, &l);
            if (!held.changed) {
                snapshot();
                held.changed = true;
            }
            if (held.page == HELD_STAGE) {              /* how often, how likely, how long, which notes */
                if (i == 0) {
                    l.rate = (uint8_t)clampi(l.rate + d, 0, SEQ_DRIFT_RATES - 1);
                } else if (i == 1) {
                    l.chance = (uint8_t)clampi(l.chance + d, 0, 21);
                } else if (i == 2) {
                    l.len = (uint8_t)clampi(l.len + d, 0, 20);
                } else {
                    l.notes = (uint8_t)clampi(l.notes + d, 0, SEQ_DRIFT_NOTESETS - 1);
                }
            } else if (held.page == HELD_REPEAT) {      /* range, phrase, velocity variation */
                if (i == 0) {
                    l.range = (uint8_t)clampi(l.range + d, 0, 3);
                } else if (i == 1) {
                    l.phrase = (uint8_t)clampi(l.phrase + d, 0, 16);
                } else if (i == 2) {
                    l.vary = (uint8_t)clampi(l.vary + d, 0, 11);
                }
            } else if (i == 0) {
                l.role = (uint8_t)clampi(l.role + d, 0, SEQ_DRIFT_ROLES - 1);
            } else if (i == 1) {
                seq_release_track(&seq, cur);           /* its note ends on the channel it started on */
                l.chan = (uint8_t)clampi(l.chan + d, 0, 15);
            } else if (i == 2) {
                l.octave = (uint8_t)clampi(l.octave + d, 0, 4);
            } else {
                l.level = (uint8_t)clampi(l.level + d * 5, 5, 125);
            }
            seq_drift_lane_set(p, held.x, &l);
        } else {
            seq_drift_t g;
            seq_drift_get(p, &g);
            snapshot_burst((uint8_t)(1 + i));
            if (i == 0) {
                g.density = (uint8_t)clampi(g.density + d * 5, 0, 100);
            } else if (i == 1) {
                g.length = (uint8_t)clampi(g.length + d * 5, 10, 100);
            } else if (i == 2) {
                g.change = (uint8_t)clampi(g.change + d * 5, 0, 100);
            } else {
                g.bright = (uint8_t)clampi(g.bright + d, 0, 4);
            }
            seq_drift_set(p, &g);
        }
    }
}

/* Letting go of Arp or LFO without having turned an encoder switches it on or off. */
static void on_button_release(button_t b)
{
    seq_track_t *tk = &seq.track[cur];
    char msg[24];
    if (b == BTN_COPY) {
        if (copy_down) {
            copy_down = false;
            track_copy();
        }
    } else if (b == BTN_PASTE) {
        if (paste_down && !paste_used) {
            track_paste();
        }
        paste_down = paste_used = false;
    } else if (b == BTN_RANDOM && rnd_down) {
        rnd_down = false;
        if (!rnd_turned) {
            random_roll();
        }
    } else if (b == BTN_ARP && arp_down) {
        arp_down = false;
        if (!arp_turned) {
            if (tk->mode == SEQ_MODE_MULTI || tk->mode == SEQ_MODE_MATRIX) {
                set_status(tk->mode == SEQ_MODE_MULTI ? "NO ARP IN MULTI" : "NO ARP IN MATRIX");
                return;
            }
            tk->arp.on = !tk->arp.on;
            seq_release_track(&seq, cur);
            seq_live_clear(&seq, cur);
            kbd_release_all();
            set_status(tk->arp.on ? "ARP ON" : "ARP OFF");
        }
    } else if (b == BTN_LFO && lfo_down) {
        lfo_down = false;
        if (!lfo_turned) {
            tk->lfo.on = !tk->lfo.on;
            tk->lfo_cc = -1;
            set_status(tk->lfo.on ? "LFO ON" : "LFO OFF");
        }
    } else if (b == BTN_DIVISION) {
        if (div_down) {
            div_down = false;
            if (!div_turned) {
                snprintf(msg, sizeof(msg), "T%d DIVISION %s", cur + 1, seq_div_name(tk->div));
                set_status(msg);
            }
        }
        if (clk_down) {
            clk_down = false;
            if (!clk_turned) {
                snprintf(msg, sizeof(msg), "CLOCK %s", clock_names[src]);
                set_status(msg);
            }
        }
    }
}

/* While Arp, LFO, Division or Port/Clk is held the encoders are its settings. */
static void fx_encoders(void)
{
    seq_track_t *tk = &seq.track[cur];
    for (int i = 0; i < ENC_COUNT; i++) {
        int d = enc_read(i);
        if (d == 0) {
            continue;
        }
        if (arp_down) {
            poke(i);
            arp_turned = true;
            seq_arp_t *a = &tk->arp;
            switch (i) {
            case 0: a->pattern = (uint8_t)clampi(a->pattern + d, 0, SEQ_ARP_PATTERNS - 1); break;
            case 1: a->rate = (uint8_t)clampi(a->rate + d, 0, SEQ_ARP_RATES - 1); break;
            case 2: a->octaves = (uint8_t)clampi(a->octaves + d, 1, 4); break;
            default: a->len = (uint8_t)clampi(a->len + d, 0, SEQ_ARP_LEN_NEXT); break;
            }
        } else if (rnd_down) {
            if (i == 1 && !multi_track()) {
                continue;                       /* lanes: Multi only */
            }
            poke(i);
            rnd_turned = true;
            switch (i) {
            case 0: {                           /* AUTO sits below 0 %; 5 % a click */
                int v = rnd_set.density < 0 ? -5 : rnd_set.density;
                v = clampi(v + d * 5, -5, 100);
                rnd_set.density = (int8_t)(v < 0 ? SEQ_RND_AUTO : v);
                break;
            }
            case 1: rnd_set.max_notes = (uint8_t)clampi(rnd_set.max_notes + d, 1, SEQ_LANES); break;
            case 2: rnd_set.vel_lo = (uint8_t)clampi(rnd_set.vel_lo + d * 2, 1, rnd_set.vel_hi); break;
            default: rnd_set.vel_hi = (uint8_t)clampi(rnd_set.vel_hi + d * 2, rnd_set.vel_lo, 127); break;
            }
        } else if (lfo_down) {
            poke(i);
            lfo_turned = true;
            seq_lfo_t *l = &tk->lfo;
            switch (i) {
            case 0: l->shape = (uint8_t)clampi(l->shape + d, 0, SEQ_LFO_SHAPES - 1); break;
            case 1: l->rate = (uint8_t)clampi(l->rate + d, 0, SEQ_LFO_RATES - 1); break;
            case 2: l->depth = (uint8_t)clampi(l->depth + d * 5, 0, 100); break;
            default:
                l->dest = (uint8_t)clampi(l->dest + d, 0, SEQ_LFO_DESTS - 1);
                tk->lfo_cc = -1;
                break;
            }
        } else if (div_down) {
            if (i == 0) {                       /* the only cell: the track's clock division */
                poke(0);
                div_turned = true;
                tk->div = (uint8_t)clampi(tk->div + d, 0, SEQ_DIVS - 1);
            }
        } else if (clk_down) {
            poke(i);
            clk_turned = true;
            switch (i) {
            case 0: set_clock_source((clock_src_t)clampi((int)src + d, 0, CLK_COUNT - 1)); break;
            case 1: seq.opts.clk_out = (uint8_t)clampi(seq.opts.clk_out + d, 0, SEQ_CLK_OUTS - 1); break;
            case 2: seq.opts.midi_clock = (uint8_t)clampi(seq.opts.midi_clock + d, 0, 2); break;
            default: seq.opts.start_stop = d > 0; break;
            }
        }
    }
}

static void on_encoders(void)
{
    if (confirm != CONFIRM_NONE) {
        for (int i = 0; i < ENC_COUNT; i++) {
            enc_read(i);
        }
        return;
    }
    if (proj_mode != PROJ_NONE) {
        int d = enc_read(0);                    /* encoder 1: the slot */
        if (d != 0) {
            proj_sel = clampi(proj_sel + d, 0, PROJECT_COUNT - 1);
            proj_slot_moved();
        }
        d = enc_read(1);                        /* encoder 2: the cursor */
        if (d != 0 && proj_mode == PROJ_SAVE) {
            proj_cursor = clampi(proj_cursor + d, 0, PROJECT_NAME_LEN - 1);
        }
        d = enc_read(2);                        /* encoder 3: change the character under the cursor */
        if (d != 0 && proj_mode == PROJ_SAVE) {
            const char *at = strchr(UI_KEYS, proj_name[proj_cursor]);
            int idx = at && proj_name[proj_cursor] ? (int)(at - UI_KEYS) : 0;
            idx = ((idx + d) % UI_KEY_COUNT + UI_KEY_COUNT) % UI_KEY_COUNT;
            proj_name[proj_cursor] = UI_KEYS[idx];
            proj_name_typed = true;
        }
        enc_read(3);
        return;
    }
    if (grid_open) {
        grid_encoders();
        return;
    }
    if (asg_open) {
        asg_encoders();
        return;
    }
    if (perf_open) {
        perf_encoders();
        return;
    }
    if (mod_open) {
        mod_encoders();
        return;
    }
    if (arr_open) {
        arr_encoders();
        return;
    }
    if (pat_open) {
        for (int i = 0; i < 4; i++) {
            enc_read(i);
        }
        return;
    }
    if (menu_open) {                    /* encoder 1 picks the row, encoder 2 changes it */
        int ids[MENU_MAXROWS];
        int rows = menu_ids(ids);
        menu_sel = clampi(menu_sel + enc_read(0), 0, rows - 1);
        int change = enc_read(1);
        if (change != 0) {
            menu_change(ids[menu_sel], change);
            rows = menu_ids(ids);               /* a mode change adds or removes rows */
            menu_sel = clampi(menu_sel, 0, rows - 1);
        }
        enc_read(2);
        enc_read(3);
        return;
    }
    bool shift = button_pressed(BTN_SHIFT);
    if (clk_down || (!shift && (arp_down || lfo_down || div_down || rnd_down))) {
        fx_encoders();
        return;
    }
    if (!shift && matrix_track() && !kbd_view) {     /* matrix, length, speed, base note */
        seq_track_t *tk = &seq.track[cur];
        int d;
        if ((d = enc_read(0)) != 0) {
            poke(0);
            mx_sel = clampi(mx_sel + d, 0, SEQ_MX - 1);
        }
        if ((d = enc_read(1)) != 0) {
            poke(1);
            if (mx_held >= 0 && mx_held_track == cur && mx_sel == MX_PROB) {            /* a held cell: its percentage or trig condition */
                uint8_t *cell = &tk->mx.cell[MX_PROB][mx_held];
                int idx = clampi(seq_mx_prob_index(*cell) + d, 0, seq_mx_prob_count() - 1);
                uint8_t want = seq_mx_prob_value(idx);
                if (want != *cell) {
                    if (!mx_held_edited) {
                        snapshot();
                        mx_held_edited = true;
                    }
                    *cell = want;
                }
            } else if (mx_held >= 0 && mx_held_track == cur && mx_sel == MX_NOTE) {    /* a held cell: its ratchet instead of the length */
                uint8_t *cell = &tk->mx.cell[MX_NOTE][mx_held];
                int code = clampi(SEQ_MX_RAT(*cell) + d, 0, SEQ_MX_RAT_CODES - 1);
                if (code != SEQ_MX_RAT(*cell)) {
                    if (!mx_held_edited) {
                        snapshot();
                        mx_held_edited = true;
                    }
                    *cell = (uint8_t)((*cell & 0x1F) | code << 5);
                }
            } else {
                snapshot_burst(1);
                tk->mx.len[mx_sel] = (uint8_t)clampi(tk->mx.len[mx_sel] + d, 1, SEQ_MX_CELLS);
            }
        }
        if ((d = enc_read(2)) != 0) {
            poke(2);
            snapshot_burst(2);
            tk->mx.speed[mx_sel] = (uint8_t)clampi(tk->mx.speed[mx_sel] + d, 0, SEQ_MX_SPEEDS - 1);
        }
        if ((d = enc_read(3)) != 0) {
            poke(3);
            tk->mx_base = (uint8_t)clampi(tk->mx_base + d * 12, 12, 108);   /* an octave a click */
        }
        return;
    }
    seq_pattern_t *p = cur_pat();
    int step = held_step();
    if (drift_track() && !shift && !kbd_view) {
        drift_encoders();
    }
    bool edit_step = held.valid && step < held_limit(p) && !shift && !drift_track()
                     && !seq_step_empty(&p->steps[step]);
    seq_step_t *st = edit_step ? &p->steps[step] : NULL;
    /* Shift while a step is held: Enc 1 is that step's lock (a control change value), empty steps included. */
    seq_step_t *lk = (held.valid && step < held_limit(p) && shift && !euclid_mode && !held_note_step() && !saga_track() && !drift_track())
                     ? &p->steps[step] : NULL;

    int d;
    if (st && saga_track() && (held.page == HELD_MAIN || held.page == HELD_STAGE)) {
        for (int i = 0; i < ENC_COUNT; i++) {
            if ((d = enc_read(i)) == 0) {
                continue;
            }
            poke(i);
            if (!held.changed) {
                snapshot();             /* one undo level for the whole gesture */
                held.changed = true;
            }
            if (held.page == HELD_MAIN) {               /* duration, velocity, gate, probability */
                if (i == 0) {
                    seq_saga_set_dur(st, seq_saga_dur(st) + d);
                } else if (i == 1) {
                    st->vel = (uint8_t)clampi(st->vel + d, 1, 127);
                } else if (i == 2) {
                    st->gate = (uint8_t)clampi(st->gate + d * 5, 5, 100);
                } else {
                    st->prob = seq_cond_value(clampi(seq_cond_index(st->prob) + d, 0, seq_cond_count() - 1));
                }
            } else if (i == 0) {                        /* timing, random range, ratchet */
                seq_nudge_set(st, seq_nudge_step(seq_nudge_get(st), d));
            } else if (i == 1) {
                seq_saga_set_rand(st, seq_saga_rand(st) + d);
            } else if (i == 2) {
                st->rat = (uint8_t)((st->rat & 0xF0) | SEQ_RAT_MAKE(clampi(SEQ_RAT_HITS(st) + d, 1, 4), SEQ_RAT_RAMP(st)));
            }
        }
    }
    if (st && held.page != HELD_MAIN && held.page != HELD_STAGE) {         /* a held step's repeat or accumulator page */
        for (int i = 0; i < ENC_COUNT; i++) {
            if ((d = enc_read(i)) == 0 || (held.page == HELD_REPEAT ? i > 2 : i > 0)) {
                continue;
            }
            poke(i);
            int hits = SEQ_REP_HITS(st), len = SEQ_REP_LEN(st), ramp = SEQ_REP_RAMP(st);
            int amt = st->acc;
            if (held.page == HELD_ACCUM) {
                amt = clampi(amt + d, -SEQ_ACC_MAX, SEQ_ACC_MAX);
            } else if (i == 0) {
                hits = clampi(hits + d, 1, SEQ_REP_MAX);
            } else if (i == 1) {
                len = clampi(len + d, 1, SEQ_REP_MAX);
            } else {
                ramp = clampi(ramp + d, 0, 2);
            }
            if (!held.changed) {
                snapshot();             /* one undo level for the whole gesture */
                held.changed = true;
            }
            st->rep = SEQ_REP_MAKE(hits, len, ramp);
            st->acc = (int8_t)amt;
            held.edited = true;
        }
        return;
    }
    if ((d = enc_read(0)) != 0) {
        poke(0);
        if (lk) {
            if (!held.edited) {
                snapshot();
            }
            int v = lk->lock;
            if (v > 127) {                      /* none yet: the first click up starts at the middle */
                v = d > 0 ? 64 : v;
            } else {
                v += d * 2;
                v = v < 0 ? SEQ_LOCK_NONE : v > 127 ? 127 : v;
            }
            lk->lock = (uint8_t)v;
            held.edited = true;
        } else if (shift) {
            bpm = clampi(bpm + d, 20, 300);
        } else if (euclid_mode) {
            euclid_state_t *s = euclid_cur();
            s->hits = (uint8_t)clampi(s->hits + d, 0, s->steps);
            euclid_apply();
        } else if (st) {
            if (!held.edited) {
                snapshot();             /* one undo level for the whole gesture */
            }
            st->vel = (uint8_t)clampi(st->vel + d * 2, 1, 127);
            held.edited = true;
        } else {
            p->def_vel = (uint8_t)clampi(p->def_vel + d * 2, 1, 127);
        }
    }
    if ((d = enc_read(1)) != 0) {
        poke(1);
        if (lk) {                               /* Shift + a held step: its micro-timing */
            if (!held.edited) {
                snapshot();
            }
            seq_nudge_set(lk, seq_nudge_step(seq_nudge_get(lk), d));
            held.edited = true;
        } else if (shift) {
            seq.swing = (uint8_t)clampi(seq.swing + d, 50, 75);
        } else if (euclid_mode) {
            euclid_state_t *s = euclid_cur();
            s->steps = (uint8_t)clampi(s->steps + d, 1, EUCLID_MAX_STEPS);
            s->hits = (uint8_t)clampi(s->hits, 0, s->steps);
            s->rot = (int8_t)(s->rot % s->steps);
            euclid_apply();
        } else if (st) {                        /* a held step: ratchet (off, 2-4 hits, flat / louder / softer) */
            if (!held.edited) {
                snapshot();
            }
            int hits = SEQ_RAT_HITS(st), ramp = SEQ_RAT_RAMP(st);
            int idx = hits < 2 ? 0 : 1 + ramp * 3 + (hits - 2);
            idx = clampi(idx + d, 0, 9);
            st->rat = (uint8_t)((st->rat & 0xF0) | (idx == 0 ? 0 : SEQ_RAT_MAKE(2 + (idx - 1) % 3, (idx - 1) / 3)));      /* the timing nudge in the top bits stays */
            held.edited = true;
        } else {
            /* one row per click; hold Mod to jump a whole octave */
            base_deg = clampi(base_deg + d * (button_pressed(BTN_MOD) ? scales[scale_i].count : 1),
                              0, base_deg_max());
        }
    }
    if ((d = enc_read(2)) != 0) {
        poke(2);
        if (shift) {
            int low = deg_note(base_deg);
            scale_i = clampi(scale_i + d, 0, SCALE_COUNT - 1);
            base_deg = deg_at_or_below(low);
        } else if (euclid_mode) {
            euclid_state_t *s = euclid_cur();
            s->rot = (int8_t)(((s->rot + d) % s->steps + s->steps) % s->steps);
            euclid_apply();
        } else if (st) {
            if (!held.edited) {
                snapshot();             /* one undo level for the whole gesture */
            }
            st->gate = seq_gate_step(st->gate, d, button_pressed(BTN_MOD));
            held.edited = true;
        } else {
            p->def_gate = seq_gate_step(p->def_gate, d, button_pressed(BTN_MOD));
        }
    }
    if ((d = enc_read(3)) != 0) {
        poke(3);
        if (shift) {
            int low = deg_note(base_deg);
            root = ((root + d) % 12 + 12) % 12;
            base_deg = deg_at_or_below(low);
        } else if (euclid_mode && multi_track()) {
            euclid_select_lane(clampi(eu_lane[cur] + d, 0, SEQ_LANES - 1));
        } else if (st) {
            if (!held.edited) {
                snapshot();             /* one undo level for the whole gesture */
            }
            st->prob = seq_cond_value(clampi(seq_cond_index(st->prob) + d, 0, seq_cond_count() - 1));     /* the Elektron-style list: percentages, then trig conditions */
            held.edited = true;
        } else if (kbd_view && !multi_track()) {
            kbd_release_all();                  /* the pads change meaning */
            kbd_layout = (uint8_t)clampi(kbd_layout + d, 0, KL_COUNT - 1);
            set_status(kbd_layout_names[kbd_layout]);
        } else {
            p->dir = (uint8_t)(((int)p->dir + d) % SEQ_DIR_COUNT + SEQ_DIR_COUNT) % SEQ_DIR_COUNT;
        }
    }
}

/* ---------------------------------------------------------------- display */

/* What each encoder does right now, shown in the four cells at the bottom. */
static void fill_cells(ui_model_t *m, bool shift)
{
    static const char *const shift_l[4] = {"BPM", "SWING", "SCALE", "ROOT"};
    static const char *const euclid_l[4] = {"HITS", "LEN", "ROT", "DIR"};
    static const char *const step_l[4] = {"VEL", "RATCH", "GATE", "PROB"};
    static const char *const note_l[4] = {"VEL", "LOW", "GATE", "DIR"};
    const seq_pattern_t *p = layered_track() ? cur_pat() : view_pat(false);
    int step = held_step();
    const seq_step_t *st = (held.valid && step < held_limit(p) && !seq_step_empty(&p->steps[step]))
                           ? &p->steps[step] : NULL;
    const seq_step_t *lk = (held.valid && step < held_limit(p) && shift && !euclid_mode && !held_note_step() && !saga_track() && !drift_track())
                           ? &p->steps[step] : NULL;

    if (drift_track() && !shift && !kbd_view && !clk_down && !div_down && !arp_down && held.valid) {
        static const char *const lane_l[4] = {"ROLE", "CHAN", "OCT", "LEVEL"};
        seq_dlane_t l;
        seq_drift_lane_get(cur_pat(), held.x, &l);
        static const char *const page2_l[4] = {"RATE", "CHNCE", "LEN", "NOTES"};
        static const char *const page3_l[4] = {"RANGE", "PHRS", "VEL", NULL};
        static const char *const sets[SEQ_DRIFT_NOTESETS] = {"AUTO", "ROOT", "5TH", "CHORD", "COLOR", "SCALE"};
        if (held.page == HELD_STAGE) {
            memcpy(m->label, page2_l, sizeof(page2_l));
            for (int i = 0; i < 3; i++) {
                snprintf(m->value[i], 9, "AUTO");
            }
            if (l.rate) {
                snprintf(m->value[0], 9, "%d", seq_drift_beats(l.rate));
            }
            if (l.chance) {
                snprintf(m->value[1], 9, "%d%%", (l.chance - 1) * 5);
            }
            if (l.len) {
                snprintf(m->value[2], 9, "%d%%", l.len * 10);
            }
            snprintf(m->value[3], 9, "%s", sets[l.notes]);
        } else if (held.page == HELD_REPEAT) {
            memcpy(m->label, page3_l, sizeof(page3_l));
            for (int i = 0; i < 3; i++) {
                snprintf(m->value[i], 9, "AUTO");
            }
            if (l.range) {
                snprintf(m->value[0], 9, "%dOCT", l.range);
            }
            if (l.phrase) {
                snprintf(m->value[1], 9, "%d", l.phrase);
            }
            if (l.vary) {
                snprintf(m->value[2], 9, "%d", (l.vary - 1) * 5);
            }
        } else {
            memcpy(m->label, lane_l, sizeof(lane_l));
            snprintf(m->value[0], 9, "%s", drift_roles[l.role]);
            snprintf(m->value[1], 9, "%d", l.chan + 1);
            snprintf(m->value[2], 9, "%+d", l.octave - 2);
            snprintf(m->value[3], 9, "%d%%", l.level);
        }
    } else if (drift_track() && !shift && !kbd_view && !clk_down && !div_down && !arp_down) {
        static const char *const drift_l[4] = {"DENS", "LEN", "EVOLV", "BRITE"};
        seq_drift_t g;
        seq_drift_get(cur_pat(), &g);
        memcpy(m->label, drift_l, sizeof(drift_l));
        snprintf(m->value[0], 9, "%d%%", g.density);
        snprintf(m->value[1], 9, "%d%%", g.length);
        snprintf(m->value[2], 9, "%d%%", g.change);
        snprintf(m->value[3], 9, "%+d", g.bright - 2);
    } else if (saga_track() && st && !shift && (held.page == HELD_MAIN || held.page == HELD_STAGE)) {
        static const char *const stage_l[4] = {"DUR", "VEL", "GATE", "PROB"};
        static const char *const stage2_l[4] = {"TIME", "RAND", "RATCH", NULL};
        if (held.page == HELD_MAIN) {
            memcpy(m->label, stage_l, sizeof(stage_l));
            snprintf(m->value[0], 9, "%d", seq_saga_dur(st));
            snprintf(m->value[1], 9, "%d", st->vel);
            snprintf(m->value[2], 9, "%d%%", st->gate);
            seq_cond_name(st->prob, m->value[3]);
        } else {
            memcpy(m->label, stage2_l, sizeof(stage2_l));
            seq_nudge_name(seq_nudge_get(st), m->value[0]);
            snprintf(m->value[1], 9, "%d", seq_saga_rand(st));
            seq_ratchet_name(st, m->value[2]);
        }
    } else if (lk) {                                   /* Shift + a held step: its lock, then the usual Shift cells */
        static const char *const lock_l[4] = {"LOCK", "TIME", "SCALE", "ROOT"};
        memcpy(m->label, lock_l, sizeof(lock_l));
        if (lk->lock > 127) {
            snprintf(m->value[0], 9, "OFF");
        } else {
            snprintf(m->value[0], 9, "%d", lk->lock);
        }
        seq_nudge_name(seq_nudge_get(lk), m->value[1]);
        snprintf(m->value[2], 9, "%s", scales[scale_i].abbr);
        snprintf(m->value[3], 9, "%s", note_names[root]);
    } else if (clk_down) {
        static const char *const clk_l[4] = {"SRC", "OUT", "MCLK", "S/S"};
        static const char *const src_short[CLK_COUNT] = {"INT", "MIDI", "JK 4", "JK 24"};
        memcpy(m->label, clk_l, sizeof(clk_l));
        snprintf(m->value[0], 9, "%s", src_short[src]);
        snprintf(m->value[1], 9, "%d", clk_ppqn[seq.opts.clk_out % SEQ_CLK_OUTS]);
        snprintf(m->value[2], 9, "%s", seq.opts.midi_clock == 2 ? "ALL" : mclk_names[seq.opts.midi_clock % 3]);
        snprintf(m->value[3], 9, "%s", seq.opts.start_stop ? "ON" : "OFF");
    } else if (!shift && div_down) {
        static const char *const div_l[4] = {"DIV", NULL, NULL, NULL};
        memcpy(m->label, div_l, sizeof(div_l));
        snprintf(m->value[0], 9, "%s", seq_div_name(seq.track[cur].div));
    } else if (!shift && arp_down) {
        static const char *const arp_l[4] = {"PATT", "RATE", "OCT", "LEN"};
        const seq_arp_t *a = &seq.track[cur].arp;
        memcpy(m->label, arp_l, sizeof(arp_l));
        snprintf(m->value[0], 9, "%s", seq_arp_pattern_name(a->pattern));
        snprintf(m->value[1], 9, "%s", seq_arp_rate_name(a->rate));
        snprintf(m->value[2], 9, "%d", a->octaves);
        arp_len_text(m->value[3], a->len);
    } else if (!shift && rnd_down) {
        static const char *const rnd_l[4] = {"DENS", "LANES", "VEL LO", "VEL HI"};
        memcpy(m->label, rnd_l, sizeof(rnd_l));
        if (rnd_set.density < 0) {
            snprintf(m->value[0], 9, "AUTO");
        } else {
            snprintf(m->value[0], 9, "%d%%", rnd_set.density);
        }
        if (multi_track()) {
            snprintf(m->value[1], 9, "%d", rnd_set.max_notes);
        } else {
            m->label[1] = NULL;
        }
        snprintf(m->value[2], 9, "%d", rnd_set.vel_lo);
        snprintf(m->value[3], 9, "%d", rnd_set.vel_hi);
    } else if (!shift && lfo_down) {
        static const char *const lfo_l[4] = {"SHAPE", "RATE", "DEPTH", "DEST"};
        const seq_lfo_t *l = &seq.track[cur].lfo;
        memcpy(m->label, lfo_l, sizeof(lfo_l));
        snprintf(m->value[0], 9, "%s", seq_lfo_shape_name(l->shape));
        snprintf(m->value[1], 9, "%s", seq_lfo_rate_name(l->rate));
        snprintf(m->value[2], 9, "%d%%", l->depth);
        snprintf(m->value[3], 9, "%s", seq_lfo_dest_name(l->dest));
    } else if (shift) {
        memcpy(m->label, shift_l, sizeof(shift_l));
        snprintf(m->value[0], 9, "%d", bpm);
        snprintf(m->value[1], 9, "%d%%", seq.swing);
        snprintf(m->value[2], 9, "%s", scales[scale_i].abbr);
        snprintf(m->value[3], 9, "%s", note_names[root]);
    } else if (matrix_track() && !kbd_view) {
        static const char *const matrix_l[4] = {"GRID", "LEN", "SPEED", "BASE"};
        const seq_matrix_t *mx = &seq.track[cur].mx;
        memcpy(m->label, matrix_l, sizeof(matrix_l));
        snprintf(m->value[0], 9, "%s", mx_names[mx_sel]);
        snprintf(m->value[1], 9, "%d", mx->len[mx_sel]);
        if (mx_held >= 0 && mx_held_track == cur && mx_sel == MX_NOTE) {
            m->label[1] = "RATCH";
            snprintf(m->value[1], 9, "%s", seq_mx_rat_name(SEQ_MX_RAT(mx->cell[MX_NOTE][mx_held])));
        }
        if (mx_held >= 0 && mx_held_track == cur && mx_sel == MX_PROB) {
            m->label[1] = "PROB";
            seq_mx_prob_name(mx->cell[MX_PROB][mx_held], m->value[1]);
        }
        snprintf(m->value[2], 9, "%s", seq_mx_speed_name(mx->speed[mx_sel]));
        note_str(m->value[3], seq_mx_root_note(&seq, cur));
    } else if (euclid_mode) {
        memcpy(m->label, euclid_l, sizeof(euclid_l));
        const euclid_state_t *s = euclid_cur();
        snprintf(m->value[0], 9, "%d", s->hits);
        snprintf(m->value[1], 9, "%d", s->steps);
        snprintf(m->value[2], 9, "%d", s->rot);
        if (multi_track()) {
            m->label[3] = "LANE";
            snprintf(m->value[3], 9, "%d", eu_lane[cur] + 1);
        } else {
            snprintf(m->value[3], 9, "%s", dir_names[p->dir]);
        }
    } else if (st && held.page == HELD_REPEAT) {
        static const char *const rep_l[4] = {"HITS", "LEN", "RAMP", NULL};
        static const char *const ramp_n[3] = {"FLAT", "UP", "DOWN"};
        memcpy(m->label, rep_l, sizeof(rep_l));
        snprintf(m->value[0], 9, "%d", SEQ_REP_HITS(st));
        snprintf(m->value[1], 9, "%d ST", SEQ_REP_LEN(st));
        if (saga_track()) {                     /* a stage's duration is its length */
            m->label[1] = NULL;
        }
        snprintf(m->value[2], 9, "%s", ramp_n[SEQ_REP_RAMP(st) % 3]);
    } else if (st && held.page == HELD_ACCUM) {
        static const char *const acc_l[4] = {"ACCUM", NULL, NULL, NULL};
        memcpy(m->label, acc_l, sizeof(acc_l));
        if (st->acc) {
            snprintf(m->value[0], 9, "%+d", st->acc);
        } else {
            snprintf(m->value[0], 9, "OFF");
        }
    } else {
        memcpy(m->label, st ? step_l : note_l, sizeof(step_l));
        snprintf(m->value[0], 9, "%d", st ? st->vel : p->def_vel);
        int low = deg_note(base_deg);
        if (st) {
            seq_ratchet_name(st, m->value[1]);
        } else if (low <= 127) {
            note_str(m->value[1], low);         /* the bottom pad's note, e.g. C3 */
        } else {
            snprintf(m->value[1], 9, "--");
        }
        seq_gate_text(st ? st->gate : p->def_gate, m->value[2]);
        if (st) {
            seq_cond_name(st->prob, m->value[3]);
        } else if (kbd_view && !multi_track()) {
            m->label[3] = "KEYS";
            static const char *const short_names[KL_COUNT] = {"SCALE", "CHROM", "PIANO", "SC OCT"};
            snprintf(m->value[3], 9, "%s", short_names[kbd_layout]);
        } else {
            snprintf(m->value[3], 9, "%s", dir_names[p->dir]);
        }
    }
}

static void build_model(ui_model_t *m, uint32_t now)
{
    bool shift = button_pressed(BTN_SHIFT);
    const seq_pattern_t *p = view_pat(true);
    int step = held_step();
    bool step_held = held.valid && !euclid_mode && step < p->length;

    memset(m, 0, sizeof(*m));
    m->pat = p;
    m->track = cur;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        m->muted[t] = seq.track[t].muted;
    }
    m->running = running;
    m->bpm = bpm;
    m->clock = clock_names[src];
    m->mode = mode_names[seq.track[cur].mode];
    m->pos = running ? seq.track[cur].ppos : -1;
    m->page = page;
    m->held_step = step_held ? step : -1;
    fill_cells(m, shift);
    if (matrix_track()) {
        const seq_matrix_t *mx = &seq.track[cur].mx;
        m->matrix = true;
        m->mx_sel = mx_sel;
        memcpy(m->mx_cell, mx->cell, sizeof(m->mx_cell));
        memcpy(m->mx_len, mx->len, sizeof(m->mx_len));
        for (int k = 0; k < SEQ_MX; k++) {
            m->mx_pos[k] = running ? seq_mx_index(&seq, cur, k) : -1;
        }
    }

    if (grid_open && grid_serial) {             /* the monome grid: the USB link, what has come in and gone out */
        static const char *const mon_l[4] = {"USB", "IN", "KEYS", "SIZE"};
        memcpy(m->label, mon_l, sizeof(mon_l));
        snprintf(m->value[0], 9, "%s", monome_usb_ready() ? "OPEN" : "WAIT");
        snprintf(m->value[1], 9, "%lu", (unsigned long)grid_rx % 1000);
        snprintf(m->value[2], 9, "%lu", (unsigned long)grid_tx % 1000);
        snprintf(m->value[3], 9, "16X8");
        m->matrix = false;
    } else if (grid_open) {                     /* how much has gone each way */
        static const char *const grid_l[4] = {"IN", "OUT", "CH", "NOTE"};
        memcpy(m->label, grid_l, sizeof(grid_l));
        snprintf(m->value[0], 9, "%lu", (unsigned long)grid_rx % 1000);
        snprintf(m->value[1], 9, "%lu", (unsigned long)grid_tx % 1000);
        snprintf(m->value[2], 9, "%d", GRID_CH + 1);
        snprintf(m->value[3], 9, "0-127");
        m->matrix = false;
    } else if (asg_open) {                      /* the selected output's parameters in the cells */
        asg_cells(m->label, m->value);
        m->matrix = false;
    } else if (perf_open) {                     /* the four macros in the cells; the header boxes show what is silent */
        static const char *const perf_l[4] = {"TRANS", "GATE", "DENS", "HUMAN"};
        const seq_perf_t *pf = &seq.perf;
        memcpy(m->label, perf_l, sizeof(perf_l));
        snprintf(m->value[0], 9, "%+d", pf->m_transpose);
        snprintf(m->value[1], 9, "%d%%", pf->m_gate);
        snprintf(m->value[2], 9, "%d%%", pf->m_dens);
        snprintf(m->value[3], 9, "%d%%", pf->m_hum);
        m->matrix = false;
        for (int t = 0; t < SEQ_TRACKS; t++) {
            m->muted[t] = seq.track[t].muted || seq_perf_muted(&seq, t);
        }
    }

    /* The line under the overview: a message, else what is most useful right now. */
    if (now < status_until) {
        snprintf(m->info, sizeof(m->info), "%s", status);
        m->info_message = true;
    } else if (grid_open && grid_serial) {
        snprintf(m->info, sizeof(m->info), "MONOME GRID  USB SERIAL");
    } else if (grid_open) {
        snprintf(m->info, sizeof(m->info), "GRID CH16 NOTE=Y*16+X");
    } else if (asg_open) {
        asg_info(m->info, sizeof(m->info));
    } else if (perf_open) {
        perf_info(m->info, sizeof(m->info));
    } else if (rnd_down) {
        snprintf(m->info, sizeof(m->info), "RANDOM SETTINGS");
    } else if (arp_down || lfo_down || div_down || clk_down) {
        const seq_track_t *tk = &seq.track[cur];
        if (clk_down) {
            snprintf(m->info, sizeof(m->info), "CLOCK AND SYNC");
        } else if (div_down) {
            snprintf(m->info, sizeof(m->info), "T%d CLOCK DIVISION", cur + 1);
        } else if (arp_down) {
            snprintf(m->info, sizeof(m->info), "ARP T%d %s", cur + 1, tk->arp.on ? "ON" : "OFF");
        } else {
            snprintf(m->info, sizeof(m->info), "LFO T%d %s CC%d", cur + 1, tk->lfo.on ? "ON" : "OFF", tk->lfo.cc);
        }
    } else if (pat_open) {
        snprintf(m->info, sizeof(m->info), "PATTERN %d %s", seq.pattern + 1, seq_pattern_used(&seq, seq.pattern) ? "" : "(EMPTY)");
    } else if (kbd_view) {
        snprintf(m->info, sizeof(m->info), "%s %s %s%s", rec_armed ? "REC" : "KEYS", note_names[root],
                 multi_track() ? scales[scale_i].abbr : kbd_layout_names[kbd_layout], hold_on ? " HOLD" : "");
    } else if (drift_track()) {
        seq_drift_t g;
        seq_drift_get(cur_pat(), &g);
        if (held.valid) {
            seq_dlane_t l;
            seq_drift_lane_get(cur_pat(), held.x, &l);
            snprintf(m->info, sizeof(m->info), "LANE %d %s CH%d", held.x + 1, l.on ? "ON" : "OFF", l.chan + 1);
        } else {
            snprintf(m->info, sizeof(m->info), "CHORD %s%s", note_names[seq_drift_root(&seq, cur_pat())], g.frozen ? "  FROZEN" : "");
        }
    } else if (saga_track() && !step_held) {
        snprintf(m->info, sizeof(m->info), "TOTAL %d STEPS", seq_saga_total(cur_pat()));
    } else if (domino_track() && !step_held) {
        snprintf(m->info, sizeof(m->info), "TRIG %d  NOTE %d", p->length, seq_dom_len(&seq.track[cur]));
    } else if (matrix_track()) {
        const seq_matrix_t *mx = &seq.track[cur].mx;
        snprintf(m->info, sizeof(m->info), "%s %s LEN %d", mx_names[mx_sel],
                 seq_mx_speed_name(mx->speed[mx_sel]), mx->len[mx_sel]);
    } else if (euclid_mode) {
        bool hits[EUCLID_MAX_STEPS];
        const euclid_state_t *s = euclid_cur();
        euclid_pattern(hits, s->steps, s->hits, s->rot);
        int at = multi_track() ? snprintf(m->info, sizeof(m->info), "L%d ", eu_lane[cur] + 1) : 0;
        int n = s->steps < 21 - at ? s->steps : 21 - at;
        for (int i = 0; i < n; i++) {
            m->info[at + i] = hits[i] ? 'x' : '.';
        }
    } else if (step_held && held.page != HELD_MAIN) {
        snprintf(m->info, sizeof(m->info), "STEP %d %s", step + 1, held.page == HELD_REPEAT ? "REPEAT" : "ACCUMULATOR");
    } else if (step_held) {
        char notes[24] = "";
        int n = 0;
        for (int i = 0; i < SEQ_POLY && n < 12; i++) {
            if (p->steps[step].note[i] <= 127) {
                n += note_str(notes + n, p->steps[step].note[i]);
                notes[n++] = ' ';
                notes[n] = 0;
            }
        }
        if (seq.track[cur].mode == SEQ_MODE_CHORD && !seq_step_empty(&p->steps[step])) {
            n += snprintf(notes + n, sizeof(notes) - (size_t)n, "%s", seq_chord_name(seq.track[cur].chord.type));
        }
        if (saga_track()) {
            const seq_step_t *ss = &cur_pat()->steps[step];
            int k = 0;
            notes[0] = 0;
            for (int i = 0; i < SEQ_DOM_NOTES && k < 12; i++) {
                if (ss->note[i] <= 127) {
                    k += note_str(notes + k, ss->note[i]);
                    notes[k++] = ' ';
                    notes[k] = 0;
                }
            }
            snprintf(m->info, sizeof(m->info), "STAGE %d: %s", step + 1, k ? notes : "REST");
        } else if (domino_track() && !held_note_step()) {
            snprintf(m->info, sizeof(m->info), "TRIG %d %s", step + 1, seq_dom_trig(&cur_pat()->steps[step]) ? "ON" : "OFF");
        } else if (domino_track()) {
            const seq_step_t *ns = &cur_pat()->steps[step];
            int k = 0;
            notes[0] = 0;
            for (int i = 0; i < SEQ_DOM_NOTES && k < 12; i++) {
                if (ns->note[i] <= 127) {
                    k += note_str(notes + k, ns->note[i]);
                    notes[k++] = ' ';
                    notes[k] = 0;
                }
            }
            snprintf(m->info, sizeof(m->info), "NOTE %d: %s", step + 1, k ? notes : "REST");
        } else {
            snprintf(m->info, sizeof(m->info), "STEP %d: %s", step + 1, seq_step_empty(&p->steps[step]) ? "EMPTY" : notes);
        }
    } else if (running && seq.song.on && seq.song_pos >= 0 && seq.song_pos < seq.song.len) {
        int bars = seq.song.e[seq.song_pos].bars;
        snprintf(m->info, sizeof(m->info), "SONG %d/%d  BAR %d/%d", seq.song_pos + 1, seq.song.len,
                 bars - seq.song_left, bars);
    } else {
        int lo = 128, hi = -1;                      /* lowest and highest note of the track */
        for (int i = 0; i < p->length; i++) {
            for (int n = 0; n < SEQ_POLY; n++) {
                int v = p->steps[i].note[n];
                if (v <= 127) {
                    lo = v < lo ? v : lo;
                    hi = v > hi ? v : hi;
                }
            }
        }
        char range[12] = "---";
        if (hi >= 0) {
            int k = note_str(range, lo);
            range[k++] = '-';
            note_str(range + k, hi);
        }
        if (seq.pattern) {
            snprintf(m->info, sizeof(m->info), "#%d %s %s P%d/%d", seq.pattern + 1, note_names[root], scales[scale_i].abbr,
                     page + 1, (p->length + 15) / 16);
        } else {
            snprintf(m->info, sizeof(m->info), "%s %s P%d/%d %s", note_names[root], scales[scale_i].abbr,
                     page + 1, (p->length + 15) / 16, range);
        }
    }

    if (popup_enc >= 0 && now < popup_until && !menu_open) {
        m->popup = true;
        m->highlight[popup_enc] = true;
        snprintf(m->popup_name, sizeof(m->popup_name), "%s", m->label[popup_enc]);
        snprintf(m->popup_value, sizeof(m->popup_value), "%s", m->value[popup_enc]);
    }

    if (confirm != CONFIRM_NONE) {
        m->confirm = true;
        switch (confirm) {
        case CONFIRM_CLEAR:
            snprintf(m->confirm_line1, sizeof(m->confirm_line1), "CLEAR TRACK %d?", cur + 1);
            snprintf(m->confirm_line2, sizeof(m->confirm_line2), "UNDO BRINGS IT BACK");
            break;
        case CONFIRM_LOAD:
            snprintf(m->confirm_line1, sizeof(m->confirm_line1), "LOAD PROJECT %02d?", proj_sel + 1);
            snprintf(m->confirm_line2, sizeof(m->confirm_line2), "UNSAVED EDITS LOST");
            break;
        case CONFIRM_OVERWRITE:
            snprintf(m->confirm_line1, sizeof(m->confirm_line1), "OVERWRITE %02d?", proj_sel + 1);
            snprintf(m->confirm_line2, sizeof(m->confirm_line2), "%s", proj_info[proj_sel].name);
            break;
        case CONFIRM_DELETE:
            snprintf(m->confirm_line1, sizeof(m->confirm_line1), "DELETE PROJECT?");
            snprintf(m->confirm_line2, sizeof(m->confirm_line2), "%02d %s", proj_sel + 1, proj_info[proj_sel].name);
            break;
        case CONFIRM_DUPLICATE:
            snprintf(m->confirm_line1, sizeof(m->confirm_line1), "OVERWRITE PAGE %d?", page + 2);
            snprintf(m->confirm_line2, sizeof(m->confirm_line2), "UNDO BRINGS IT BACK");
            break;
        default:
            snprintf(m->confirm_line1, sizeof(m->confirm_line1), "GATES TO 10V?");
            snprintf(m->confirm_line2, sizeof(m->confirm_line2), "CHECK YOUR GEAR");
            break;
        }
    }

    if (proj_mode == PROJ_LOAD) {
        m->menu = true;
        snprintf(m->menu_title, sizeof(m->menu_title), "LOAD PROJECT");
        m->menu_count = PROJECT_COUNT;
        m->menu_first = clampi(proj_sel - UI_MENU_ROWS / 2, 0, PROJECT_COUNT - UI_MENU_ROWS);
        m->menu_selected = proj_sel - m->menu_first;
        for (int r = 0; r < UI_MENU_ROWS; r++) {
            int i = m->menu_first + r;
            const project_info_t *pi = &proj_info[i];
            snprintf(m->menu_name[r], sizeof(m->menu_name[r]), "%02d %s", i + 1,
                     pi->state == SLOT_USED ? pi->name : pi->state == SLOT_LOCKED ? "(LOCKED)" : "(EMPTY)");
            snprintf(m->menu_value[r], sizeof(m->menu_value[r]), "%s", i == cur_slot ? "*" : "");
        }
    } else if (proj_mode == PROJ_SAVE) {
        m->save_dialog = true;
        m->save_slot = proj_sel;
        memcpy(m->save_name, proj_name, sizeof(proj_name));
        m->save_cursor = proj_cursor;
        m->save_key = kbd_down >= 0 ? kbd_down : save_cursor_key();
        const project_info_t *pi = &proj_info[proj_sel];
        snprintf(m->save_slot_text, sizeof(m->save_slot_text), "SLOT %02d  %s", proj_sel + 1,
                 pi->state == SLOT_USED ? pi->name : pi->state == SLOT_LOCKED ? "LOCKED" : "EMPTY");
    } else if (mod_open) {
        m->menu = true;
        snprintf(m->menu_title, sizeof(m->menu_title), "T%d LANE %d%s %d/%d", cur + 1, mod_lane + 1,
                 seq.track[cur].mmuted[mod_lane] ? " MUTE" : "", mod_page + 1,
                 (seq.track[cur].mdata[mod_lane].len + 15) / 16);
        int ids[MP_COUNT];
        int rows = mod_ids(ids);
        m->menu_count = rows;
        m->menu_first = clampi(mod_sel - UI_MENU_ROWS / 2, 0, rows > UI_MENU_ROWS ? rows - UI_MENU_ROWS : 0);
        m->menu_selected = mod_sel - m->menu_first;
        for (int r = 0; r < UI_MENU_ROWS && m->menu_first + r < rows; r++) {
            mod_text(ids[m->menu_first + r], m->menu_name[r], sizeof(m->menu_name[r]), m->menu_value[r], sizeof(m->menu_value[r]));
        }
    } else if (arr_open) {
        m->menu = true;
        snprintf(m->menu_title, sizeof(m->menu_title), "ARRANGER");
        if (arr_sel >= 1 && arr_sel <= seq.song.len) {          /* the selected section's transpose and where it jumps to */
            const seq_song_entry_t *en = &seq.song.e[arr_sel - 1];
            if (en->jump) {
                snprintf(m->menu_title, sizeof(m->menu_title), "TRANSP %+d  JUMP %d", en->transpose, en->jump);
            } else {
                snprintf(m->menu_title, sizeof(m->menu_title), "TRANSP %+d  NEXT", en->transpose);
            }
        }
        int rows = arr_rows();
        m->menu_count = rows;
        m->menu_first = clampi(arr_sel - UI_MENU_ROWS / 2, 0, rows > UI_MENU_ROWS ? rows - UI_MENU_ROWS : 0);
        m->menu_selected = arr_sel - m->menu_first;
        for (int r = 0; r < UI_MENU_ROWS; r++) {
            int i = m->menu_first + r;
            if (i >= rows) {
                continue;
            }
            if (i == 0) {
                snprintf(m->menu_name[r], sizeof(m->menu_name[r]), "SONG");
                snprintf(m->menu_value[r], sizeof(m->menu_value[r]), "%s %s", seq.song.on ? "ON" : "OFF",
                         seq.song.once ? "ONCE" : "LOOP");
            } else if (i <= seq.song.len) {
                const seq_song_entry_t *en = &seq.song.e[i - 1];
                char pg[4];
                if (en->page >= SEQ_SONG_ALL) {
                    snprintf(pg, sizeof(pg), "ALL");
                } else {
                    snprintf(pg, sizeof(pg), "P%d", en->page + 1);
                }
                bool here = running && seq.song.on && seq.song_pos == i - 1;
                char nm[24];
                if (en->pat1) {
                    snprintf(nm, sizeof(nm), "%c%02d %s x%d #%d", here ? '>' : ' ', i, pg, en->bars, en->pat1);
                } else if (en->transpose) {
                    snprintf(nm, sizeof(nm), "%c%02d %s x%d %+d", here ? '>' : ' ', i, pg, en->bars, en->transpose);
                } else {
                    snprintf(nm, sizeof(nm), "%c%02d %s x%d", here ? '>' : ' ', i, pg, en->bars);
                }
                snprintf(m->menu_name[r], sizeof(m->menu_name[r]), "%.13s", nm);
                for (int t = 0; t < SEQ_TRACKS; t++) {      /* M = that track is muted in this section */
                    m->menu_value[r][t] = (en->mutes >> t) & 1 ? 'M' : '-';
                }
                m->menu_value[r][SEQ_TRACKS] = 0;
            } else {
                snprintf(m->menu_name[r], sizeof(m->menu_name[r]), "+ ADD SECTION");
            }
        }
    } else if (menu_open) {
        m->menu = true;
        int ids[MENU_MAXROWS];
        int rows = menu_ids(ids);
        m->menu_count = rows;
        m->menu_first = clampi(menu_sel - UI_MENU_ROWS / 2, 0, rows - UI_MENU_ROWS);
        m->menu_selected = menu_sel - m->menu_first;
        for (int r = 0; r < UI_MENU_ROWS; r++) {
            char section[12], name[12];
            menu_text(ids[m->menu_first + r], name, m->menu_value[r], section);
            snprintf(m->menu_name[r], sizeof(m->menu_name[r]), "%s", name);
            if (r == m->menu_selected) {
                snprintf(m->menu_title, sizeof(m->menu_title), "CONFIG %s", section);
            }
        }
    }
}

/* Send only the display pages that changed. */
static uint8_t display_shadow[GFX_PAGES][GFX_W];
static bool display_shadow_valid;

static void display_flush(void)
{
    for (int pg = 0; pg < GFX_PAGES; pg++) {
        const uint8_t *row = gfx_page(pg);
        if (!display_shadow_valid || memcmp(row, display_shadow[pg], GFX_W) != 0) {
            display_write(pg, 0, row, GFX_W);
            memcpy(display_shadow[pg], row, GFX_W);
        }
    }
    display_shadow_valid = true;
}

static void draw_display(uint32_t now)
{
    static ui_model_t model;
    build_model(&model, now);
    ui_draw(&model);
    display_flush();
}

/* ------------------------------------------------------------------- LEDs */

static const uint8_t default_color[SEQ_TRACKS][3] = {
    {10, 30, 76}, {0, 70, 12}, {70, 0, 56}, {76, 34, 0},    /* blue, green, magenta, orange */
    {0, 66, 66}, {66, 66, 0}, {76, 4, 4}, {36, 12, 76},     /* cyan, yellow, red, violet */
};

static void apply_track_colors(void)
{
    for (int t = 0; t < SEQ_TRACKS; t++) {
        const uint8_t *c = tcol[t] >= 1 && tcol[t] <= COLOR_COUNT ? color_palette[tcol[t] - 1] : default_color[t];
        track_color[t][0] = c[0]; track_color[t][1] = c[1]; track_color[t][2] = c[2];
    }
}

/* True if the step has a note strictly between this pad's pitch and the pad above's. */
static bool off_scale_between(const seq_step_t *st, int y, int note)
{
    if (note < 0) {
        return false;
    }
    int upper = y > 0 ? pad_note(y - 1) : note + 3;
    if (upper < 0) {
        upper = 128;
    }
    for (int n = 0; n < SEQ_POLY; n++) {
        int v = st->note[n];
        if (v != SEQ_NOTE_NONE && v > note && v < upper) {
            return true;
        }
    }
    return false;
}

/* Every pad goes through here, so the PAD LEDS setting dims all the pages alike. */
static void pad_out(int x, int y, int r, int g, int b)
{
    leds_set(x, y, (uint8_t)clampi(r * pad_led_pct / 100, 0, 255), (uint8_t)clampi(g * pad_led_pct / 100, 0, 255),
             (uint8_t)clampi(b * pad_led_pct / 100, 0, 255));
}

static void draw_leds(void)
{
    const seq_pattern_t *p = view_pat(false);
    const seq_track_t *tr = &seq.track[cur];
    const scale_t *sc = &scales[scale_i];
    int playpos = tr->ppos;

    for (int x = 0; x < LEDS_COLUMNS; x++) {
        int step = page * 16 + x;
        bool in_range = step < p->length;
        bool is_play = running && in_range && step == playpos;
        for (int y = 0; y < LEDS_ROWS; y++) {
            int r = 0, g = 0, b = 0;
            if (proj_mode != PROJ_NONE) {           /* dialogs: only the keyboard rows glow */
                int key = y * 16 + x;       /* the pressed key glows most, the cursor's key a little */
                r = g = b = (proj_mode == PROJ_SAVE && y < 3)
                            ? (key == kbd_down ? 60 : key == save_cursor_key() ? 24 : 8) : 0;
                pad_out(x, y, r, g, b);
                continue;
            }
            if (grid_open) {
                grid_leds(x, y, &r, &g, &b);
                pad_out(x, y, r, g, b);
                continue;
            }
            if (asg_open) {
                asg_leds(x, y, &r, &g, &b);
                pad_out(x, y, r, g, b);
                continue;
            }
            if (perf_open) {
                perf_leds(x, y, &r, &g, &b);
                pad_out(x, y, r, g, b);
                continue;
            }
            if (pat_open) {                         /* the 16 patterns along the bottom row */
                r = g = b = 0;
                if (y == PADS_ROWS - 1) {
                    if (x == seq.pattern) {
                        r = g = b = 60;
                    } else if (seq_pattern_used(&seq, x)) {
                        r = track_color[cur][0] / 3; g = track_color[cur][1] / 3; b = track_color[cur][2] / 3;
                    } else {
                        r = g = b = 2;
                    }
                    if (x == pat_arm_n && (system_millis() / 200) % 2 == 0) {
                        r = 70; g = b = 0;          /* waiting for the second tap */
                    }
                }
                pad_out(x, y, r, g, b);
                continue;
            }
            if (mod_open) {                         /* the lane as a bar graph; the column it is on is lit */
                const seq_mdata_t *md = &seq.track[cur].mdata[mod_lane];
                int i = mod_page * 16 + x;
                r = g = b = 0;
                if (i < md->len) {
                    int v = md->val[i] & 127;
                    int h = v == 0 ? 0 : 1 + v * 7 / 127;
                    bool on_col = running && seq_mod_pos(&seq, cur, mod_lane) == i;
                    if (PADS_ROWS - 1 - y < h) {
                        r = track_color[cur][0] / (on_col ? 1 : 3); g = track_color[cur][1] / (on_col ? 1 : 3);
                        b = track_color[cur][2] / (on_col ? 1 : 3);
                    } else if (y == PADS_ROWS - 1 || on_col) {
                        r = g = b = on_col ? 12 : 2;
                    }
                }
                pad_out(x, y, r, g, b);
                continue;
            }
            if (arr_open) {                         /* the section's mutes (a column per track) and its page */
                const seq_song_entry_t *en = arr_sel >= 1 && arr_sel <= seq.song.len ? &seq.song.e[arr_sel - 1] : NULL;
                if (y == PADS_ROWS - 1) {           /* the bottom row: which pattern the section plays */
                    r = g = b = 0;
                    if (en && en->pat1 == x + 1) {
                        r = g = b = 60;
                    } else if (seq_pattern_used(&seq, x)) {
                        r = track_color[cur][0] / 4; g = track_color[cur][1] / 4; b = track_color[cur][2] / 4;
                    } else {
                        r = g = b = 1;
                    }
                } else if (en && x < SEQ_TRACKS && !((en->mutes >> x) & 1)) {
                    r = track_color[x][0]; g = track_color[x][1]; b = track_color[x][2];
                } else if (en && x >= 8 && x <= 12) {
                    r = g = b = en->page == (x == 12 ? SEQ_SONG_ALL : x - 8) ? 40 : 3;
                }
                pad_out(x, y, r, g, b);
                continue;
            }
            if (kbd_view) {                         /* playable pads: roots brighter, sounding pads full */
                bool black = false;
                int kn = multi_track() ? 0 : kbd_note(x, y, &black);
                int div = multi_track() ? 8 : kn < 0 ? 255 : (kbd_layout == KL_SCALE || kbd_layout == KL_SCALE_OCT)
                                                              ? (kbd_degree(x, y) % sc->count == 0 ? 3 : 14)
                                                              : kn % 12 == root ? 3 : black ? 24 : 12;
                if (kbd[y][x].n) {
                    div = 1;
                }
                r = track_color[cur][0] / div;
                g = track_color[cur][1] / div;
                b = track_color[cur][2] / div;
                pad_out(x, y, r, g, b);
                continue;
            }
            if (saga_track()) {
                saga_leds(x, y, &r, &g, &b);
                pad_out(x, y, r, g, b);
                continue;
            }
            if (drift_track()) {
                drift_leds(x, y, &r, &g, &b);
                pad_out(x, y, r, g, b);
                continue;
            }
            if (domino_track()) {
                dom_leds(x, y, &r, &g, &b);
                pad_out(x, y, r, g, b);
                continue;
            }
            if (matrix_track()) {                   /* a bar per cell, the playing cell lit white */
                const seq_matrix_t *mx = &tr->mx;
                bool cnd = mx_sel == MX_PROB && mx->cell[mx_sel][x] >= SEQ_COND_BASE;
                int lvl = cnd ? 3 : mx->cell[mx_sel][x] & 7;     /* a trig condition: a short pale bar */
                int oct = mx_sel == MX_NOTE ? (mx->cell[mx_sel][x] >> 3) & 3 : 0;
                bool inside = x < mx->len[mx_sel];
                bool head = running && seq_mx_index(&seq, cur, mx_sel) == x;
                int pct = inside ? 100 : 20;
                if (PADS_ROWS - 1 - y <= lvl) {
                    r = track_color[cur][0] * pct / 100;
                    g = track_color[cur][1] * pct / 100;
                    b = track_color[cur][2] * pct / 100;
                    if (oct > 0) {                      /* an octave up: paler; two up: nearly white */
                        r = (r + (oct == 1 ? 30 : 70)) * 2 / 3 + (oct == 1 ? 8 : 12);
                        g = (g + (oct == 1 ? 30 : 70)) * 2 / 3 + (oct == 1 ? 8 : 12);
                        b = (b + (oct == 1 ? 30 : 70)) * 2 / 3 + (oct == 1 ? 8 : 12);
                        r = r > 76 ? 76 : r; g = g > 76 ? 76 : g; b = b > 76 ? 76 : b;
                    }
                    if (cnd) {
                        r = g = b = inside ? 28 : 7;
                        if (PADS_ROWS - 1 - y == lvl) {
                            r = track_color[cur][0] * pct / 100;    /* the top pad keeps the track's colour */
                            g = track_color[cur][1] * pct / 100;
                            b = track_color[cur][2] * pct / 100;
                        }
                    }
                    if (mx_sel == MX_NOTE && y == PADS_ROWS - 1 && SEQ_MX_RAT(mx->cell[MX_NOTE][x]) > 0) {
                        r = g = b = inside ? 36 : 8;   /* a ratcheted cell: a white foot */
                    }
                    if (head) {
                        r = g = b = 76;
                    }
                } else if (head) {
                    r = g = b = 3;
                }
                pad_out(x, y, r, g, b);
                continue;
            }
            if (in_range) {
                int note = row_note(y);
                int deg = base_deg + (LEDS_ROWS - 1 - y);
                if (!multi_track() && deg % sc->count == 0) {
                    r = g = b = 2;                  /* the root of the scale */
                }
                int slot = note >= 0 ? seq_step_find(&p->steps[step], (uint8_t)note) : -1;
                bool lane_off = false, beyond = false;
                if (multi_track() && note >= 0) {
                    lane_off = !seq_lane_audible(tr, note);
                    if (tr->lane_len[note]) {
                        beyond = step >= tr->lane_len[note];
                        is_play = running && step == seq_lane_pos(tr, note);
                    } else {
                        is_play = running && step == playpos;
                    }
                }
                if (slot >= 0) {
                    int lvl = 40 + p->steps[step].vel * 60 / 127;     /* 40-100 % */
                    r = track_color[cur][0] * lvl / 100;
                    g = track_color[cur][1] * lvl / 100;
                    b = track_color[cur][2] * lvl / 100;
                    if (tr->muted || lane_off || beyond) {
                        r /= beyond ? 10 : 4; g /= beyond ? 10 : 4; b /= beyond ? 10 : 4;
                    }
                    if (is_play) {
                        r = g = b = 76;
                    }
                } else if (!multi_track() && off_scale_between(&p->steps[step], y, note)) {
                    /* A note outside the scale (after a transpose, say) has no pad of its own:
                     * show it dim on the pad of the scale degree just below it. */
                    r = track_color[cur][0] * 35 / 100;
                    g = track_color[cur][1] * 35 / 100;
                    b = track_color[cur][2] * 35 / 100;
                    if (is_play) {
                        r = g = b = 30;
                    }
                } else if (is_play) {
                    r = g = b = 6;
                } else if (lane_off) {
                    r = 4; g = b = 0;               /* a muted lane: a faint red row */
                } else if (x % 4 == 0 && r == 0 && !beyond) {
                    r = g = b = 1;                  /* beat marker */
                }
            }
            pad_out(x, y, r, g, b);
        }
    }
    leds_show();

    static const button_led_t sel[4] = {LED_SEQ1_SEL, LED_SEQ2_SEL, LED_SEQ3_SEL, LED_SEQ4_SEL};
    static const button_led_t num[4] = {LED_SEQ1, LED_SEQ2, LED_SEQ3, LED_SEQ4};
    /* Bar = selected track; it blinks while one of tracks 5-8 is selected.
     * Number = that button's track in the bank you'd get (Shift = 5-8) isn't muted. */
    bool blink_on = (system_millis() / 250) % 2 == 0;
    bool any_muted = false;
    for (int t = 0; t < SEQ_TRACKS; t++) {
        any_muted |= seq.track[t].muted;
    }
    any_muted |= multi_track() && (seq.track[cur].lane_mute || seq.track[cur].lane_solo);
    bool shift_bank = button_pressed(BTN_SHIFT);
    for (int i = 0; i < 4; i++) {
        leds_button(sel[i], i == cur % 4 && (cur < 4 || blink_on));
        leds_button(num[i], !seq.track[i + (shift_bank ? 4 : 0)].muted);
    }
    static const button_led_t len[4] = {LED_16, LED_32, LED_48, LED_64};
    bool shift = button_pressed(BTN_SHIFT);
    bool end_held = button_pressed(BTN_END);
    for (int i = 0; i < 4; i++) {
        leds_button(len[i], end_held ? (p->length == (i + 1) * 16) : (page == i));
    }
    leds_button(LED_END, end_held);
    bool arrows = shift || button_pressed(BTN_MOD);     /* the arrows light while they transpose */
    leds_button(LED_UP, arrows);
    leds_button(LED_DOWN, arrows);
    leds_button(LED_LEFT, arrows);
    leds_button(LED_RIGHT, arrows);
    leds_button(LED_SHIFT, shift);
    leds_button(LED_PLAY, running);
    leds_button(LED_STOP, !running);
    leds_button(LED_MUTE, any_muted);
    leds_button(LED_SYNC, src != CLK_INT);
    leds_button(LED_UNDO, asg_open ? asg_un > 0 : history.undo_n > 0);
    leds_button(LED_PASTE, clip_valid || step_clip_valid);
    leds_button(LED_SAVE, proj_mode == PROJ_SAVE);
    leds_button(LED_LOAD, proj_mode == PROJ_LOAD);
    leds_button(LED_BACK, menu_open || proj_mode != PROJ_NONE);
    leds_button(LED_CONFIG, menu_open);
    leds_button(LED_ARP, seq.track[cur].arp.on);
    leds_button(LED_LFO, seq.track[cur].lfo.on);
    leds_button(LED_ARRANGER, arr_open);
    leds_button(LED_STEP_CHORD, mod_open);
    leds_button(LED_MOD, perf_open);
    leds_button(LED_ARRANGER_STATE, seq.song.on != 0);
    leds_button(LED_DIVISION, seq.track[cur].div != SEQ_DIV_DEFAULT || div_down);
    leds_button(LED_REC, rec_armed && (countin_left || (rec_hold_until && !rec_live()) ? (system_millis() / 120) % 2 == 0 : (!running || blink_on)));
    leds_button(LED_KEYBOARD, kbd_view);
    leds_button(LED_PREVIEW, preview);
    leds_button(LED_ARP_HOLD, hold_on);
    leds_button(LED_RANDOM, !euclid_mode);
    leds_button(LED_RANDOM2, euclid_mode);
}

/* ------------------------------------------------------------- flash map */
#ifdef OXIDE_DEBUG
/*
 * Read-only: shows which parts of the external flash hold data, in the debug log
 * (tools/oxi_one_debug.py log). One character per 64 KB block, 128 blocks, 32 per line:
 * '.' = all blank, otherwise a hex digit = (non-blank 4 KB sectors in that block) - 1.
 * Reads a little each pass of the main loop; never writes.
 */
static struct {
    uint32_t sector, total;
    int off;
    bool sector_used, done;
    uint8_t count[128];
    uint32_t next_print;
} fmap;

static void flashmap_service(uint32_t now_ms)
{
    if (!fmap.done) {
        if (fmap.total == 0) {
            fmap.total = storage_size() / STORAGE_SECTOR_SIZE;
            if (fmap.total == 0 || fmap.total > 2048) {
                fmap.done = true;
                return;
            }
        }
        for (int n = 0; n < 4 && !fmap.done; n++) {
            uint8_t buf[256];
            storage_read(fmap.sector * STORAGE_SECTOR_SIZE + (uint32_t)fmap.off, buf, sizeof(buf));
            for (unsigned i = 0; i < sizeof(buf); i++) {
                if (buf[i] != 0xFF) {
                    fmap.sector_used = true;
                    break;
                }
            }
            fmap.off += (int)sizeof(buf);
            if (fmap.sector_used || fmap.off >= (int)STORAGE_SECTOR_SIZE) {
                if (fmap.sector_used) {
                    fmap.count[fmap.sector / 16]++;
                }
                fmap.sector_used = false;
                fmap.off = 0;
                if (++fmap.sector >= fmap.total) {
                    fmap.done = true;
                    fmap.next_print = now_ms;
                }
            }
        }
    } else if (now_ms >= fmap.next_print) {
        fmap.next_print = now_ms + 4000;
        for (int line = 0; line < 4; line++) {
            char row[33];
            for (int i = 0; i < 32; i++) {
                int c = fmap.count[line * 32 + i];
                row[i] = c == 0 ? '.' : "0123456789ABCDEF"[c > 16 ? 15 : c - 1];
            }
            row[32] = 0;
            debug_printf("flashmap %d %s", line, row);
        }
    }
}
#endif

/* ------------------------------------------------------------------- main */

int main(void)
{
    system_init();
    display_init();
    leds_init();
    controls_init();
    monome_usb_init();                          /* the serial port of the monome grid mode: added before USB starts, on the bus only while the mode is on */
    midi_init();
#ifdef OXIDE_DEBUG
    debug_init();
#endif
    clock_init();
    cv_init();

    memset(audition, -1, sizeof(audition));
    seq_init(&seq, (seq_io_t){out_note_on, out_note_off, NULL, out_cc, out_msg});
    seq_bank_clear(&pattern_bank);
    seq.bank = &pattern_bank;
    jack_seen = clock_in_count();
    proj_refresh();                         /* reading is harmless; only a confirmed save writes */
    int newest = -1;
    for (int i = 0; i < PROJECT_COUNT; i++) {
        if (proj_info[i].state == SLOT_USED && (newest < 0 || proj_info[i].counter > proj_info[newest].counter)) {
            newest = i;
        }
    }
    if (newest >= 0) {
        load_slot(newest, true);
    }
    apply_track_colors();
    apply_config();
    gates_idle_all();
    cv_refresh_all();

    uint32_t last_draw = 0;
    for (;;) {
        uint32_t now = system_micros();

        if (running) {
            if (src == CLK_INT) {
                int_clock_service(now);
            } else {
                ext_service(now);
            }
        }
        if (click_audition_off_ms && (int32_t)(system_millis() - click_audition_off_ms) >= 0) {
            click_audition_off_ms = 0;
            midi_send3(0x89, click_note, 0);
        }
        midi_in_service();
        if (grid_serial) {
            monome_poll();
        }
#ifdef OXIDE_DEBUG
        flashmap_service(system_millis());
#endif
        jack_service();
        gates_service();
        cv_mod_service();
        if (pat_gen_seen != seq.pattern_gen) {      /* the song switched the pattern */
            char msg[24];
            pat_changed();
            snprintf(msg, sizeof(msg), "PATTERN %d", seq.pattern + 1);
            set_status(msg);
        }
        if (seq.song_end && running) {              /* a song set to play once has reached its end */
            transport_stop();
            seq_reset(&seq);
            set_status("SONG END");
        }
        if (clock_pulse && (int32_t)(system_micros() - clock_pulse_off_us) >= 0) {
            clock_out(false);
            clock_pulse = false;
        }

        control_event_t e;
        while (controls_read(&e)) {
            if (e.is_pad) {
                on_pad(&e);
            } else if (e.pressed) {
                on_button(e.button);
            } else {
                on_button_release(e.button);
            }
        }
        on_encoders();

        uint32_t ms = system_millis();
        if (ms - last_draw >= 25 && !leds_busy()) {
            last_draw = ms;
            draw_leds();
            draw_display(ms);
        }
    }
}

/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The screen. ui_draw() turns a snapshot of the sequencer's state into one
 * frame in the gfx frame buffer. Pure drawing, so preview/ renders the same
 * code on a PC.
 *
 * Layout (128 x 64):
 *   0-9    header: track, transport, tempo, clock source, the 8 tracks
 *   12-34  overview of the whole track: notes, playhead, the visible page
 *   37-45  info line (or a message)
 *   46-63  four cells, one per encoder: what it does right now, and its value
 */
#ifndef UI_H
#define UI_H

#include <stdbool.h>

#include "seq.h"

#define UI_MENU_ROWS 5

/* The save dialog's keyboard: the top three pad rows, 16 keys each, in this order. */
#define UI_KEYS "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -_.#+&!?/:@"
#define UI_KEY_COUNT 48

typedef struct {
    const seq_pattern_t *pat;       /* the selected track */
    int track;                      /* 0-7 */
    uint8_t muted[SEQ_TRACKS];
    bool running;
    int bpm;
    const char *clock;              /* "INT", "MIDI", ... */
    const char *mode;               /* the selected track's mode, "POLY"...; shown in the header (the clock if NULL) */
    int pos;                        /* playhead step, -1 if none */
    int page;
    int held_step;                  /* step being edited, -1 if none */

    bool matrix;                    /* a matriceal track: five 4x4 matrices instead of the step overview */
    int mx_sel;                     /* the matrix on the pads, 0-4 */
    uint8_t mx_cell[SEQ_MX][SEQ_MX_CELLS];
    uint8_t mx_len[SEQ_MX];
    int mx_pos[SEQ_MX];             /* the cell each matrix is on, -1 if stopped */

    const char *label[4];           /* the encoder cells; NULL label = empty cell */
    char value[4][9];
    bool highlight[4];              /* the cell just changed */

    char info[24];                  /* info line, "" to show nothing */
    bool info_message;              /* shown as a message (inverse) */

    bool popup;                     /* large readout of one encoder */
    char popup_name[10], popup_value[10];

    bool confirm;                   /* a yes/no box */
    char confirm_line1[22], confirm_line2[22];

    bool menu;                      /* a list (config menu, project list) replaces the main screen */
    char menu_title[20];
    int menu_selected;              /* 0..UI_MENU_ROWS-1, inside the visible rows */
    int menu_first, menu_count;     /* index of the first visible row, total rows */
    char menu_name[UI_MENU_ROWS][20], menu_value[UI_MENU_ROWS][9];

    bool save_dialog;               /* name a project and pick its slot; the pads are the keyboard */
    int save_slot;                  /* 0-19 */
    char save_slot_text[24];        /* "SLOT 05  JAZZ TUNE", "SLOT 05  EMPTY" */
    char save_name[13];             /* 12 characters, space padded */
    int save_cursor;
    int save_key;                   /* keyboard key to highlight (index into UI_KEYS), -1 for none */
} ui_model_t;

void ui_draw(const ui_model_t *m);

#endif

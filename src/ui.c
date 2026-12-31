/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "gfx.h"

#define OV_TOP      12
#define OV_BOTTOM   33

static void draw_header(const ui_model_t *m, const char *title)
{
    gfx_fill(0, 0, GFX_W, 10, GFX_SET);
    if (title) {
        gfx_text(3, 1, title, 1, GFX_CLEAR);
        return;
    }
    char b[16];
    snprintf(b, sizeof(b), "T%d", m->track + 1);
    gfx_text(3, 1, b, 1, GFX_CLEAR);

    if (m->running) {                       /* play triangle */
        for (int i = 0; i < 4; i++) {
            gfx_vline(18 + i, 2 + i, 8 - i, GFX_CLEAR);
        }
    } else {                                /* stop square */
        gfx_fill(18, 3, 5, 5, GFX_CLEAR);
    }

    snprintf(b, sizeof(b), "%d", m->bpm);
    int x = gfx_text(27, 1, b, 1, GFX_CLEAR);
    gfx_text(x + 6, 1, m->mode ? m->mode : m->clock, 1, GFX_CLEAR);

    for (int t = 0; t < SEQ_TRACKS; t++) {  /* the eight tracks: selected solid, muted a dash */
        int bx = 88 + t * 5;
        if (m->muted[t]) {
            gfx_hline(bx, bx + 3, 5, GFX_CLEAR);
        } else if (t == m->track) {
            gfx_fill(bx, 2, 4, 6, GFX_CLEAR);
        } else {
            gfx_rect(bx, 2, 4, 6, GFX_CLEAR);
        }
    }
}

static void draw_overview(const ui_model_t *m)
{
    const seq_pattern_t *p = m->pat;
    int len = p->length;
    /* Absolute pitch on a fixed window (C2-C6, notes outside sit on the edge), so
     * transposing visibly moves the notes. Exact pitches are in the info line. */
    const int win_lo = 36, win_span = 48;

    for (int i = 0; i < len; i++) {
        int x0 = i * GFX_W / len;
        int w = (i + 1) * GFX_W / len - x0;
        int bw = w > 1 ? w - 1 : 1;
        if (p->steps[i].lock <= 127) {                      /* a parameter lock: a dot on the top line */
            gfx_pixel(x0, OV_TOP, GFX_SET);
        }
        if (SEQ_RAT_HITS(&p->steps[i]) > 1) {               /* a ratchet: a dot under it */
            gfx_pixel(x0, OV_TOP + 2, GFX_SET);
        }
        gfx_pixel(x0, OV_BOTTOM, GFX_SET);                  /* baseline, taller on the beat */
        if (i % 4 == 0) {
            gfx_pixel(x0, OV_BOTTOM - 1, GFX_SET);
        }
        for (int n = 0; n < SEQ_POLY; n++) {
            int note = p->steps[i].note[n];
            if (note == SEQ_NOTE_NONE) {
                continue;
            }
            int rel = note < win_lo ? 0 : note > win_lo + win_span ? win_span : note - win_lo;
            int y = OV_BOTTOM - 4 - rel * (OV_BOTTOM - 4 - (OV_TOP + 2)) / win_span;
            gfx_fill(x0, y, bw, 3, GFX_SET);
        }
    }
    if (m->pos >= 0 && m->pos < len) {                      /* playhead, inverted over notes */
        gfx_vline(m->pos * GFX_W / len, OV_TOP, OV_BOTTOM - 2, GFX_XOR);
    }
    if (m->held_step >= 0 && m->held_step < len) {          /* the step being edited */
        int x0 = m->held_step * GFX_W / len;
        int w = (m->held_step + 1) * GFX_W / len - x0;
        gfx_hline(x0, x0 + (w > 1 ? w - 2 : 0), OV_TOP - 1, GFX_SET);
    }
    int first = m->page * 16, last = first + 16 > len ? len : first + 16;
    if (first < len) {                                      /* the 16 steps on the pads */
        gfx_fill(first * GFX_W / len, OV_BOTTOM + 2, (last - first) * GFX_W / len, 2, GFX_SET);
    }
}

/* Five 4x4 matrices side by side: a cell is a bar as tall as its level, cells past the length are dots. */
static void draw_matrices(const ui_model_t *m)
{
    for (int k = 0; k < SEQ_MX; k++) {
        int x0 = 6 + k * 24, y0 = OV_TOP + 2;
        if (k == m->mx_sel) {
            gfx_rect(x0 - 3, y0 - 3, 26, 26, GFX_SET);
        }
        for (int i = 0; i < SEQ_MX_CELLS; i++) {
            int cx = x0 + (i % 4) * 5, cy = y0 + (i / 4) * 5;
            if (i >= m->mx_len[k]) {
                gfx_pixel(cx + 1, cy + 2, GFX_SET);
                continue;
            }
            if (k == MX_PROB && m->mx_cell[k][i] >= SEQ_COND_BASE) {      /* a trig condition: a short bar with a dotted top */
                gfx_fill(cx, cy + 3, 4, 1, GFX_SET);
                gfx_pixel(cx, cy + 1, GFX_SET);
                gfx_pixel(cx + 2, cy + 1, GFX_SET);
            } else {
                int h = 1 + ((m->mx_cell[k][i] & 7) * 3 + 3) / 7;
                gfx_fill(cx, cy + 4 - h, 4, h, GFX_SET);
            }
            int oct = k == MX_NOTE ? (m->mx_cell[k][i] >> 3) & 3 : 0;     /* octave: dots above the bar */
            for (int o = 0; o < oct; o++) {
                gfx_pixel(cx + o * 2, cy - 1, GFX_SET);
            }
            if (i == m->mx_pos[k]) {
                gfx_fill(cx, cy, 4, 4, GFX_XOR);
            }
        }
    }
}

static void draw_info(const ui_model_t *m)
{
    if (!m->info[0]) {
        return;
    }
    if (m->info_message) {
        gfx_fill(0, 37, GFX_W, 9, GFX_SET);
        gfx_text_centered(GFX_W / 2, 38, m->info, 1, GFX_CLEAR);
    } else {
        gfx_text(0, 38, m->info, 1, GFX_SET);
    }
}

static void draw_cells(const ui_model_t *m)
{
    gfx_hline(0, GFX_W - 1, 46, GFX_SET);
    for (int i = 1; i < 4; i++) {
        gfx_vline(i * 32, 47, GFX_H - 1, GFX_SET);
    }
    for (int i = 0; i < 4; i++) {
        if (!m->label[i]) {
            continue;
        }
        int cx = i * 32 + 16;
        gfx_op_t op = GFX_SET;
        if (m->highlight[i]) {
            gfx_fill(i * 32 + (i ? 1 : 0), 47, i ? 31 : 32, 17, GFX_SET);
            op = GFX_CLEAR;
        }
        gfx_text_centered(cx, 48, m->label[i], 1, op);
        gfx_text_centered(cx, 56, m->value[i], 1, op);
    }
}

static void draw_menu(const ui_model_t *m)
{
    char b[24];
    draw_header(m, m->menu_title);
    snprintf(b, sizeof(b), "%d/%d", m->menu_first + m->menu_selected + 1, m->menu_count);
    gfx_text(GFX_W - 3 - gfx_text_width(b, 1), 1, b, 1, GFX_CLEAR);

    for (int r = 0; r < UI_MENU_ROWS; r++) {
        int y = 13 + r * 10;      /* rows at 13, 23, ... 53 */
        bool sel = r == m->menu_selected;
        if (sel) {
            gfx_fill(0, y - 1, 124, 10, GFX_SET);
        }
        gfx_op_t op = sel ? GFX_CLEAR : GFX_SET;
        gfx_text(4, y, m->menu_name[r], 1, op);
        gfx_text(120 - gfx_text_width(m->menu_value[r], 1), y, m->menu_value[r], 1, op);
    }
    int thumb = 12 + (m->menu_first + m->menu_selected) * 44 / (m->menu_count > 1 ? m->menu_count - 1 : 1);
    gfx_vline(127, 12, 56, GFX_SET);
    gfx_fill(126, thumb, 2, 5, GFX_SET);
}

static void draw_save(const ui_model_t *m)
{
    char b[16];
    draw_header(m, "SAVE PROJECT");
    snprintf(b, sizeof(b), "%d/%d", m->save_slot + 1, 20);
    gfx_text(GFX_W - 3 - gfx_text_width(b, 1), 1, b, 1, GFX_CLEAR);

    gfx_text(2, 12, "NAME", 1, GFX_SET);
    for (int i = 0; i < 12; i++) {                      /* the name, one cell per character */
        int x = 32 + i * 8;
        char c[2] = {m->save_name[i], 0};
        if (i == m->save_cursor) {
            gfx_fill(x - 1, 10, 8, 10, GFX_SET);
            gfx_text(x, 11, c, 1, GFX_CLEAR);
        } else {
            gfx_text(x, 11, c, 1, GFX_SET);
            gfx_hline(x, x + 5, 19, GFX_SET);
        }
    }
    gfx_text(2, 21, m->save_slot_text, 1, GFX_SET);

    gfx_hline(0, GFX_W - 1, 29, GFX_SET);               /* the keyboard: same columns as the pads */
    for (int i = 0; i < UI_KEY_COUNT; i++) {
        int x = (i % 16) * 8 + 1, y = 32 + (i / 16) * 8;
        bool sel = i == m->save_key;
        gfx_op_t op = sel ? GFX_CLEAR : GFX_SET;
        if (sel) {                                      /* the selected key: inverse */
            gfx_fill(x - 1, y - 1, 7, 9, GFX_SET);
        }
        if (UI_KEYS[i] == ' ') {
            gfx_rect(x + 1, y + 2, 4, 4, op);           /* the space key */
        } else {
            char c[2] = {UI_KEYS[i], 0};
            gfx_text(x, y, c, 1, op);
        }
    }
    gfx_text_centered(GFX_W / 2, 57, "SAVE=OK  BACK=CANCEL", 1, GFX_SET);
}

static void draw_box(int x, int y, int w, int h)
{
    gfx_fill(x - 1, y - 1, w + 2, h + 2, GFX_CLEAR);        /* a dark margin around it */
    gfx_rect(x, y, w, h, GFX_SET);
}

void ui_draw(const ui_model_t *m)
{
    gfx_clear();
    if (m->save_dialog) {
        draw_save(m);
    } else if (m->menu) {
        draw_menu(m);
    } else {
        draw_header(m, NULL);
        if (m->matrix) {
            draw_matrices(m);
        } else {
            draw_overview(m);
        }
        draw_info(m);
        draw_cells(m);
    }
    if ((m->save_dialog || m->menu) && m->info_message) {   /* a message over the bottom of a dialog */
        gfx_fill(0, 53, GFX_W, 11, GFX_CLEAR);
        gfx_fill(0, 54, GFX_W, 10, GFX_SET);
        gfx_text_centered(GFX_W / 2, 56, m->info, 1, GFX_CLEAR);
    }
    if (m->popup) {
        draw_box(10, 13, 108, 32);
        gfx_text_centered(GFX_W / 2, 18, m->popup_name, 1, GFX_SET);
        int scale = gfx_text_width(m->popup_value, 2) <= 80 ? 2 : 1;
        gfx_text_centered(GFX_W / 2, scale == 2 ? 28 : 32, m->popup_value, scale, GFX_SET);
    }
    if (m->confirm) {
        draw_box(6, 12, 116, 40);
        gfx_text_centered(GFX_W / 2, 18, m->confirm_line1, 1, GFX_SET);
        gfx_text_centered(GFX_W / 2, 28, m->confirm_line2, 1, GFX_SET);
        gfx_text_centered(GFX_W / 2, 40, "ENC1=YES  BACK=NO", 1, GFX_SET);
    }
}

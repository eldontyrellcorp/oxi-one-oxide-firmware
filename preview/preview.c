/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Renders the screens on a PC: preview/preview.c + src/ui.c + src/gfx.c, writes preview/out/NAME.fb
 * (128x64 as 8 pages, 1024 bytes) which preview/to_png.py turns into images. */
#include <stdio.h>
#include <string.h>

#include "gfx.h"
#include "ui.h"

static seq_pattern_t pat;

static void dump(const char *name)
{
    char path[64];
    snprintf(path, sizeof(path), "preview/out/%s.fb", name);
    FILE *f = fopen(path, "wb");
    for (int p = 0; p < GFX_PAGES; p++) fwrite(gfx_page(p), 1, GFX_W, f);
    fclose(f);
}

static void cells(ui_model_t *m, const char *l[4], const char *v[4])
{
    for (int i = 0; i < 4; i++) {
        m->label[i] = l[i];
        snprintf(m->value[i], sizeof(m->value[i]), "%s", v[i]);
    }
}

int main(void)
{
    seq_pattern_clear(&pat);
    pat.length = 32;
    int notes[] = {48, 0, 0, 51, 0, 55, 0, 0, 48, 0, 53, 0, 0, 56, 0, 58};
    for (int i = 0; i < 16; i++) {
        if (notes[i]) pat.steps[i * 2 % 32].note[0] = (uint8_t)notes[i];
    }
    pat.steps[0].note[1] = 55; pat.steps[0].note[2] = 60;
    pat.steps[8].note[1] = 56;

    ui_model_t m;
    memset(&m, 0, sizeof(m));
    m.pat = &pat; m.track = 2; m.bpm = 124; m.clock = "INT"; m.running = true;
    m.pos = 11; m.page = 0; m.held_step = -1;
    m.muted[5] = 1;
    snprintf(m.info, sizeof(m.info), "C MINOR  P1/2  LEN 32");
    const char *nl[4] = {"VEL", "OCT", "GATE", "DIR"};
    const char *nv[4] = {"100", "2", "12", "FWD"};
    cells(&m, nl, nv);
    ui_draw(&m); dump("1_normal");

    const char *sl[4] = {"BPM", "SWING", "SCALE", "ROOT"};
    const char *sv[4] = {"124", "58%", "MINOR", "C"};
    cells(&m, sl, sv);
    m.highlight[2] = true;
    ui_draw(&m); dump("2_shift");
    m.highlight[2] = false;

    const char *pl[4] = {"VEL", "OCT", "GATE", "PROB"};
    const char *pv[4] = {"96", "2", "18", "75%"};
    cells(&m, pl, pv);
    m.held_step = 6; m.running = false; m.pos = -1;
    snprintf(m.info, sizeof(m.info), "STEP 7: C3 D#3 G3");
    ui_draw(&m); dump("3_step_held");
    m.held_step = -1;

    const char *el[4] = {"HITS", "LEN", "ROT", "DIR"};
    const char *ev[4] = {"5", "8", "2", "FWD"};
    cells(&m, el, ev);
    snprintf(m.info, sizeof(m.info), "..x.x.xx");
    m.running = true; m.pos = 4;
    ui_draw(&m); dump("4_euclid");

    snprintf(m.info, sizeof(m.info), "SAVED"); m.info_message = true;
    ui_draw(&m); dump("5_message");
    m.info_message = false; snprintf(m.info, sizeof(m.info), "C MINOR  P1/2  LEN 32");

    m.popup = true; m.highlight[0] = true;
    snprintf(m.popup_name, sizeof(m.popup_name), "HITS"); snprintf(m.popup_value, sizeof(m.popup_value), "5");
    ui_draw(&m); dump("6_popup");
    snprintf(m.popup_name, sizeof(m.popup_name), "SCALE"); snprintf(m.popup_value, sizeof(m.popup_value), "HARMI");
    ui_draw(&m); dump("6b_popup_text");
    m.popup = false; m.highlight[0] = false;

    m.confirm = true;
    snprintf(m.confirm_line1, sizeof(m.confirm_line1), "CLEAR TRACK 3?");
    snprintf(m.confirm_line2, sizeof(m.confirm_line2), "NOTES WILL BE LOST");
    ui_draw(&m); dump("7_confirm");
    m.confirm = false;

    m.menu = true; m.menu_count = 17; m.menu_first = 5; m.menu_selected = 2;
    snprintf(m.menu_title, sizeof(m.menu_title), "CONFIG MIDI");
    const char *mn[5] = {"T4 CHANNEL", "T5 CHANNEL", "T6 CHANNEL", "T7 CHANNEL", "T8 CHANNEL"};
    const char *mv[5] = {"4", "5", "6", "7", "8"};
    for (int i = 0; i < 5; i++) { snprintf(m.menu_name[i], 20, "%s", mn[i]); snprintf(m.menu_value[i], 9, "%s", mv[i]); }
    ui_draw(&m); dump("8_menu");

    /* the project list */
    snprintf(m.menu_title, sizeof(m.menu_title), "LOAD PROJECT");
    m.menu_count = 20; m.menu_first = 0; m.menu_selected = 2;
    const char *pn[5] = {"01 JAZZ TUNE", "02 (EMPTY)", "03 ACID LOOP 2", "04 (LOCKED)", "05 (EMPTY)"};
    const char *plv[5] = {"", "", "*", "", ""};
    for (int i = 0; i < 5; i++) { snprintf(m.menu_name[i], 20, "%s", pn[i]); snprintf(m.menu_value[i], 9, "%s", plv[i]); }
    ui_draw(&m); dump("9_load_list");
    m.info_message = true; snprintf(m.info, sizeof(m.info), "SLOT LOCKED");
    ui_draw(&m); dump("9b_list_message");
    m.info_message = false; m.menu = false;

    /* the save dialog */
    m.save_dialog = true; m.save_slot = 2; m.save_cursor = 9; m.save_key = 11;   /* the L key */
    snprintf(m.save_name, sizeof(m.save_name), "ACID LOOP   ");
    snprintf(m.save_slot_text, sizeof(m.save_slot_text), "SLOT 03  ACID LOOP 2");
    ui_draw(&m); dump("10_save");

    /* a matriceal track */
    memset(&m, 0, sizeof(m));
    m.track = 2; m.running = true; m.bpm = 120; m.clock = "INT"; m.held_step = -1; m.pos = -1;
    m.matrix = true; m.mx_sel = 1;
    seq_matrix_t mx;
    seq_matrix_default(&mx);
    mx.cell[MX_INTERVAL][1] = 6; mx.cell[MX_INTERVAL][2] = 0; mx.len[MX_INTERVAL] = 7;
    memcpy(m.mx_cell, mx.cell, sizeof(m.mx_cell)); memcpy(m.mx_len, mx.len, sizeof(m.mx_len));
    for (int k = 0; k < SEQ_MX; k++) m.mx_pos[k] = (k * 3 + 1) % mx.len[k];
    static const char *const ml[4] = {"GRID", "LEN", "SPEED", "BASE"};
    for (int i = 0; i < 4; i++) m.label[i] = ml[i];
    snprintf(m.value[0], 9, "INTRVL"); snprintf(m.value[1], 9, "7"); snprintf(m.value[2], 9, "x1"); snprintf(m.value[3], 9, "C3");
    snprintf(m.info, sizeof(m.info), "INTRVL x1 LEN 7");
    m.mode = "MATRIX";
    ui_draw(&m); dump("11_matrix");

    /* the header names the track's mode */
    memset(&m, 0, sizeof(m));
    m.pat = &pat; m.track = 0; m.bpm = 124; m.clock = "INT"; m.mode = "STOCH"; m.running = true;
    m.pos = 5; m.held_step = -1;
    snprintf(m.info, sizeof(m.info), "SONG 2/4  BAR 3/4");
    const char *cl[4] = {"SRC", "OUT", "MCLK", "S/S"};
    const char *cv[4] = {"JK 24", "24", "ALL", "ON"};
    cells(&m, cl, cv);
    ui_draw(&m); dump("12_header_mode_clock");

    /* the arranger */
    memset(&m, 0, sizeof(m));
    m.menu = true; snprintf(m.menu_title, sizeof(m.menu_title), "ARRANGER");
    m.menu_count = 5; m.menu_selected = 2;
    const char *an[5] = {"SONG", " 01 ALL x4", ">02 P1 x2", " 03 P2 x8", "+ ADD SECTION"};
    const char *av[5] = {"ON", "--------", "---MM---", "M-------", ""};
    for (int i = 0; i < 5; i++) { snprintf(m.menu_name[i], 20, "%s", an[i]); snprintf(m.menu_value[i], 9, "%s", av[i]); }
    ui_draw(&m); dump("13_arranger");
    return 0;
}

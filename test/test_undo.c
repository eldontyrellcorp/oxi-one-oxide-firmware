/* SPDX-License-Identifier: GPL-3.0-or-later */
/* gcc -Wall -Isrc test/test_undo.c src/undo.c src/seq.c */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "undo.h"

static void on(void *c, int t, uint8_t n, uint8_t v) { (void)c; (void)t; (void)n; (void)v; }
static void off(void *c, int t, uint8_t n) { (void)c; (void)t; (void)n; }

static undo_t u;

static int has(seq_t *s, int t, int step, int note) { return seq_step_find(&s->track[t].pat.steps[step], (uint8_t)note) >= 0; }

int main(void)
{
    static seq_t s;
    seq_init(&s, (seq_io_t){on, off, 0, 0});
    undo_clear(&u);
    assert(undo_undo(&u, &s) == -1 && undo_redo(&u, &s) == -1);

    /* three edits, undo them one by one, redo them again */
    for (int i = 0; i < 3; i++) {
        undo_record(&u, &s, 1);
        seq_step_toggle(&s.track[1].pat, i, 60 + i);
    }
    assert(has(&s, 1, 0, 60) && has(&s, 1, 2, 62));
    assert(undo_undo(&u, &s) == 1 && !has(&s, 1, 2, 62) && has(&s, 1, 1, 61));
    assert(undo_undo(&u, &s) == 1 && !has(&s, 1, 1, 61) && has(&s, 1, 0, 60));
    assert(undo_redo(&u, &s) == 1 && has(&s, 1, 1, 61) && !has(&s, 1, 2, 62));
    assert(undo_redo(&u, &s) == 1 && has(&s, 1, 2, 62));
    assert(undo_redo(&u, &s) == -1);
    assert(undo_undo(&u, &s) == 1 && undo_undo(&u, &s) == 1 && undo_undo(&u, &s) == 1);
    assert(!has(&s, 1, 0, 60) && undo_undo(&u, &s) == -1);          /* back to the start */

    /* a new edit after undoing throws the redo side away */
    undo_record(&u, &s, 1);
    seq_step_toggle(&s.track[1].pat, 5, 70);
    assert(u.redo_n == 0 && undo_redo(&u, &s) == -1);

    /* only the last 10 levels are kept, oldest dropped */
    undo_clear(&u);
    for (int i = 0; i < 15; i++) {
        undo_record(&u, &s, 2);
        seq_step_toggle(&s.track[2].pat, i, 40);
    }
    assert(u.undo_n == UNDO_LEVELS);
    int n = 0;
    while (undo_undo(&u, &s) >= 0) n++;
    assert(n == 10);
    assert(has(&s, 2, 0, 40) && has(&s, 2, 4, 40) && !has(&s, 2, 5, 40));   /* steps 0-4 were beyond reach */
    n = 0;
    while (undo_redo(&u, &s) >= 0) n++;
    assert(n == 10 && has(&s, 2, 14, 40));

    /* tracks are independent entries; undo goes to the track that changed, and matrices come back too */
    undo_clear(&u);
    undo_record(&u, &s, 3);
    s.track[3].mx.cell[MX_NOTE][4] = 7;
    undo_record(&u, &s, 4);
    seq_step_toggle(&s.track[4].pat, 0, 50);
    assert(undo_undo(&u, &s) == 4 && !has(&s, 4, 0, 50) && s.track[3].mx.cell[MX_NOTE][4] == 7);
    assert(undo_undo(&u, &s) == 3 && s.track[3].mx.cell[MX_NOTE][4] == 0);   /* the default for that cell */
    assert(undo_redo(&u, &s) == 3 && s.track[3].mx.cell[MX_NOTE][4] == 7);

    /* bad track numbers are ignored */
    undo_clear(&u);
    undo_record(&u, &s, -1);
    undo_record(&u, &s, SEQ_TRACKS);
    assert(u.undo_n == 0);

    puts("undo tests passed");
    return 0;
}

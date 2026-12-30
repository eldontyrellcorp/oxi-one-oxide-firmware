/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Undo / redo history for the track editing: up to UNDO_LEVELS steps each way.
 *
 * An entry is the whole state of one track's notes (its step pattern and its matrices) as it was before
 * a change. undo_record() is called just before editing; undo_undo() puts the last recorded state back
 * and keeps what it replaced so undo_redo() can bring it back. A new edit clears the redo side.
 * Pure logic, tested on the PC (test/test_undo.c).
 */
#ifndef UNDO_H
#define UNDO_H

#include <stdbool.h>

#include "seq.h"

#define UNDO_LEVELS 10

typedef struct {
    int8_t track;
    seq_pattern_t pat;
    seq_matrix_t mx;
} undo_entry_t;

typedef struct {
    undo_entry_t undo[UNDO_LEVELS], redo[UNDO_LEVELS];
    int undo_n, redo_n;             /* how many are stored; the last one is the most recent */
} undo_t;

void undo_clear(undo_t *u);

/* Remember `track` as it is now, before it is changed. The oldest level is dropped when full. */
void undo_record(undo_t *u, const seq_t *s, int track);

/* Step back / forward. They stop any sounding notes of the track and return its number, or -1 if there is
 * nothing to do. */
int undo_undo(undo_t *u, seq_t *s);
int undo_redo(undo_t *u, seq_t *s);

#endif

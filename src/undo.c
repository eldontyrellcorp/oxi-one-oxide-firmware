/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "undo.h"

#include <string.h>

void undo_clear(undo_t *u)
{
    u->undo_n = u->redo_n = 0;
}

static void capture(undo_entry_t *e, const seq_t *s, int track)
{
    e->track = (int8_t)track;
    e->pat = s->track[track].pat;
    e->mx = s->track[track].mx;
}

static void push(undo_entry_t *stack, int *n, const undo_entry_t *e)
{
    if (*n == UNDO_LEVELS) {
        memmove(stack, stack + 1, (UNDO_LEVELS - 1) * sizeof(*stack));
        (*n)--;
    }
    stack[(*n)++] = *e;
}

void undo_record(undo_t *u, const seq_t *s, int track)
{
    if (track < 0 || track >= SEQ_TRACKS) {
        return;
    }
    undo_entry_t e;
    capture(&e, s, track);
    push(u->undo, &u->undo_n, &e);
    u->redo_n = 0;
}

static int step(undo_entry_t *from, int *from_n, undo_entry_t *to, int *to_n, seq_t *s)
{
    if (*from_n == 0) {
        return -1;
    }
    undo_entry_t target = from[--(*from_n)];
    undo_entry_t now;
    capture(&now, s, target.track);
    push(to, to_n, &now);
    seq_release_track(s, target.track);
    s->track[target.track].pat = target.pat;
    s->track[target.track].mx = target.mx;
    return target.track;
}

int undo_undo(undo_t *u, seq_t *s)
{
    return step(u->undo, &u->undo_n, u->redo, &u->redo_n, s);
}

int undo_redo(undo_t *u, seq_t *s)
{
    return step(u->redo, &u->redo_n, u->undo, &u->undo_n, s);
}

/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Projects in the external flash: up to 20, each with a name.
 *
 * Only called when the user confirms a save or a load. 160 KB at
 * PROJECT_AREA_BASE are 20 slots of two 4 KB sectors; a save erases and
 * writes the older sector of its slot, so the newest good copy survives a
 * power cut mid-save. A project that needs more than one sector continues in
 * that copy's spill sector (another 160 KB after the first area).
 *
 * Safety: a sector is only ever erased if it is blank (all 0xFF) or already
 * holds one of our saves. Anything else is foreign data (the official
 * firmware's projects, say): the slot is reported LOCKED and nothing is
 * written. Never touches the protected first 8 KB (storage.h).
 */
#ifndef PERSIST_H
#define PERSIST_H

#include <stdbool.h>
#include <stdint.h>

#include "seq.h"

#define PROJECT_COUNT       20

/*
 * Where the project area starts. Chosen from a read-only map of one unit's flash: the
 * official firmware's data sits at the start (up to ~2.3 MB) and in a few sectors at the
 * very end, with ~5 MB blank in between. This is the middle of that blank stretch.
 */
#define PROJECT_AREA_BASE   0x4C0000u
#define PROJECT_AREA_SIZE   (PROJECT_COUNT * 2u * 4096u)
/* Right after it: one spill sector per copy, where a version-12 project continues if it outgrows its first sector. */
#define PROJECT_SPILL_SIZE  (PROJECT_COUNT * 2u * 4096u)
/* Then, per copy, PROJECT_EXT_SECTORS sectors where a version-15 project keeps its other patterns (see seq_bank_t). */
#define PROJECT_EXT_SECTORS 10u
#define PROJECT_EXT_SIZE    (PROJECT_COUNT * 2u * PROJECT_EXT_SECTORS * 4096u)
#define PROJECT_NAME_LEN    12

typedef struct {
    uint16_t bpm;
    uint8_t swing, scale, root, octave;
    /* config menu */
    uint8_t clock_src, gate_10v, pad_led_pct, button_led, screen_level;
    uint8_t channel[SEQ_TRACKS];        /* MIDI channel per track, 0-15 */
} persist_settings_t;

typedef enum {
    PERSIST_OK,
    PERSIST_NO_FLASH,       /* no flash chip, or too small */
    PERSIST_ERASE_REFUSED,  /* the SDK's erase limit; nothing was written */
    PERSIST_WRITE_FAILED,
    PERSIST_VERIFY_FAILED,
    PERSIST_NOTHING_SAVED,  /* load: that slot holds no valid project */
    PERSIST_LOCKED,         /* the slot's sectors hold data that is not ours: refused */
    PERSIST_BAD_SLOT,
    PERSIST_TOO_BIG,        /* save: more data than a slot holds; nothing was written */
} persist_result_t;

typedef enum { SLOT_EMPTY, SLOT_USED, SLOT_LOCKED } slot_state_t;

typedef struct {
    slot_state_t state;
    char name[PROJECT_NAME_LEN + 1];
    uint32_t counter;           /* save order across all slots: higher = newer */
} project_info_t;

/*
 * Backup and restore of one project, as the flash sectors of its newest copy: unit 0 is the project's sector, 1 the spill
 * sector, 2.. the pattern pool. Restoring writes into the slot's other copy and only then retires the old one.
 */
#define PERSIST_UNITS       (2u + PROJECT_EXT_SECTORS)
#define PERSIST_UNIT_SIZE   4096u
persist_result_t persist_backup_info(int slot, uint16_t *units, char name[PROJECT_NAME_LEN + 1]);
bool persist_backup_read(int slot, unsigned unit, unsigned off, uint8_t *dst, unsigned n);  /* after persist_backup_info(slot) */
persist_result_t persist_restore_begin(int slot);
persist_result_t persist_restore_prepare(unsigned unit);                                    /* erases it, if it isn't blank */
persist_result_t persist_restore_write(unsigned unit, unsigned off, const uint8_t *src, unsigned n);
persist_result_t persist_restore_end(void);                                                 /* checks the project, then it counts */

/* Reads the whole project area (a few tens of ms). */
persist_result_t persist_list(project_info_t out[PROJECT_COUNT]);

/* The name is cleaned up: printable ASCII only, trailing spaces cut, "UNTITLED" if empty. */
persist_result_t persist_save(int slot, const char *name, const seq_t *s, const persist_settings_t *set);

/* Fills the patterns (not the playing state), settings and name; changes nothing on failure. */
persist_result_t persist_load(int slot, seq_t *s, persist_settings_t *set, char name[PROJECT_NAME_LEN + 1]);

/*
 * Takes a project out of its slot (both of the slot's sectors are erased, the older one first). Only
 * ever called after the user confirms. Sectors that are blank are left alone, and a slot holding data
 * that is not ours is refused (PERSIST_LOCKED) without touching anything.
 */
persist_result_t persist_delete(int slot);

/* For tests. */
uint32_t persist_crc32(const void *data, unsigned len);

#endif

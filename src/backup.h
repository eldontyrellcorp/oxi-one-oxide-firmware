/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Project backup and restore over USB MIDI (SysEx F0 7D 'O' 'X' command ... F7), driven by the OXIDE Installer.
 * Replies carry command | 0x40 and a status. Data travels 7 bytes in 8 (their top bits first).
 */
#ifndef BACKUP_H
#define BACKUP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BACKUP_CHUNK    128u        /* bytes of a sector in one message */

enum { BK_HELLO = 1, BK_INFO, BK_READ, BK_BEGIN, BK_PREPARE, BK_WRITE, BK_END };
enum { BK_OK, BK_EMPTY, BK_LOCKED, BK_BUSY, BK_FAIL, BK_OFF, BK_RUNNING, BK_BAD };

typedef void (*backup_send_t)(const uint8_t *msg, size_t len);

/* Handles a SysEx message if it is a backup one (returns false if not). Nothing is read or written unless `enabled` and stopped. */
bool backup_sysex(const uint8_t *data, size_t len, bool enabled, bool running, backup_send_t send);

#endif

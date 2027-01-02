/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "backup.h"

#include <string.h>

#include "persist.h"

#define HEAD    5u                                              /* F0 7D 'O' 'X' command */
#define PACKED  (BACKUP_CHUNK + (BACKUP_CHUNK + 6u) / 7u)       /* a chunk, 7 in 8 */
_Static_assert(HEAD + 3u + PACKED + 1u <= 256u, "a message must fit the SDK's SysEx and output buffers");

static unsigned pack7(uint8_t *out, const uint8_t *in, unsigned n)
{
    unsigned w = 0;
    for (unsigned i = 0; i < n; i += 7) {
        unsigned m = n - i < 7 ? n - i : 7;
        uint8_t high = 0;
        for (unsigned k = 0; k < m; k++) {
            high |= (uint8_t)((in[i + k] >> 7) << k);
        }
        out[w++] = high;
        for (unsigned k = 0; k < m; k++) {
            out[w++] = in[i + k] & 0x7F;
        }
    }
    return w;
}

static void unpack7(uint8_t *out, const uint8_t *in, unsigned n)    /* n bytes out */
{
    for (unsigned i = 0; i < n; i += 7) {
        unsigned m = n - i < 7 ? n - i : 7;
        uint8_t high = *in++;
        for (unsigned k = 0; k < m; k++) {
            out[i + k] = (uint8_t)(*in++ | (((high >> k) & 1) << 7));
        }
    }
}

static uint8_t status_of(persist_result_t r)
{
    switch (r) {
    case PERSIST_OK:            return BK_OK;
    case PERSIST_NOTHING_SAVED: return BK_EMPTY;
    case PERSIST_LOCKED:        return BK_LOCKED;
    case PERSIST_ERASE_REFUSED: return BK_BUSY;
    case PERSIST_BAD_SLOT:      return BK_BAD;
    default:                    return BK_FAIL;
    }
}

bool backup_sysex(const uint8_t *data, size_t len, bool enabled, bool running, backup_send_t send)
{
    if (len < HEAD + 1 || data[0] != 0xF0 || data[1] != 0x7D || data[2] != 'O' || data[3] != 'X' || data[len - 1] != 0xF7) {
        return false;
    }
    uint8_t cmd = data[4];
    const uint8_t *a = data + HEAD;                 /* the arguments */
    size_t n = len - HEAD - 1;
    static uint8_t reply[HEAD + 2 + PACKED + 16];
    uint8_t *out = reply + HEAD + 1;                /* after the status */
    unsigned out_len = 0;
    uint8_t status = BK_BAD;
    if (!enabled) {
        status = BK_OFF;
    } else if (running) {
        status = BK_RUNNING;
    } else if (cmd == BK_HELLO) {
        status = BK_OK;
        out[out_len++] = 1;                         /* protocol version */
        out[out_len++] = PROJECT_COUNT;
        out[out_len++] = PERSIST_UNITS;
    } else if (cmd == BK_INFO && n == 1) {
        uint16_t units;
        char name[PROJECT_NAME_LEN + 1];
        status = status_of(persist_backup_info(a[0], &units, name));
        out[out_len++] = units & 0x7F;
        out[out_len++] = (units >> 7) & 0x7F;
        for (int i = 0; i < PROJECT_NAME_LEN && name[i]; i++) {
            out[out_len++] = (uint8_t)name[i] & 0x7F;
        }
    } else if (cmd == BK_READ && n == 3) {
        uint8_t raw[BACKUP_CHUNK];
        if (persist_backup_read(a[0], a[1], a[2] * BACKUP_CHUNK, raw, BACKUP_CHUNK)) {
            status = BK_OK;
            out_len = pack7(out, raw, BACKUP_CHUNK);
        }
    } else if (cmd == BK_BEGIN && n == 1) {
        status = status_of(persist_restore_begin(a[0]));
    } else if (cmd == BK_PREPARE && n == 1) {
        status = status_of(persist_restore_prepare(a[0]));
    } else if (cmd == BK_WRITE && n == 2 + PACKED) {
        uint8_t raw[BACKUP_CHUNK];
        unpack7(raw, a + 2, BACKUP_CHUNK);
        status = status_of(persist_restore_write(a[0], a[1] * BACKUP_CHUNK, raw, BACKUP_CHUNK));
    } else if (cmd == BK_END && n == 0) {
        status = status_of(persist_restore_end());
    }
    memcpy(reply, data, HEAD);
    reply[4] = cmd | 0x40;
    reply[HEAD] = status;
    reply[HEAD + 1 + out_len] = 0xF7;
    send(reply, HEAD + 2 + out_len);
    return true;
}

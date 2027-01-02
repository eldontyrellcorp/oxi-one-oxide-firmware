/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The unit's side of a backup on the host, for installer/test_backup.py: SysEx messages come in on stdin and replies go
 * out on stdout, over the RAM flash of stub_storage.c. "backup_pipe N" starts with N saved projects.
 */
#include <stdio.h>
#include <stdlib.h>

#include "backup.h"
#include "persist.h"

static void send(const uint8_t *msg, size_t n)
{
    fwrite(msg, 1, n, stdout);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    static seq_t s;
    seq_init(&s, (seq_io_t){0});
    for (int i = 0; i < (argc > 1 ? atoi(argv[1]) : 0); i++) {
        persist_settings_t set = {0};
        set.bpm = (uint16_t)(100 + i);
        char name[PROJECT_NAME_LEN + 1];
        snprintf(name, sizeof(name), "SONG %u", (unsigned)(i + 1) % 100);
        seq_step_toggle(&s.track[0].pat, i, 60 + i);
        if (persist_save(i, name, &s, &set) != PERSIST_OK) {
            return 1;
        }
    }
    static uint8_t msg[256];
    size_t n = 0;
    for (int c; (c = getchar()) != EOF;) {
        if (c == 0xF0) {
            n = 0;
        }
        if (n < sizeof(msg)) {
            msg[n++] = (uint8_t)c;
        }
        if (c == 0xF7) {
            backup_sysex(msg, n, true, false, send);
            n = 0;
        }
    }
    return 0;
}

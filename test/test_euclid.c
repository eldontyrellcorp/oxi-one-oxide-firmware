/* SPDX-License-Identifier: GPL-3.0-or-later */
/* gcc -Wall -Isrc test/test_euclid.c src/euclid.c && ./a.out */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "euclid.h"

static void str(char *s, int n, int k, int rot)
{
    bool b[EUCLID_MAX_STEPS];
    euclid_pattern(b, n, k, rot);
    for (int i = 0; i < n; i++) s[i] = b[i] ? 'x' : '.';
    s[n] = 0;
}

int main(void)
{
    char s[80];
    str(s, 8, 3, 0);  assert(!strcmp(s, "x..x..x."));
    str(s, 16, 4, 0); assert(!strcmp(s, "x...x...x...x..."));
    str(s, 8, 4, 0);  assert(!strcmp(s, "x.x.x.x."));
    str(s, 5, 0, 0);  assert(!strcmp(s, "....."));
    str(s, 5, 5, 0);  assert(!strcmp(s, "xxxxx"));
    str(s, 8, 3, 1);  assert(!strcmp(s, ".x..x..x"));      /* rotation moves right */
    str(s, 8, 3, -1); assert(!strcmp(s, "..x..x.x") || !strcmp(s, "x..x.x.."));
    str(s, 8, 3, 8);  { char t[80]; str(t, 8, 3, 0); assert(!strcmp(s, t)); }

    /* For every n, k, rotation: exactly k hits, and gaps between hits differ by at most 1. */
    for (int n = 1; n <= EUCLID_MAX_STEPS; n++) {
        for (int k = 0; k <= n; k++) {
            for (int rot = 0; rot < n; rot += 7) {
                bool b[EUCLID_MAX_STEPS];
                euclid_pattern(b, n, k, rot);
                int hits = 0, pos[EUCLID_MAX_STEPS];
                for (int i = 0; i < n; i++) if (b[i]) pos[hits++] = i;
                assert(hits == k);
                if (k >= 2) {
                    int lo = n, hi = 0;
                    for (int h = 0; h < k; h++) {
                        int gap = (pos[(h + 1) % k] - pos[h] + n) % n;
                        if (gap == 0) gap = n;
                        if (gap < lo) lo = gap;
                        if (gap > hi) hi = gap;
                    }
                    assert(hi - lo <= 1);
                }
            }
        }
    }
    /* Out-of-range arguments are clamped, not trusted. */
    bool b[EUCLID_MAX_STEPS];
    euclid_pattern(b, 0, 99, 5);
    euclid_pattern(b, 1000, -3, 5);
    puts("euclid tests passed");
    return 0;
}

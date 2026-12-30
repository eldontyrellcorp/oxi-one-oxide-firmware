/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "euclid.h"

void euclid_pattern(bool *out, int n, int k, int rotation)
{
    n = n < 1 ? 1 : n > EUCLID_MAX_STEPS ? EUCLID_MAX_STEPS : n;
    k = k < 0 ? 0 : k > n ? n : k;
    int rot = ((rotation % n) + n) % n;
    for (int i = 0; i < n; i++) {
        out[(i + rot) % n] = (i * k) % n < k;
    }
}

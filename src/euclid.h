/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Euclidean rhythms: k hits spread as evenly as possible over n steps. */
#ifndef EUCLID_H
#define EUCLID_H

#include <stdbool.h>

#define EUCLID_MAX_STEPS 64

/*
 * Fills out[0..n-1]. Hits are as evenly spaced as possible (gaps differ by at
 * most one step) and, with rotation 0, the first step is a hit: E(3,8) is
 * x..x..x., E(4,16) is every fourth step. Rotation moves the pattern right.
 * n is clamped to 1..EUCLID_MAX_STEPS and k to 0..n.
 */
void euclid_pattern(bool *out, int n, int k, int rotation);

#endif

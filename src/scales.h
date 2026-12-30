/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SCALES_H
#define SCALES_H

#include <stdint.h>

typedef struct {
    const char *name;
    const char *abbr;       /* 5 characters at most, for the encoder cells */
    uint8_t count;
    uint8_t interval[12];
} scale_t;

static const scale_t scales[] = {
    {"MAJOR", "MAJOR", 7, {0, 2, 4, 5, 7, 9, 11}},
    {"MINOR", "MINOR", 7, {0, 2, 3, 5, 7, 8, 10}},
    {"DORIAN", "DORIA", 7, {0, 2, 3, 5, 7, 9, 10}},
    {"PHRYGIAN", "PHRYG", 7, {0, 1, 3, 5, 7, 8, 10}},
    {"LYDIAN", "LYDIA", 7, {0, 2, 4, 6, 7, 9, 11}},
    {"MIXOLYD", "MIXOL", 7, {0, 2, 4, 5, 7, 9, 10}},
    {"HARM MIN", "HARMI", 7, {0, 2, 3, 5, 7, 8, 11}},
    {"PENT MAJ", "PNTMJ", 5, {0, 2, 4, 7, 9}},
    {"PENT MIN", "PNTMN", 5, {0, 3, 5, 7, 10}},
    {"BLUES", "BLUES", 6, {0, 3, 5, 6, 7, 10}},
    {"WHOLE", "WHOLE", 6, {0, 2, 4, 6, 8, 10}},
    {"CHROMATIC", "CHROM", 12, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}},
};
#define SCALE_COUNT ((int)(sizeof(scales) / sizeof(scales[0])))

#endif

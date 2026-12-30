/* SPDX-License-Identifier: GPL-3.0-or-later */
/* RAM stand-in for the SDK's storage.h, with the same protection and erase rules. */
#include <stdlib.h>
#include <string.h>

#include "storage.h"

#define SIZE (8u * 1024 * 1024)
static uint8_t *mem;
unsigned stub_erases, stub_writes;
unsigned stub_lowest_touched = 0xFFFFFFFFu, stub_highest_touched;
bool stub_refuse_erase;

bool storage_init(void)
{
    if (!mem) { mem = malloc(SIZE); memset(mem, 0xFF, SIZE); }
    return true;
}
uint32_t storage_size(void) { return SIZE; }
void storage_read(uint32_t a, void *b, size_t n) { memcpy(b, mem + a, n); }
bool storage_write(uint32_t a, const void *d, size_t n)
{
    if (a < STORAGE_PROTECTED_END || a + n > SIZE) return false;
    for (size_t i = 0; i < n; i++) mem[a + i] &= ((const uint8_t *)d)[i];   /* NOR: only 1 -> 0 */
    stub_writes++;
    if (a < stub_lowest_touched) stub_lowest_touched = a;
    if (a + n > stub_highest_touched) stub_highest_touched = a + (unsigned)n;
    return true;
}
bool storage_erase(uint32_t a, size_t n)
{
    if (stub_refuse_erase || a < STORAGE_PROTECTED_END || a + n > SIZE) return false;
    memset(mem + (a & ~(STORAGE_SECTOR_SIZE - 1u)), 0xFF, ((n + STORAGE_SECTOR_SIZE - 1) / STORAGE_SECTOR_SIZE) * STORAGE_SECTOR_SIZE);
    stub_erases++;
    if (a < stub_lowest_touched) stub_lowest_touched = a;
    if (a + n > stub_highest_touched) stub_highest_touched = a + (unsigned)n;
    return true;
}
void stub_corrupt(uint32_t a) { mem[a] ^= 0x55; }
uint32_t stub_slot(int i) { return SIZE - (uint32_t)(2 - i) * 4096; }

/* Test helpers: write anything anywhere (like a foreign firmware would), bypassing the NOR rule. */
void stub_raw(uint32_t a, const void *d, size_t n) { memcpy(mem + a, d, n); }
uint32_t stub_sector(int slot, int which) { return 0x4C0000u + (uint32_t)(slot * 2 + which) * 4096; }

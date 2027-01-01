/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The USB side of the monome grid mode: a serial port (CDC) next to the MIDI interface that appears only while the mode is on,
 * with the USB names a monome host looks for: manufacturer and product "monome", and a serial number "m" and 7 digits.
 * Leaving the mode restores the normal names (each change re-enumerates: USB MIDI drops for about half a second).
 */
#ifndef MONOME_USB_H
#define MONOME_USB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void monome_usb_init(void);                 /* before midi_init() */
void monome_usb_enable(bool on);            /* switch the USB identity and re-enumerate */
bool monome_usb_enabled(void);
bool monome_usb_ready(void);                /* enabled, attached again and opened by a host */
size_t monome_usb_read(uint8_t *buf, size_t max);
void monome_usb_write(const uint8_t *data, size_t n);

#endif

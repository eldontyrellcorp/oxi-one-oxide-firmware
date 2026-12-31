/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The Bluetooth chip's serial link (USART3). The chip passes MIDI as plain bytes: whatever is written goes out over
 * Bluetooth, and what comes in over Bluetooth is read here. Adapted from the OXI ONE SDK's ble_midi example (MIT).
 */
#ifndef BLE_H
#define BLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Starts the chip's application and the serial port at `baud`; with 0 the chip is held in reset again. Another baud while on re-opens the port. */
void ble_set(uint32_t baud);
uint32_t ble_baud(void);

/* Queue bytes to send; all or nothing (false if off or the 256-byte buffer is too full). */
bool ble_write(const uint8_t *bytes, size_t len);
bool ble_read_byte(uint8_t *byte);

/* Bytes received and sent since the port was opened, and the last byte received (for finding out what the chip speaks). */
uint32_t ble_rx_count(void);
uint32_t ble_tx_count(void);
uint8_t ble_last_rx(void);

#endif

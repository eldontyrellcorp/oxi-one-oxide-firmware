/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "monome_usb.h"

#include <stdio.h>
#include <string.h>

#include "tusb.h"
#include "usb.h"

#include "stm32f4xx.h"       /* UID_BASE */

static volatile bool enabled;

/* ---- the serial function (interfaces 2: the control and the data interface, grouped by an association descriptor) ---- */
static uint16_t cdc_descriptor(uint8_t *desc, uint8_t first_itf)
{
    if (!enabled) {
        return 0;
    }
    const uint8_t d[] = {
        TUD_CDC_DESCRIPTOR(first_itf, 0, 0x83, 8, 0x02, 0x82, 64),     /* EP3 IN for the notifications, EP2 for the data */
    };
    if (desc) {
        memcpy(desc, d, sizeof(d));
    }
    return sizeof(d);
}

static const usbd_class_driver_t cdc_driver = {
    .name = "CDC",
    .init = cdcd_init,
    .deinit = cdcd_deinit,
    .reset = cdcd_reset,
    .open = cdcd_open,
    .control_xfer_cb = cdcd_control_xfer_cb,
    .xfer_cb = cdcd_xfer_cb,
    .xfer_isr = NULL,
    .sof = NULL,
};

static const usb_function_t cdc_function = {
    .descriptor = cdc_descriptor,
    .interfaces = 2,
    .iad = true,
    .driver = &cdc_driver,
    .service = NULL,
    .mounted = NULL,
};

void monome_usb_init(void)
{
    usb_add_function(&cdc_function);
}

void monome_usb_enable(bool on)
{
    if (on != enabled) {
        enabled = on;
        usb_reconnect();
    }
}

bool monome_usb_enabled(void)
{
    return enabled;
}

bool monome_usb_ready(void)
{
    return enabled && !usb_reconnecting() && tud_cdc_connected();
}

size_t monome_usb_read(uint8_t *buf, size_t max)
{
    if (!enabled || usb_reconnecting()) {
        return 0;
    }
    usb_lock();
    size_t n = tud_cdc_available() ? tud_cdc_read(buf, (uint32_t)max) : 0;
    usb_unlock();
    return n;
}

void monome_usb_write(const uint8_t *data, size_t n)
{
    if (!enabled || usb_reconnecting()) {
        return;
    }
    usb_lock();
    while (n > 0) {
        uint32_t room = tud_cdc_write_available();
        if (room == 0) {
            break;                              /* the host is not reading: drop the rest rather than wait */
        }
        uint32_t k = n < room ? (uint32_t)n : room;
        tud_cdc_write(data, k);
        data += k;
        n -= k;
    }
    tud_cdc_write_flush();
    usb_unlock();
}

/* ---- the names ---- */
extern const uint16_t *__real_tud_descriptor_string_cb(uint8_t index, uint16_t langid);

/* The linker routes the SDK's string descriptors here (-Wl,--wrap=tud_descriptor_string_cb). */
const uint16_t *__wrap_tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    if (!enabled || index < 1 || index > 3) {
        return __real_tud_descriptor_string_cb(index, langid);
    }
    static uint16_t desc[16];
    char text[16];
    if (index == 3) {                           /* "m" and 7 digits, made from the chip's unique ID: the same on every plug-in */
        const uint8_t *uid = (const uint8_t *)UID_BASE;
        uint32_t h = 2166136261u;
        for (int i = 0; i < 12; i++) {
            h = (h ^ uid[i]) * 16777619u;
        }
        snprintf(text, sizeof(text), "m%07lu", (unsigned long)(h % 10000000u));
    } else {
        snprintf(text, sizeof(text), "monome");
    }
    size_t len = strlen(text);
    for (size_t i = 0; i < len; i++) {
        desc[1 + i] = (uint8_t)text[i];
    }
    desc[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * len + 2));
    return desc;
}

/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Read by the SDK's tusb_config.h: TinyUSB's serial (CDC) class, for the monome grid mode (monome_usb.c). */
#ifndef TUSB_CONFIG_APP_H
#define TUSB_CONFIG_APP_H

#define CFG_TUD_CDC                 1
#define CFG_TUD_CDC_RX_BUFSIZE      128
#define CFG_TUD_CDC_TX_BUFSIZE      256
#define CFG_TUD_CDC_EP_BUFSIZE      64

#endif

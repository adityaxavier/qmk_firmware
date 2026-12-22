// Copyright 2024 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef RAW_ENABLE

#    include "quantum.h"
#    include "wireless.h"
#    include "raw_hid.h"
#    include "usb_main.h"

// Raw HID (VIA) replies go to the 2.4G dongle / BT module when the wireless host driver is active.
void wireless_send_raw_hid(uint8_t *data, uint8_t length) {
#    ifdef KEEP_USB_CONNECTION_IN_WIRELESS_MODE
    // The cable stays live in this configuration, so the request came from there.
    if (USB_DRIVER.state == USB_ACTIVE) {
        extern host_driver_t chibios_driver;
        chibios_driver.send_raw_hid(data, length);
        return;
    }
#    endif
    md_send_raw(data, length);
}

void md_receive_raw_cb(uint8_t *data, uint8_t length) {
    raw_hid_receive(data, length);
}

#endif

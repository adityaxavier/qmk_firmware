
// Copyright 2024 Su (@isuua)
// SPDX-License-Identifier: GPL-2.0-or-later

#include "quantum.h"
#include "wireless.h"
#include "smsg.h"

#ifndef WLS_INQUIRY_BAT_TIME
#    define WLS_INQUIRY_BAT_TIME 3000
#endif

#ifndef WLS_RECONNECT_INTERVAL
#    define WLS_RECONNECT_INTERVAL 2000
#endif

// Link down for this long: restart the radio's Bluetooth. Doubles up to the maximum.
#ifndef WLS_LINK_RETRY_MIN
#    define WLS_LINK_RETRY_MIN 8000
#endif
#ifndef WLS_LINK_RETRY_MAX
#    define WLS_LINK_RETRY_MAX 60000
#endif
// How long the radio stays switched off during a restart.
#ifndef WLS_LINK_RESTART_GAP
#    define WLS_LINK_RESTART_GAP 500
#endif
// How long the module gets to confirm a link after a wake-up.
#ifndef WLS_LINK_VERIFY_TIMEOUT
#    define WLS_LINK_VERIFY_TIMEOUT 1500
#endif

static uint8_t wls_devs = DEVS_USB;

static bool link_restarting = false; // radio off, waiting to select the device again
static uint32_t link_restart_time = 0;
static bool link_down = false;
static uint32_t link_down_time = 0;
static uint32_t link_retry_delay = WLS_LINK_RETRY_MIN;
static bool link_verifying = false;
static uint32_t link_verify_time = 0;
static uint8_t link_verify_msgs = 0;
static bool link_module_confirms = false; // the module has confirmed a live link before

static bool wireless_is_bt(uint8_t devs) {
    return (devs >= DEVS_BT1) && (devs <= DEVS_BT5);
}

/* Switch the radio's Bluetooth off and on again, like going to USB mode and back by hand.
 * Selecting the device it is already on is not always enough to get it advertising again.
 * This talks to the module directly: wireless_devs_change() counts as user activity and
 * would keep the keyboard from ever going to sleep while the host is away. */
void wireless_link_restart(void) {
    if (!wireless_is_bt(wls_devs) || link_restarting) {
        return;
    }
    md_send_devctrl(MD_SND_CMD_DEVCTRL_USB);
    *md_getp_state()     = MD_STATE_DISCONNECTED;
    *md_getp_indicator() = 0;
    link_restarting      = true;
    link_restart_time    = sync_timer_read32();
    link_verifying       = false;
}

bool wireless_link_is_restarting(void) {
    return link_restarting;
}

static void wireless_link_task(void) {
    if (!wireless_is_bt(wls_devs)) {
        link_restarting = false;
        link_verifying  = false;
        link_down       = false;
        return;
    }

    if (link_restarting) {
        if (sync_timer_elapsed32(link_restart_time) >= WLS_LINK_RESTART_GAP) {
            link_restarting = false;
            link_down       = false;
            md_devs_change(wls_devs, false);
        }
        return;
    }

    if (lpwr_get_state() != LPWR_NORMAL) {
        link_down = false;
        return;
    }

    switch (*md_getp_state()) {
        case MD_STATE_CONNECTED: {
            link_down        = false;
            link_retry_delay = WLS_LINK_RETRY_MIN;

            /* The state may be left over from before the MCU slept: a "disconnected" message
             * can get lost while it is in STOP, and then nothing ever reconnects. */
            if (link_verifying) {
                uint32_t elapsed = sync_timer_elapsed32(link_verify_time);

                if (md_get_link_msgs() != link_verify_msgs) {
                    link_verifying       = false;
                    link_module_confirms = true;
                } else if ((elapsed >= WLS_LINK_VERIFY_TIMEOUT && !smsg_is_busy()) || (elapsed >= WLS_LINK_VERIFY_TIMEOUT * 2)) {
                    link_verifying = false;
                    // Never drop a good link because this module doesn't confirm at all.
                    if (link_module_confirms) {
                        wireless_link_restart();
                    }
                }
            }
        } break;
        case MD_STATE_PAIRING: {
            link_down      = false;
            link_verifying = false;
        } break;
        default: {
            link_verifying = false;
            if (!link_down) {
                link_down      = true;
                link_down_time = sync_timer_read32();
            } else if (sync_timer_elapsed32(link_down_time) >= link_retry_delay) {
                link_retry_delay = MIN(link_retry_delay * 2, WLS_LINK_RETRY_MAX);
                wireless_link_restart();
            }
        } break;
    }
}

/* Called when a report cannot be sent because the link is down.
 * The vendor code re-sent the "switch to device" command on every single
 * report, so mashing keys after a wake kept restarting the module's
 * reconnect and made waking up very slow. Only nudge it every 2s. */
static void wireless_request_reconnect(void) {
    static uint32_t last_request = 0;

    // Selecting the device again would cancel pairing, or cut a radio restart short.
    if (*md_getp_state() == MD_STATE_PAIRING || link_restarting) {
        return;
    }
    link_retry_delay = WLS_LINK_RETRY_MIN; // somebody is typing: don't wait out a long back-off

    if (last_request && sync_timer_elapsed32(last_request) < WLS_RECONNECT_INTERVAL) {
        return;
    }
    last_request = sync_timer_read32();
    if (!last_request) last_request = 1;

    wireless_devs_change(wls_devs, wls_devs, false);
}

void last_matrix_activity_trigger(void);

uint8_t wireless_keyboard_leds(void);
void wireless_send_keyboard(report_keyboard_t *report);
void wireless_send_nkro(report_nkro_t *report);
void wireless_send_mouse(report_mouse_t *report);
void wireless_send_extra(report_extra_t *report);
#ifdef RAW_ENABLE
void wireless_send_raw_hid(uint8_t *data, uint8_t length);
#endif

host_driver_t wireless_driver = {
    .keyboard_leds = wireless_keyboard_leds,
    .send_keyboard = wireless_send_keyboard,
    .send_nkro     = wireless_send_nkro,
    .send_mouse    = wireless_send_mouse,
    .send_extra    = wireless_send_extra,
#ifdef RAW_ENABLE
    .send_raw_hid = wireless_send_raw_hid,
#endif
};

void wireless_init(void) {

    md_init();
}

uint8_t wireless_keyboard_leds(void) {

    if (*md_getp_state() == MD_STATE_CONNECTED) {
        return *md_getp_indicator();
    }

    return 0;
}

void wireless_send_keyboard(report_keyboard_t *report) {
    uint8_t wls_report_kb[MD_SND_CMD_KB_LEN] = {0};

    if (*md_getp_state() != MD_STATE_CONNECTED) {
        md_set_report_lost(); // send the current keys once the link is back
        wireless_request_reconnect();
        return;
    }

    if (report != NULL) {
        memcpy(wls_report_kb, (uint8_t *)report, sizeof(wls_report_kb));
    }
    md_send_kb(wls_report_kb);
}

void wireless_send_nkro(report_nkro_t *report) {
    static report_keyboard_t temp_report_keyboard = {0};
    uint8_t wls_report_nkro[MD_SND_CMD_NKRO_LEN]  = {0};

    if (*md_getp_state() != MD_STATE_CONNECTED) {
        wireless_request_reconnect();
        return;
    }

    if (report != NULL) {
        report_nkro_t temp_report_nkro = *report;
        uint8_t key_count              = 0;

        temp_report_keyboard.mods = temp_report_nkro.mods;
        for (uint8_t i = 0; i < NKRO_REPORT_BITS; i++) {
            key_count += __builtin_popcount(temp_report_nkro.bits[i]);
        }

        // find key up and del it.
        for (uint8_t i = 0; i < KEYBOARD_REPORT_KEYS && temp_report_keyboard.keys[i]; i++) {
            uint8_t usageid = 0x00;
            uint8_t n;

            for (uint8_t c = 0; c < key_count; c++) {
                for (n = 0; n < NKRO_REPORT_BITS && !temp_report_nkro.bits[n]; n++) {}
                usageid = (n << 3) | biton(temp_report_nkro.bits[n]);
                del_key_bit(&temp_report_nkro, usageid);
                if (usageid == temp_report_keyboard.keys[i]) {
                    break;
                }
            }

            if (usageid != temp_report_keyboard.keys[i]) {
                temp_report_keyboard.keys[i] = 0x00;
            }
        }

        /*
         * Use NKRO for sending when more than 6 keys are pressed
         * to solve the issue of the lack of a protocol flag in wireless mode.
         */

        temp_report_nkro = *report;

        for (uint8_t i = 0; i < key_count; i++) {
            uint8_t usageid;
            uint8_t idx, n = 0;

            for (n = 0; n < NKRO_REPORT_BITS && !temp_report_nkro.bits[n]; n++) {}
            usageid = (n << 3) | biton(temp_report_nkro.bits[n]);
            del_key_bit(&temp_report_nkro, usageid);

            for (idx = 0; idx < KEYBOARD_REPORT_KEYS; idx++) {
                if (temp_report_keyboard.keys[idx] == usageid) {
                    break;
                }
                if (temp_report_keyboard.keys[idx] == 0x00) {
                    temp_report_keyboard.keys[idx] = usageid;
                    break;
                }
            }

            if (idx == KEYBOARD_REPORT_KEYS && (usageid < (MD_SND_CMD_NKRO_LEN * 8))) {
                wls_report_nkro[usageid / 8] |= 0x01 << (usageid % 8);
            }
        }
    } else {
        memset(&temp_report_keyboard, 0, sizeof(temp_report_keyboard));
    }

    wireless_driver.send_keyboard(&temp_report_keyboard);
    md_send_nkro(wls_report_nkro);
}

void wireless_send_mouse(report_mouse_t *report) {
    typedef struct {
        uint8_t buttons;
        int8_t x;
        int8_t y;
        int8_t z;
        int8_t h;
    } __attribute__((packed)) wls_report_mouse_t;

    wls_report_mouse_t wls_report_mouse = {0};

    if (*md_getp_state() != MD_STATE_CONNECTED) {
        wireless_request_reconnect();
        return;
    }

    if (report != NULL) {
        wls_report_mouse.buttons = report->buttons;
        wls_report_mouse.x       = report->x;
        wls_report_mouse.y       = report->y;
        wls_report_mouse.z       = report->h;
        wls_report_mouse.h       = report->v;
    }

    md_send_mouse((uint8_t *)&wls_report_mouse);
}

void wireless_send_extra(report_extra_t *report) {
    uint16_t usage = 0;

    if (*md_getp_state() != MD_STATE_CONNECTED) {
        wireless_request_reconnect();
        return;
    }

    if (report != NULL) {
        usage = report->usage;

        switch (usage) {
            case 0x81:
            case 0x82:
            case 0x83: { // system usage
                usage = 0x01 << (usage - 0x81);
                md_send_system((uint8_t *)&usage);
            } break;
            default: {
                md_send_consumer((uint8_t *)&usage);
            } break;
        }
    }
}

void wireless_devs_change_user(uint8_t old_devs, uint8_t new_devs, bool reset) __attribute__((weak));
void wireless_devs_change_user(uint8_t old_devs, uint8_t new_devs, bool reset) {}

void wireless_devs_change_kb(uint8_t old_devs, uint8_t new_devs, bool reset) __attribute__((weak));
void wireless_devs_change_kb(uint8_t old_devs, uint8_t new_devs, bool reset) {}

void wireless_devs_change(uint8_t old_devs, uint8_t new_devs, bool reset) {
    bool changed = (old_devs == DEVS_USB) ? (new_devs != DEVS_USB) : (new_devs == DEVS_USB);

    if (changed) {
        set_transport((new_devs != DEVS_USB) ? TRANSPORT_WLS : TRANSPORT_USB);
    }

    if ((wls_devs != new_devs) || reset) {
        link_restarting      = false;
        link_verifying       = false;
        link_down            = false;
        link_retry_delay     = WLS_LINK_RETRY_MIN;
        *md_getp_state()     = MD_STATE_DISCONNECTED;
        *md_getp_indicator() = 0;
    } else if (wireless_is_bt(new_devs) && (*md_getp_state() == MD_STATE_CONNECTED)) {
        // Woken up with the link supposedly alive: the module should confirm it.
        link_verifying   = true;
        link_verify_time = sync_timer_read32();
        link_verify_msgs = md_get_link_msgs();
    }

    wls_devs = new_devs;
    last_matrix_activity_trigger();

    md_devs_change(new_devs, reset);
    wireless_devs_change_kb(old_devs, new_devs, reset);
    wireless_devs_change_user(old_devs, new_devs, reset);
}

uint8_t wireless_get_current_devs(void) {
    return wls_devs;
}

void wireless_pre_task(void) __attribute__((weak));
void wireless_pre_task(void) {}

void wireless_post_task(void) __attribute__((weak));
void wireless_post_task(void) {}

void wireless_task(void) {

    wireless_pre_task();
    lpwr_task();
    md_main_task();
    wireless_post_task();
    wireless_link_task();

    /* A key report was lost on the way to the module: once the queue has drained,
     * send the current key state again so the host releases any key it thinks is
     * still held (otherwise it auto-repeats that key). */
    if ((get_transport() == TRANSPORT_WLS) && !smsg_is_busy() && (*md_getp_state() == MD_STATE_CONNECTED) && md_take_report_lost()) {
        send_keyboard_report();
    }

    /* usb_remote_wakeup() should be invoked last so that we have chance
     * to switch to wireless after start-up when usb is not connected
     */
    if (get_transport() == TRANSPORT_USB) {
        usb_remote_wakeup();
    } else if (lpwr_get_state() == LPWR_NORMAL) {
        static uint32_t inqtimer = 0x00;

        if (sync_timer_elapsed32(inqtimer) >= (WLS_INQUIRY_BAT_TIME)) {
            if (md_inquire_bat()) {
                inqtimer = sync_timer_read32();
            }
        }
    }
}

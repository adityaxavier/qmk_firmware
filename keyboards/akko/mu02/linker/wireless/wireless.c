
// Copyright 2024 Su (@isuua)
// SPDX-License-Identifier: GPL-2.0-or-later

#include "quantum.h"
#include "wireless.h"
#include "smsg.h"
#include "keyboards/akko/mu02/dbg/dbg.h"

#ifndef WLS_INQUIRY_BAT_TIME
#    define WLS_INQUIRY_BAT_TIME 3000
#endif

#ifndef WLS_RECONNECT_INTERVAL
#    define WLS_RECONNECT_INTERVAL 2000
#endif

// Link down for this long while awake: restart the radio's Bluetooth, once.
#ifndef WLS_LINK_DOWN_TIMEOUT
#    define WLS_LINK_DOWN_TIMEOUT 30000
#endif
// The link has to last this long before another automatic restart is allowed.
#ifndef WLS_LINK_STABLE_TIME
#    define WLS_LINK_STABLE_TIME 60000
#endif
// The same while the module says it is looking for its host.
#ifndef WLS_LINK_SEARCH_TIMEOUT
#    define WLS_LINK_SEARCH_TIMEOUT 120000
#endif
// After a boot, how long the module gets to report its link before it is restarted.
#ifndef WLS_LINK_BOOT_TIMEOUT
#    define WLS_LINK_BOOT_TIMEOUT 2000
#endif
// How long the radio stays switched off during a restart.
#ifndef WLS_LINK_RESTART_GAP
#    define WLS_LINK_RESTART_GAP 500
#endif

static uint8_t wls_devs   = DEVS_USB;
static uint8_t radio_devs = 0xFF; // the device the module was last told to use

static bool link_restarting       = false; // radio off, waiting to select the device again
static uint32_t link_restart_time = 0;
static bool link_auto_used        = false; // automatic restart spent for this outage
static bool link_boot_check       = false;
static bool link_was_up           = false;
static uint32_t link_since        = 0; // when the link last went up or down

void wireless_devs_change_kb(uint8_t old_devs, uint8_t new_devs, bool reset);

static bool wireless_is_bt(uint8_t devs) {
    return (devs >= DEVS_BT1) && (devs <= DEVS_BT5);
}

static void wireless_link_reset(void) {
    link_restarting = false;
    link_auto_used  = false;
    link_boot_check = false;
    link_was_up     = false;
    link_since      = sync_timer_read32();
}

/* Switch the radio's Bluetooth off and on again, like going to USB mode and back by hand.
 * Selecting the device it is already on doesn't do that. On the contrary: it answers with
 * "disconnected" and stops looking for the host, also when it was about to reconnect.
 * This talks to the module directly: wireless_devs_change() counts as user activity and
 * would keep the keyboard awake while the host is away. */
void wireless_link_restart(void) {
    if (!wireless_is_bt(wls_devs) || link_restarting) {
        return;
    }
    md_send_devctrl(MD_SND_CMD_DEVCTRL_USB);
    md_link_forget();
    *md_getp_state()     = MD_STATE_DISCONNECTED;
    *md_getp_indicator() = 0;
    link_restarting      = true;
    link_restart_time    = sync_timer_read32();
    wireless_devs_change_kb(wls_devs, wls_devs, false); // blink until the link is back
}

bool wireless_link_is_restarting(void) {
    return link_restarting;
}

/* The radio keeps running while the MCU resets, so it can already be connected and have
 * nothing new to report. Without a state from it no key would be sent. It can also answer that
 * it is disconnected without looking for the host. Restart it in both cases, but leave it alone
 * once it is looking: after a long sleep the host needs more than a couple of seconds. */
void wireless_link_check_after_boot(void) {
    link_boot_check = true;
    md_link_forget();
    link_since      = sync_timer_read32();
}

/* The host can take a long time to come back, and every restart aborts a reconnect that is
 * under way. So restart by ourselves only once per outage, after a generous wait, and never
 * while the module says the link is up. */
static void wireless_link_task(void) {
    if (!wireless_is_bt(wls_devs)) {
        return;
    }

    if (link_restarting) {
        if (sync_timer_elapsed32(link_restart_time) >= WLS_LINK_RESTART_GAP) {
            link_restarting = false;
            link_was_up     = false;
            link_since      = sync_timer_read32();
            md_devs_change(wls_devs, false);
        }
        return;
    }

    if (lpwr_get_state() != LPWR_NORMAL || *md_getp_state() == MD_STATE_PAIRING) {
        link_since = sync_timer_read32();
        return;
    }

    bool up = (*md_getp_state() == MD_STATE_CONNECTED);

    if (link_boot_check) {
        if (up || md_link_is_reconnecting()) {
            link_boot_check = false;
        } else if (smsg_is_busy()) {
            link_since = sync_timer_read32(); // the module may still be waking up
        } else if (sync_timer_elapsed32(link_since) >= WLS_LINK_BOOT_TIMEOUT) {
            link_boot_check = false;
            dbg_log("radio neither connected nor reconnecting after boot: restarting it");
            wireless_link_restart();
        }
        return;
    }

    if (up != link_was_up) {
        link_was_up = up;
        link_since  = sync_timer_read32();
    } else if (up) {
        if (sync_timer_elapsed32(link_since) >= WLS_LINK_STABLE_TIME) {
            link_auto_used = false;
        }
    } else if (!link_auto_used && (sync_timer_elapsed32(link_since) >= (md_link_is_reconnecting() ? WLS_LINK_SEARCH_TIMEOUT : WLS_LINK_DOWN_TIMEOUT))) {
        link_auto_used = true;
        dbg_log("link down for %lu s: restarting the radio", (unsigned long)(sync_timer_elapsed32(link_since) / 1000));
        wireless_link_restart();
    }
}

/* Called when a report cannot be sent because the link is down.
 * The vendor code selected the device again on every report, which cancels a reconnect that is
 * under way: typing after a wake-up kept the keyboard disconnected. Leave the module alone
 * while it is looking for the host, and restart it if it isn't. */
static void wireless_request_reconnect(void) {
    if (*md_getp_state() == MD_STATE_PAIRING || md_link_is_reconnecting() || link_restarting || link_boot_check) {
        return;
    }

    // Give the module time to say what it is doing after the last change.
    if (sync_timer_elapsed32(link_since) < WLS_RECONNECT_INTERVAL) {
        return;
    }

    if (wireless_is_bt(wls_devs)) {
        dbg_log("typing without a link: restarting the radio");
        wireless_link_restart();
    } else {
        link_since = sync_timer_read32();
        md_devs_change(wls_devs, false);
    }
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
        wireless_request_reconnect();
        return;
    }

    if (report != NULL) {
        // From mods on: with KEYBOARD_SHARED_EP the struct starts with a report ID.
        memcpy(wls_report_kb, &report->mods, sizeof(wls_report_kb));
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

/* At boot, before the module is known to listen: only set up our side. The device is selected
 * with wireless_devs_change() a moment later, once, see wireless_link_restart(). */
void wireless_devs_init(uint8_t devs) {
    set_transport((devs != DEVS_USB) ? TRANSPORT_WLS : TRANSPORT_USB);
    wls_devs = devs;
    wireless_link_reset();
    *md_getp_state()     = MD_STATE_DISCONNECTED;
    *md_getp_indicator() = 0;
}

void wireless_devs_change(uint8_t old_devs, uint8_t new_devs, bool reset) {
    bool changed = (old_devs == DEVS_USB) ? (new_devs != DEVS_USB) : (new_devs == DEVS_USB);

    dbg_log("mode: %u -> %u%s", old_devs, new_devs, reset ? " (pairing)" : "");

    if (changed) {
        set_transport((new_devs != DEVS_USB) ? TRANSPORT_WLS : TRANSPORT_USB);
    }

    if ((wls_devs != new_devs) || reset) {
        wireless_link_reset();
        md_link_forget();
        *md_getp_state()     = MD_STATE_DISCONNECTED;
        *md_getp_indicator() = 0;
    }

    wls_devs = new_devs;
    last_matrix_activity_trigger();

    // Not again for the Bluetooth device in use: see wireless_link_restart().
    if (reset || (new_devs != radio_devs) || !wireless_is_bt(new_devs)) {
        radio_devs = new_devs;
        md_devs_change(new_devs, reset);
    }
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

    // QMK installs the USB host driver after keyboard_post_init_kb() has selected wireless.
    // Without this, keys went to USB after every reboot in a wireless mode.
    if (get_transport() == TRANSPORT_WLS) {
        wls_transport_enable(true);
    }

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

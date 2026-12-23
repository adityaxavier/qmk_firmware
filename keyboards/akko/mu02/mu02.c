// Copyright 2024 yangzheng20003 (@yangzheng20003)
// SPDX-License-Identifier: GPL-2.0-or-later

#include QMK_KEYBOARD_H
#ifdef BOOTMAGIC_ENABLE
#    include "bootmagic.h"
#endif
#include "wls/wls.h"
#include "rgb_record/rgb_record.h"
#include "dbg/dbg.h"

#ifdef WIRELESS_ENABLE
#    include "wireless.h"
#    include "usb_main.h"
#    include "lowpower.h"
#endif

typedef union {
    uint32_t raw;
    struct {
        uint8_t flag : 1;
        uint8_t devs : 3;
        uint8_t record_channel : 4;
        uint8_t record_last_mode;
        uint8_t last_btdevs : 3;
        uint8_t dir_flag : 1;
        uint8_t ctrl_app_flag : 1;
        uint8_t sleep_idx : 3; // index into mu02_sleep_minutes, 0 = firmware default
    };
} confinfo_t;
confinfo_t confinfo;

typedef struct {
    bool active;
    uint32_t timer;
    uint32_t interval;
    uint32_t times;
    uint8_t index;
    RGB rgb;
    void (*blink_cb)(uint8_t);
} hs_rgb_indicator_t;

enum layers {
    _BL = 0,
    _FL,
    _MBL,
    _MFL,
    _FBL,
};

hs_rgb_indicator_t hs_rgb_indicators[HS_RGB_INDICATOR_COUNT];
hs_rgb_indicator_t hs_rgb_bat[HS_RGB_BAT_COUNT];

void rgb_blink_dir(void);
void mu02_hang_guard_start(void);
static void mu02_show_recovery(void);
static uint32_t mu02_boot_reason;
static uint32_t mu02_reset_flags;
void hs_reset_settings(void);
void rgb_matrix_hs_indicator(void);
void rgb_matrix_hs_indicator_set(uint8_t index, RGB rgb, uint32_t interval, uint8_t times);
void rgb_matrix_hs_set_remain_time(uint8_t index, uint8_t remain_time);

#define keymap_is_mac_system() ((get_highest_layer(default_layer_state) == _MBL) || (get_highest_layer(default_layer_state) == _MFL))
#define keymap_is_base_layer() ((get_highest_layer(default_layer_state) == _BL) || (get_highest_layer(default_layer_state) == _FL))

uint32_t post_init_timer     = 0x00;
bool inqbat_flag             = false;
bool mac_status              = false;
bool charging_state          = false;
bool bat_full_flag           = false;
bool enable_bat_indicators   = true;
uint32_t bat_indicator_cnt   = true;
static uint32_t ee_clr_timer = 0;
static uint32_t rec_time;
bool test_white_light_flag = false;
bool no_record_fg;
bool lower_sleep = false;
uint8_t buff[]   = {14, 8, 2, 1, 1, 1, 1, 1, 1, 1, 0};

/* Idle minutes before the board sleeps on battery. Index 0 keeps the firmware default
 * (LPWR_TIMEOUT), 0xFF means never sleep on a timer. Exposed via VIA as "Sleep timeout". */
static const uint8_t mu02_sleep_minutes[8] = {0, 1, 3, 5, 15, 30, 60, 0xFF};

static void mu02_apply_sleep_timeout(void) {
#ifdef WIRELESS_ENABLE
    uint8_t minutes = mu02_sleep_minutes[confinfo.sleep_idx & 0x07];

    if (minutes == 0) {
        lpwr_set_timeout_value(LPWR_TIMEOUT);
    } else if (minutes == 0xFF) {
        lpwr_set_timeout_value(0);
    } else {
        lpwr_set_timeout_value((uint32_t)minutes * 60 * 1000);
    }
#endif
}

void eeconfig_confinfo_update(uint32_t raw) {

    eeconfig_update_kb(raw);
}

uint32_t eeconfig_confinfo_read(void) {

    return eeconfig_read_kb();
}

void eeconfig_confinfo_default(void) {

    confinfo.flag             = true;
    confinfo.record_channel   = 0;
    confinfo.record_last_mode = 0xff;
    confinfo.last_btdevs      = 1;
    confinfo.dir_flag         = 0;
    confinfo.ctrl_app_flag    = 0;
    confinfo.sleep_idx        = 0;
    // #ifdef WIRELESS_ENABLE
    //     confinfo.devs = DEVS_USB;
    // #endif

    eeconfig_init_user_datablock();
    eeconfig_confinfo_update(confinfo.raw);

#ifdef RGBLIGHT_ENABLE
    rgblight_mode(buff[0]);
#endif
}

void eeconfig_confinfo_init(void) {

    confinfo.raw = eeconfig_confinfo_read();
    if (!confinfo.raw) {
        eeconfig_confinfo_default();
    }
}

void keyboard_post_init_kb(void) {

#if defined(CONSOLE_ENABLE) && !defined(MU02_DEBUG_LOG)
    debug_enable = true;
#endif

    dbg_init(mu02_boot_reason, mu02_reset_flags);
    eeconfig_confinfo_init();
    mu02_apply_sleep_timeout();
    mu02_hang_guard_start();

#ifdef LED_POWER_EN_PIN
    gpio_set_pin_output(LED_POWER_EN_PIN);
    if (rgb_matrix_get_val() != 0) gpio_write_pin_high(LED_POWER_EN_PIN);

    gpio_set_pin_output(HS_LED_BOOSTING_PIN);
    gpio_write_pin_high(HS_LED_BOOSTING_PIN);

    gpio_set_pin_output(A9);
    gpio_write_pin_high(A9);
#endif

#ifdef MM_BT_DEF_PIN
    gpio_set_pin_input_high(MM_BT_DEF_PIN);
#endif

#ifdef MM_2G4_DEF_PIN
    gpio_set_pin_input_high(MM_2G4_DEF_PIN);
#endif

#ifdef USB_POWER_EN_PIN
    gpio_write_pin_low(USB_POWER_EN_PIN);
    gpio_set_pin_output(USB_POWER_EN_PIN);
#endif

#ifdef HS_BAT_CABLE_PIN
    gpio_set_pin_input(HS_BAT_CABLE_PIN);
#endif

#ifdef BAT_FULL_PIN
    gpio_set_pin_input_high(BAT_FULL_PIN);
#endif

    gpio_set_pin_input_high(SYSTEM_WIN_PIN);
    gpio_set_pin_input_high(SYSTEM_MAC_PIN);

#ifdef WIRELESS_ENABLE
    wireless_init();
#    if (!(defined(HS_BT_DEF_PIN) && defined(HS_2G4_DEF_PIN)))
    wireless_devs_init(confinfo.devs);
#    endif
    post_init_timer = timer_read32();
#endif

    keyboard_post_init_user();

    rgbrec_init(confinfo.record_channel);
}

#ifdef WIRELESS_ENABLE

void usb_power_connect(void) {

#    ifdef USB_POWER_EN_PIN
    gpio_write_pin_low(USB_POWER_EN_PIN);
#    endif
}

void usb_power_disconnect(void) {

#    ifdef USB_POWER_EN_PIN
    gpio_write_pin_high(USB_POWER_EN_PIN);
#    endif
}

void suspend_power_down_kb(void) {

#    ifdef LED_POWER_EN_PIN
    gpio_write_pin_low(LED_POWER_EN_PIN);
#    endif

    suspend_power_down_user();
}

void suspend_wakeup_init_kb(void) {

#    ifdef LED_POWER_EN_PIN
    if (rgb_matrix_get_val() != 0) gpio_write_pin_high(LED_POWER_EN_PIN);
#    endif

    // With USB kept on in wireless mode it also wakes up there: no reason to touch the radio.
    if (get_transport() == TRANSPORT_USB || !usb_stays_connected()) {
        wireless_devs_change(wireless_get_current_devs(), wireless_get_current_devs(), false);
    }
    suspend_wakeup_init_user();
    hs_rgb_blink_set_timer(timer_read32());
}

bool lpwr_is_allow_timeout_hook(void) {

    if (wireless_get_current_devs() == DEVS_USB) {
        return false;
    }

    return true;
}

void wireless_post_task(void) {

    // auto switching devs
    if (post_init_timer && timer_elapsed32(post_init_timer) >= 100) {

        md_send_devctrl(MD_SND_CMD_DEVCTRL_FW_VERSION);   // get the module fw version.
        md_send_devctrl(MD_SND_CMD_DEVCTRL_SLEEP_BT_EN);  // timeout 30min to sleep in bt mode, enable
        md_send_devctrl(MD_SND_CMD_DEVCTRL_SLEEP_2G4_EN); // timeout 30min to sleep in 2.4g mode, enable
        wireless_devs_change(!confinfo.devs, confinfo.devs, false);
        wireless_link_check_after_boot();
        mu02_show_recovery();
        post_init_timer = 0x00;
    }
#    if defined(HS_BT_DEF_PIN) && defined(HS_2G4_DEF_PIN)
    hs_mode_scan(false, confinfo.devs, confinfo.last_btdevs);
#    endif
}

uint32_t wls_process_long_press(uint32_t trigger_time, void *cb_arg) {
    uint16_t keycode = *((uint16_t *)cb_arg);

    switch (keycode) {
        case KC_BT1: {
            uint8_t mode = confinfo.devs;
            hs_modeio_detection(true, &mode, confinfo.last_btdevs);
            if ((mode == hs_bt) || (mode == hs_wireless) || (mode == hs_none)) {
                wireless_devs_change(wireless_get_current_devs(), DEVS_BT1, true);
            }

        } break;
        case KC_BT2: {
            uint8_t mode = confinfo.devs;
            hs_modeio_detection(true, &mode, confinfo.last_btdevs);
            if ((mode == hs_bt) || (mode == hs_wireless) || (mode == hs_none)) {
                wireless_devs_change(wireless_get_current_devs(), DEVS_BT2, true);
            }
        } break;
        case KC_BT3: {
            uint8_t mode = confinfo.devs;
            hs_modeio_detection(true, &mode, confinfo.last_btdevs);
            if ((mode == hs_bt) || (mode == hs_wireless) || (mode == hs_none)) {
                wireless_devs_change(wireless_get_current_devs(), DEVS_BT3, true);
            }
        } break;
        case KC_2G4: {
            uint8_t mode = confinfo.devs;
            hs_modeio_detection(true, &mode, confinfo.last_btdevs);
            if ((mode == hs_2g4) || (mode == hs_wireless) || (mode == hs_none)) {
                wireless_devs_change(wireless_get_current_devs(), DEVS_2G4, true);
            }
        } break;
        case EE_CLR: {

        } break;
        default:
            break;
    }

    return 0;
}

/* Fn+E/R/T for the slot already in use. One tap only blinks, which leaves a working link
 * alone. If the link is down, or on a second tap within 2 s, restart
 * the radio: the firmware can think it is connected when it isn't. */
static void mu02_reselect_bt(void) {
    static uint32_t last_tap = 0;
    uint8_t         devs     = wireless_get_current_devs();

    if (devs < DEVS_BT1 || devs > DEVS_BT5) {
        return;
    }
    if (*md_getp_state() != MD_STATE_CONNECTED || (last_tap && timer_elapsed32(last_tap) < 2000)) {
        last_tap = 0;
        wireless_link_restart();
    } else {
        last_tap = timer_read32();
        wireless_devs_change(devs, devs, false);
    }
}

bool process_record_wls(uint16_t keycode, keyrecord_t *record) {
    static uint16_t keycode_shadow                     = 0x00;
    static deferred_token wls_process_long_press_token = INVALID_DEFERRED_TOKEN;

    keycode_shadow = keycode;

#    ifndef WLS_KEYCODE_PAIR_TIME
#        define WLS_KEYCODE_PAIR_TIME 3000
#    endif

#    define WLS_KEYCODE_EXEC(wls_dev)                                                                                          \
        do {                                                                                                                   \
            if (record->event.pressed) {                                                                                       \
                if (wireless_get_current_devs() != wls_dev)                                                                    \
                    wireless_devs_change(wireless_get_current_devs(), wls_dev, false);                                         \
                else                                                                                                           \
                    mu02_reselect_bt();                                                                                        \
                if (wls_process_long_press_token == INVALID_DEFERRED_TOKEN) {                                                  \
                    wls_process_long_press_token = defer_exec(WLS_KEYCODE_PAIR_TIME, wls_process_long_press, &keycode_shadow); \
                }                                                                                                              \
            } else {                                                                                                           \
                cancel_deferred_exec(wls_process_long_press_token);                                                            \
                wls_process_long_press_token = INVALID_DEFERRED_TOKEN;                                                         \
            }                                                                                                                  \
        } while (false)

    switch (keycode) {
        case KC_BT1: {
            uint8_t mode = confinfo.devs;
            hs_modeio_detection(true, &mode, confinfo.last_btdevs);
            if ((mode == hs_bt) || (mode == hs_wireless) || (mode == hs_none)) {
                WLS_KEYCODE_EXEC(DEVS_BT1);
                hs_rgb_blink_set_timer(timer_read32());
            }

        } break;
        case KC_BT2: {
            uint8_t mode = confinfo.devs;
            hs_modeio_detection(true, &mode, confinfo.last_btdevs);
            if ((mode == hs_bt) || (mode == hs_wireless) || (mode == hs_none)) {
                WLS_KEYCODE_EXEC(DEVS_BT2);
                hs_rgb_blink_set_timer(timer_read32());
            }
        } break;
        case KC_BT3: {
            uint8_t mode = confinfo.devs;
            hs_modeio_detection(true, &mode, confinfo.last_btdevs);
            if ((mode == hs_bt) || (mode == hs_wireless) || (mode == hs_none)) {
                WLS_KEYCODE_EXEC(DEVS_BT3);
                hs_rgb_blink_set_timer(timer_read32());
            }
        } break;
        case KC_2G4: {
            uint8_t mode = confinfo.devs;
            hs_modeio_detection(true, &mode, confinfo.last_btdevs);
            if ((mode == hs_2g4) || (mode == hs_wireless) || (mode == hs_none)) {
                WLS_KEYCODE_EXEC(DEVS_2G4);
                hs_rgb_blink_set_timer(timer_read32());
            }
        } break;

        case KC_USB: {
            uint8_t mode = confinfo.devs;
            hs_modeio_detection(true, &mode, confinfo.last_btdevs);
            if ((mode == hs_2g4) || (mode == hs_wireless) || (mode == hs_none)) {
                WLS_KEYCODE_EXEC(DEVS_USB);
                hs_rgb_blink_set_timer(timer_read32());
            }
        } break;
        default:
            return true;
    }

    return false;
}
#endif

static bool process_record_rgbrec(uint16_t keycode, keyrecord_t *record) {

    if (test_white_light_flag && record->event.pressed) {
        test_white_light_flag = false;
        rgb_matrix_set_color_all(0x00, 0x00, 0x00);
    }

    if (*md_getp_state() == MD_STATE_CONNECTED) {
        hs_rgb_blink_set_timer(timer_read32());
    }

    switch (keycode) {
        case MO(_FL):
        case MO(_MFL): {
            if (!record->event.pressed && rgbrec_is_started()) {
                if (no_record_fg == true) {
                    no_record_fg = false;
                    rgbrec_register_record(keycode, record);
                }
                no_record_fg = true;
            }
            break;
        }
        case RP_END:
        case RP_P0:
        case RP_P1:
        case RP_P2:
        case RM_NEXT:
            break;
        default: {
            if (rgbrec_is_started()) {
                if (!IS_QK_MOMENTARY(keycode) && record->event.pressed) {
                    rgbrec_register_record(keycode, record);

                    return false;
                }
            }
        } break;
    }

    if (rgbrec_is_started() && (!(keycode == RP_P0 || keycode == RP_P1 || keycode == RP_P2 || keycode == RP_END || keycode == RM_NEXT || keycode == MO(_FL) || keycode == MO(_MFL)))) {

        return false;
    }

    return true;
}

#ifdef RGBLIGHT_ENABLE
void im_rgblight_increase(void) {
    HSV rgb;
    uint8_t moude;
    static uint8_t mode = 0;

    moude = rgblight_get_mode();
    if (moude == 1) {
        rgb = rgblight_get_hsv();
        if (rgb.h == 0 && rgb.s != 0)
            mode = 3;
        else
            mode = 9;
        switch (rgb.h) {
            case 40: {
                mode = 4;
            } break;
            case 80: {
                mode = 5;
            } break;
            case 120: {
                mode = 6;
            } break;
            case 160: {
                mode = 7;
            } break;
            case 200: {
                mode = 8;
            } break;
            default:
                break;
        }
    }

    mode++;
    if (mode == 11) mode = 0;
    if (mode == 10) {
        rgb = rgblight_get_hsv();
        rgblight_sethsv(0, 255, rgb.v);
        rgblight_disable();
    } else {
        rgblight_enable();
        rgblight_mode(buff[mode]);
    }

    rgb = rgblight_get_hsv();
    switch (mode) {
        case 3: {
            rgblight_sethsv(0, 255, rgb.v);
        } break;
        case 4: {
            rgblight_sethsv(40, 255, rgb.v);
        } break;
        case 5: {
            rgblight_sethsv(80, 255, rgb.v);
        } break;
        case 6: {
            rgblight_sethsv(120, 255, rgb.v);
        } break;
        case 7: {
            rgblight_sethsv(160, 255, rgb.v);
        } break;
        case 8: {
            rgblight_sethsv(200, 255, rgb.v);
        } break;
        case 9: {
            rgblight_sethsv(0, 0, rgb.v);
        } break;
        case 0: {
            rgblight_set_speed(255);
        } break;
        default: {
            rgblight_set_speed(200);
        } break;
    }
}

#endif

uint32_t hs_ct_time;
RGB rgb_test_open;
bool process_record_kb(uint16_t keycode, keyrecord_t *record) {

    if (process_record_rgbrec(keycode, record) != true) {
        return false;
    }

    if (process_record_user(keycode, record) != true) {
        return false;
    }

#ifdef WIRELESS_ENABLE
    if (process_record_wls(keycode, record) != true) {
        return false;
    }
#endif
#ifdef MU02_DEBUG_LOG
    /* Fn+D also has to work with a keymap that VIA stored under an earlier build: it only goes
     * back to the built-in one when the build date changes. D is transparent there. */
    if (record->event.pressed && keycode == KC_D && (layer_state_is(_FL) || layer_state_is(_MFL))) {
        keycode = KC_DBG;
    }
#endif
    switch (keycode) {
        case QK_BOOT: {
            if (record->event.pressed) {
                dprintf("into boot!!!\r\n");
                // The vendor code called eeconfig_disable() here, wiping every setting
                // (key remaps, lighting, sleep) whenever Fn+RShift+Esc was used.
                PWR->GPREG0 = 0; // a requested reset, not a recovery
                bootloader_jump();
            }
        } break;
#ifdef MU02_DEBUG_LOG
        case KC_DBG: {
            if (record->event.pressed) {
                bool on = dbg_toggle_output();
                // Two cyan flashes = on, one white flash = off.
                rgb_matrix_hs_indicator_set(0xFF, on ? (RGB){0x00, 0x50, 0x6E} : (RGB){0x40, 0x40, 0x40}, 250, on ? 2 : 1);
            }
            return false;
        }
#endif
        case NK_TOGG: {
            if (rgbrec_is_started()) {

                return false;
            }
            if (record->event.pressed) {
                rgb_matrix_hs_indicator_set(0xFF, (RGB){0x00, 0x6E, 0x00}, 250, 1);
            }
        } break;
        case RL_MOD: {
            if (rgbrec_is_started()) {

                return false;
            }
#ifdef RGBLIGHT_ENABLE
            if (record->event.pressed) {
                im_rgblight_increase();
            }
#endif

            return false;
        } break;
        case EE_CLR: {
            if (record->event.pressed) {
                ee_clr_timer = timer_read32();
            } else {
                ee_clr_timer = 0;
            }

            return false;
        } break;
        case RM_SPDU: {
            if (record->event.pressed) {
                if (rgb_matrix_get_speed() >= (RGB_MATRIX_SPD_STEP * 5)) {
                    rgb_blink_dir();
                }
            }
        } break;
        case RM_SPDD: {
            if (record->event.pressed) {
                if (rgb_matrix_get_speed() <= RGB_MATRIX_SPD_STEP * 2) {
                    if (rgb_matrix_get_speed() != RGB_MATRIX_SPD_STEP)
                        rgb_blink_dir();
                    rgb_matrix_set_speed(RGB_MATRIX_SPD_STEP);

                    return false;
                }
                rgb_blink_dir();
            }
        } break;
        case RM_VALU: {
            if (record->event.pressed) {
                rgb_matrix_enable();
                gpio_write_pin_high(LED_POWER_EN_PIN);
                if (rgb_matrix_get_val() != RGB_MATRIX_MAXIMUM_BRIGHTNESS) rgb_blink_dir();
            }
        } break;
        case RM_VALD: {
            if (record->event.pressed) {
                if (rgb_matrix_get_val() <= RGB_MATRIX_VAL_STEP) {
                    gpio_write_pin_low(LED_POWER_EN_PIN);
                    for (uint8_t i = 0; i < RGB_MATRIX_LED_COUNT; i++) {
                        rgb_matrix_set_color(i, 0, 0, 0);
                    }
                }
                if (rgb_matrix_get_val() != 0) rgb_blink_dir();
            }
        } break;
        case RM_SATU: {
            if (record->event.pressed) {
                uint8_t index;
                index = record_color_hsv(true);
                if ((index != 0xFF)) {
                    rgb_blink_dir();
                }
                return false;
            }
        } break;
        case RM_SATD: {
            if (record->event.pressed) {
                uint8_t index;
                index = record_color_hsv(false);
                if (index != 0xFF) {
                    rgb_blink_dir();
                }
                return false;
            }
        } break;
        case TO(_BL): {
            if (record->event.pressed) {
                rgb_matrix_hs_set_remain_time(HS_RGB_BLINK_INDEX_MAC, 0);
                rgb_matrix_hs_indicator_set(HS_RGB_BLINK_INDEX_WIN, (RGB){RGB_WHITE}, 250, 3);
                if (keymap_is_mac_system()) {
                    set_single_persistent_default_layer(_BL);
                    layer_move(0);
                }
            }

            return false;
        } break;
        case TO(_MBL): {
            if (record->event.pressed) {
                rgb_matrix_hs_set_remain_time(HS_RGB_BLINK_INDEX_WIN, 0);
                rgb_matrix_hs_indicator_set(HS_RGB_BLINK_INDEX_MAC, (RGB){RGB_WHITE}, 250, 3);
                if (!keymap_is_mac_system()) {
                    set_single_persistent_default_layer(_MBL);
                    layer_move(0);
                }
            }

            return false;
        } break;
        case RP_P0: {
            if (record->event.pressed) {
                confinfo.record_channel = 0;
                rgbrec_read_current_channel(confinfo.record_channel);
                rgbrec_end(confinfo.record_channel);
                eeconfig_confinfo_update(confinfo.raw);
                rgbrec_show(confinfo.record_channel);
                dprintf("confinfo.record_last_mode = %d\r\n", confinfo.record_last_mode);
            }

            return false;
        } break;
        case RP_P1: {
            if (record->event.pressed) {
                confinfo.record_channel = 1;
                rgbrec_read_current_channel(confinfo.record_channel);
                rgbrec_end(confinfo.record_channel);
                eeconfig_confinfo_update(confinfo.raw);
                rgbrec_show(confinfo.record_channel);
            }

            return false;
        } break;
        case RP_P2: {
            if (record->event.pressed) {
                confinfo.record_channel = 2;
                rgbrec_read_current_channel(confinfo.record_channel);
                rgbrec_end(confinfo.record_channel);
                eeconfig_confinfo_update(confinfo.raw);
                rgbrec_show(confinfo.record_channel);
            }

            return false;
        } break;
        case RP_END: {
            if (record->event.pressed) {
                if (rgb_matrix_get_mode() != RGB_MATRIX_CUSTOM_RGBR_PLAY) {

                    return false;
                }
                if (!rgbrec_is_started()) {
                    rgbrec_start(confinfo.record_channel);
                    no_record_fg = false;
                    rec_time     = timer_read32();
                    rgbrec_set_close_all(HSV_BLACK);
                } else {
                    rec_time = 0;
                    rgbrec_end(confinfo.record_channel);
                }
                dprintf("confinfo.record_last_mode = %d\r\n", confinfo.record_last_mode);
            }

            return false;
        } break;
        case RM_NEXT: {
            if (record->event.pressed) {
                rgb_blink_dir();
                if (rgb_matrix_get_mode() == RGB_MATRIX_CUSTOM_RGBR_PLAY) {
                    if (rgbrec_is_started()) {
                        rgbrec_read_current_channel(confinfo.record_channel);
                        rgbrec_end(confinfo.record_channel);
                        no_record_fg = false;
                    }
                    if (confinfo.record_last_mode != 0xFF)
                        rgb_matrix_mode(confinfo.record_last_mode);
                    else
                        rgb_matrix_mode(RGB_MATRIX_DEFAULT_MODE);
                    eeconfig_confinfo_update(confinfo.raw);
                    dprintf("confinfo.record_last_mode = %d\r\n", confinfo.record_last_mode);
                    return false;
                }
                record_rgbmatrix_increase(&(confinfo.record_last_mode));
                eeconfig_confinfo_update(confinfo.raw);
            }

            return false;
        } break;
        case RM_HUEU: {
            if (record->event.pressed) {
                record_color_hsv(true);
            }

            return false;
        } break;
        case KC_LCMD: {
            if (keymap_is_mac_system()) {
                if (keymap_config.no_gui && !rgbrec_is_started()) {
                    if (record->event.pressed) {
                        register_code16(KC_LCMD);
                    } else {
                        unregister_code16(KC_LCMD);
                    }
                }
            }

            return true;
        } break;
        case KC_RCMD: {
            if (keymap_is_mac_system()) {
                if (keymap_config.no_gui && !rgbrec_is_started()) {
                    if (record->event.pressed) {
                        register_code16(KC_RCMD);
                    } else {
                        unregister_code16(KC_RCMD);
                    }
                }
            }

            return true;
        } break;
        case HS_BATQ: {
            extern bool rk_bat_req_flag;
            rk_bat_req_flag = (confinfo.devs != DEVS_USB) && record->event.pressed;
            return false;
        } break;
        case HS_DIR: {
            if (record->event.pressed) {
                // Release everything first: a WASD/arrow key held across the swap would
                // otherwise be released as the other key and stay stuck (auto-repeat).
                clear_keyboard();
                confinfo.dir_flag = !confinfo.dir_flag;
                rgb_test_open     = hsv_to_rgb((HSV){.h = 0, .s = 0, .v = RGB_MATRIX_VAL_STEP * 5});
                rgb_matrix_hs_indicator_set(0xFF, (RGB){rgb_test_open.r, rgb_test_open.g, rgb_test_open.b}, 250, 1);
                eeconfig_confinfo_update(confinfo.raw);
            }
            return false;
        } break;

        case KC_A: {
            if (confinfo.dir_flag) {
                if (record->event.pressed) {
                    register_code16(KC_LEFT);
                } else {
                    unregister_code16(KC_LEFT);
                }
                return false;
            } else {
                return true;
            }
        } break;

        case KC_S: {
            if (confinfo.dir_flag) {
                if (record->event.pressed) {
                    register_code16(KC_DOWN);
                } else {
                    unregister_code16(KC_DOWN);
                }
                return false;
            } else {
                return true;
            }
        } break;

        case KC_D: {
            if (confinfo.dir_flag) {
                if (record->event.pressed) {
                    register_code16(KC_RGHT);
                } else {
                    unregister_code16(KC_RGHT);
                }
                return false;
            } else {
                return true;
            }
        } break;

        case KC_W: {
            if (confinfo.dir_flag) {
                if (record->event.pressed) {
                    register_code16(KC_UP);
                } else {
                    unregister_code16(KC_UP);
                }
                return false;
            } else {
                return true;
            }
        } break;

        case KC_LEFT: {
            if (confinfo.dir_flag) {
                if (record->event.pressed) {
                    register_code16(KC_A);
                } else {
                    unregister_code16(KC_A);
                }
                return false;
            } else {
                return true;
            }
        } break;

        case KC_DOWN: {
            if (confinfo.dir_flag) {
                if (record->event.pressed) {
                    register_code16(KC_S);
                } else {
                    unregister_code16(KC_S);
                }
                return false;
            } else {
                return true;
            }
        } break;

        case KC_RGHT: {
            if (confinfo.dir_flag) {
                if (record->event.pressed) {
                    register_code16(KC_D);
                } else {
                    unregister_code16(KC_D);
                }
                return false;
            } else {
                return true;
            }
        } break;

        case KC_UP: {
            if (confinfo.dir_flag) {
                if (record->event.pressed) {
                    register_code16(KC_W);
                } else {
                    unregister_code16(KC_W);
                }
                return false;
            } else {
                return true;
            }
        } break;
        case HS_CT_A: {
            if (record->event.pressed) {
                hs_ct_time = timer_read32();
            } else {
                hs_ct_time = 0;
            }
            return false;
        } break;
        case KC_RCTL: {
            if (confinfo.ctrl_app_flag) {
                if (record->event.pressed) {
                    register_code16(KC_APP);
                } else {
                    unregister_code16(KC_APP);
                }
                return false;
            } else {
                return true;
            }
        } break;
        case HS_SIRI: {
            if (record->event.pressed) {
                register_code(KC_LCMD);
                register_code(KC_SPC);
                wait_ms(20);
            } else {
                unregister_code(KC_SPC);
                unregister_code(KC_LCMD);
            }
            return false;
        } break;
        case KC_MCTL: {
            if (record->event.pressed) {
                register_code(KC_LCTL);
                register_code(KC_UP);

            } else {
                unregister_code(KC_LCTL);
                unregister_code(KC_UP);
            }
            return false;
        } break;
        default:
            break;
    }

    return true;
}

bool system_usb = true;
static void mu02_housekeeping(void) { // loop
    uint8_t hs_now_mode;
    static uint32_t hs_current_time;
    static uint8_t hs_last_mode = 0xFF;

    charging_state = gpio_read_pin(HS_BAT_CABLE_PIN);

    bat_full_flag = gpio_read_pin(BAT_FULL_PIN);

    if (charging_state && (bat_full_flag)) {
        hs_now_mode = MD_SND_CMD_DEVCTRL_CHARGING_DONE;
    } else if (charging_state) {
        hs_now_mode = MD_SND_CMD_DEVCTRL_CHARGING;
    } else {
        hs_now_mode = MD_SND_CMD_DEVCTRL_CHARGING_STOP;
    }

    /* The vendor code pushed two module commands every second, even while asleep. Each one
     * is answered over UART, which woke the MCU from STOP again and kept the radio busy.
     * Only talk to the module while awake: charge state on change (and every 5s as a
     * refresh), battery level every 5s in USB mode (wireless_task() polls it otherwise). */
    if (lpwr_get_state() == LPWR_NORMAL) {
        if ((hs_now_mode != hs_last_mode) || !hs_current_time || timer_elapsed32(hs_current_time) > 5000) {
            hs_current_time = timer_read32();
            hs_last_mode    = hs_now_mode;
            md_send_devctrl(hs_now_mode);
            if (get_transport() == TRANSPORT_USB) {
                md_send_devctrl(MD_SND_CMD_DEVCTRL_INQVOL);
            }
        }
    }

    /* The vendor code also forced the lights to full brightness while the cable was in and,
     * when it was pulled, wrote back the colour/brightness captured at boot to EEPROM. Any
     * lighting change made while plugged in (from the app or Fn keys) was lost on unplug.
     * Leave the user's lighting alone and only drive the LED boost pin. */
    gpio_write_pin(HS_LED_BOOSTING_PIN, charging_state ? 0 : 1);

    if (timer_elapsed32(hs_ct_time) > 3000 && hs_ct_time) {
        confinfo.ctrl_app_flag = !confinfo.ctrl_app_flag;
        rgb_test_open          = hsv_to_rgb((HSV){.h = 0, .s = 0, .v = RGB_MATRIX_VAL_STEP * 5});
        rgb_matrix_hs_indicator_set(0xFF, (RGB){rgb_test_open.r, rgb_test_open.g, rgb_test_open.b}, 250, 1);
        eeconfig_confinfo_update(confinfo.raw);
        hs_ct_time = 0;
    }

    if ((gpio_read_pin(SYSTEM_WIN_PIN) != 0) && (gpio_read_pin(SYSTEM_MAC_PIN) == 0)) { // mac system
        system_usb = true;
        if (!keymap_is_mac_system()) {
            set_single_persistent_default_layer(_MBL);
            layer_move(0);
        }
    } else if ((gpio_read_pin(SYSTEM_WIN_PIN) == 0) && (gpio_read_pin(SYSTEM_MAC_PIN) != 0)){ // win system
        system_usb = true;
        if (keymap_is_mac_system()) {
            set_single_persistent_default_layer(_BL);
            layer_move(0);
        }
    }
    else{
        if (system_usb){
            if (keymap_is_mac_system()) {
                set_single_persistent_default_layer(_BL);
                layer_move(0);
            }
            wireless_devs_change(wireless_get_current_devs(), DEVS_USB, false);
        }
        system_usb = false;
    }
}

/* Hang recovery, in two layers:
 * - A ChibiOS virtual timer resets the MCU when the main loop hasn't run for
 *   MU02_HANG_RESET_MS.
 * - The same timer feeds the hardware window watchdog, which resets the MCU about 20 ms
 *   after the system tick stops. That covers what the timer can't: interrupts left masked, or
 *   an interrupt handler that never returns. A user's board froze like that (lights stuck on
 *   one frame, no keys, BLE link up) and the timer alone didn't recover it.
 * The hardware watchdog is switched off right before STOP mode, see lpwr_stop_hook_pre(). */
#ifndef MU02_HANG_RESET_MS
#    define MU02_HANG_RESET_MS 5000
#endif
#define MU02_WWDG_FEED_MS 2
#define MU02_WWDG_RELOAD (WWDG_CR_WDGA | WWDG_CR_T) // longest period

/* Why the MCU was reset. The register survives a reset, not a power cycle. */
enum mu02_boot_reason {
    BOOT_POWER_UP = 0,
    BOOT_RUNNING  = 0x5AA0, // was running normally: the hardware watchdog fired
    BOOT_WAKE     = 0x5AA1,
    BOOT_HANG     = 0x5AA2,
    BOOT_FAULT    = 0x5AA3,
    BOOT_ASLEEP   = 0x5AA4, // something reset the MCU during sleep, before the wake-up code ran
};

static uint32_t mu02_boot_reason; // BOOT_POWER_UP until keyboard_pre_init_kb()
static uint32_t mu02_reset_flags; // what the hardware says caused the reset (RCC_RSTSTAT)

static void mu02_reset(uint32_t reason) {
    PWR->GPREG0 = reason;
    NVIC_SystemReset();
}

// A reset that was asked for (reboot or bootloader key, VIA) is not a recovery.
bool shutdown_kb(bool jump_to_bootloader) {
    PWR->GPREG0 = BOOT_POWER_UP;
    return shutdown_user(jump_to_bootloader);
}

void keyboard_pre_init_kb(void) {
    mu02_reset_flags = RCC->RSTSTAT;
    RCC->CLRRSTSTAT  = RCC_CLRRSTSTAT_CLR;
    RCC->CLRRSTSTAT  = 0;
    mu02_boot_reason = PWR->GPREG0;
    PWR->GPREG0      = BOOT_POWER_UP;
    if (mu02_boot_reason < BOOT_RUNNING || mu02_boot_reason > BOOT_ASLEEP) {
        mu02_boot_reason = BOOT_POWER_UP;
    }
    keyboard_pre_init_user();
}

/* Flash the board once after a recovery, so a freeze can be told apart from a normal wake. */
static void mu02_show_recovery(void) {
    switch (mu02_boot_reason) {
        case BOOT_RUNNING:
            // Not 0x6E: nkr_indicators_hook() starts that colour again each time it ends.
            rgb_matrix_hs_indicator_set(0xFF, (RGB){0x70, 0x00, 0x00}, 250, 3); // red
            break;
        case BOOT_HANG:
            rgb_matrix_hs_indicator_set(0xFF, (RGB){0x6E, 0x00, 0x6E}, 250, 3); // purple
            break;
        case BOOT_FAULT:
            rgb_matrix_hs_indicator_set(0xFF, (RGB){0x6E, 0x6E, 0x00}, 250, 3); // yellow
            break;
        default:
            break;
    }
}

#ifdef WIRELESS_ENABLE
void lpwr_wakeup_reset(void) {
    dbg_wake();
    mu02_reset(BOOT_WAKE);
}
#endif

#ifdef BOOTMAGIC_ENABLE
/* Esc can be the key that woke the board, or be held while a hung board recovers. Only treat
 * it as "enter the bootloader and clear settings" on a real power-up. */
bool bootmagic_should_reset(void) {
    bool power_up = (mu02_boot_reason == BOOT_POWER_UP) && !(mu02_reset_flags & RCC_RSTSTAT_SFTRSTF);

    return power_up && (matrix_get_row(BOOTMAGIC_ROW) & ((matrix_row_t)1 << BOOTMAGIC_COLUMN));
}
#endif

static virtual_timer_t mu02_hang_vt;
static volatile systime_t mu02_heartbeat;

static void mu02_hang_check(virtual_timer_t *vtp, void *p) {
    (void)vtp;
    (void)p;
    if (chVTTimeElapsedSinceX(mu02_heartbeat) > TIME_MS2I(MU02_HANG_RESET_MS)) {
        dbg_hang();
        mu02_reset(BOOT_HANG);
    }
    WWDG->CR = MU02_WWDG_RELOAD;
}

void mu02_hang_guard_start(void) {
    static bool initialised = false;
    if (!initialised) {
        chVTObjectInit(&mu02_hang_vt);
        initialised = true;
    }
    mu02_heartbeat = chVTGetSystemTimeX();
    PWR->GPREG0    = BOOT_RUNNING;
    chVTSetContinuous(&mu02_hang_vt, TIME_MS2I(MU02_WWDG_FEED_MS), mu02_hang_check, NULL);

    chSysLock();
    rccEnableAPB2(RCC_APB2ENR_WWDGEN);
    WWDG->CFR = WWDG_CFR_WDGTB | WWDG_CFR_W; // slowest clock, feeding allowed at any time
    WWDG->CR  = MU02_WWDG_RELOAD;
    dbg_wwdg_arm();
    chSysUnlock();
}

void mu02_hang_guard_stop(void) {
    chVTReset(&mu02_hang_vt);
    chSysLock();
    // Once enabled, only a peripheral reset really stops the watchdog.
    rccResetAPB2(RCC_APB2RSTR_WWDGRST);
    rccDisableAPB2(RCC_APB2ENR_WWDGEN);
    PWR->GPREG0 = BOOT_ASLEEP;
    chSysUnlock();
}

void mu02_fault_reset(void) {
    mu02_reset(BOOT_FAULT);
}

#ifndef MU02_DEBUG_LOG // has its own, which notes where it happened
void HardFault_Handler(void) {
    mu02_fault_reset();
}
#endif

#ifdef WIRELESS_ENABLE
/* In USB mode with the cable pulled, the USB stack suspends the board after 3s and the
 * lights go off (suspend_power_down). Switching to BT/2.4G with Fn keys or plugging back
 * in never ran suspend_wakeup_init(), so the lights stayed dark (and Fn+L could not turn
 * them on) until something else happened to resume them. Resume as soon as we have a
 * live link again. */
static void mu02_resume_lights(void) {
    if (!rgb_matrix_get_suspend_state()) {
        return;
    }
    if (get_transport() == TRANSPORT_USB) {
        if (USB_DRIVER.state != USB_ACTIVE) {
            return;
        }
    } else if (lpwr_get_state() != LPWR_NORMAL) {
        return;
    }
    suspend_wakeup_init();
}
#endif

#ifdef WIRELESS_ENABLE
/* USB sometimes fails to enumerate after a reboot or a switch from BT to USB (the U light
 * blinks forever). Nothing retried it: usb_transport_enable() only restarts USB on a mode
 * change, so the user had to toggle modes until it worked. While in USB mode with the cable
 * in, restart the USB connection until the host has configured us once, backing off so a
 * plain charger or a powered-off computer doesn't cause constant restarts. */
#    ifndef MU02_USB_RETRY_MIN_MS
#        define MU02_USB_RETRY_MIN_MS 4000
#    endif
#    ifndef MU02_USB_RETRY_MAX_MS
#        define MU02_USB_RETRY_MAX_MS 60000
#    endif

static void mu02_usb_retry(void) {
    static bool     waiting = false;
    static bool     linked  = false; // host configured us since the cable/mode last changed
    static uint32_t since   = 0;
    static uint32_t delay   = MU02_USB_RETRY_MIN_MS;

    if ((get_transport() != TRANSPORT_USB && !usb_stays_connected()) || !gpio_read_pin(HS_BAT_CABLE_PIN)) {
        waiting = false;
        linked  = false;
        return;
    }
    if (USB_DRIVER.state == USB_ACTIVE) {
        linked = true;
    }
    if (linked) { // connected, or suspended because the computer is asleep
        waiting = false;
        return;
    }
    if (!waiting) {
        waiting = true;
        since   = timer_read32();
        delay   = MU02_USB_RETRY_MIN_MS;
        return;
    }
    if (timer_elapsed32(since) < delay) {
        return;
    }

    extern bool last_suspend_state;
    last_suspend_state = true; // as in usb_transport_enable(): run the wake-up handler once configured
    usb_power_disconnect();
    wait_ms(20);
    usb_power_connect();
    restart_usb_driver(&USB_DRIVER);

    since = timer_read32();
    delay = MIN(delay * 2, MU02_USB_RETRY_MAX_MS);
}
#endif

void housekeeping_task_kb(void) {
    mu02_heartbeat = chVTGetSystemTimeX();
#ifdef WIRELESS_ENABLE
    wireless_task();
    mu02_usb_retry();
    mu02_resume_lights();
#endif
    mu02_housekeeping();
    dbg_task();
    housekeeping_task_user();
}

#ifdef RGB_MATRIX_ENABLE

#    ifdef WIRELESS_ENABLE
bool wls_rgb_indicator_reset        = false;
uint32_t wls_rgb_indicator_timer    = 0x00;
uint32_t wls_rgb_indicator_interval = 0;
uint32_t wls_rgb_indicator_times    = 0;
uint32_t wls_rgb_indicator_index    = 0;
RGB wls_rgb_indicator_rgb           = {0};

void rgb_matrix_wls_indicator_set(uint8_t index, RGB rgb, uint32_t interval, uint8_t times) {

    wls_rgb_indicator_timer = timer_read32();

    wls_rgb_indicator_index    = index;
    wls_rgb_indicator_interval = interval;
    wls_rgb_indicator_times    = times * 2;
    wls_rgb_indicator_rgb      = rgb;
}

void wireless_devs_change_kb(uint8_t old_devs, uint8_t new_devs, bool reset) {

    wls_rgb_indicator_reset = reset;

    if (confinfo.devs != wireless_get_current_devs()) {
        confinfo.devs = wireless_get_current_devs();
        if (confinfo.devs > 0 && confinfo.devs < 4) confinfo.last_btdevs = confinfo.devs;
        eeconfig_confinfo_update(confinfo.raw);
    }

    switch (new_devs) {
        case DEVS_USB: {
            if (reset) {
                rgb_matrix_wls_indicator_set(HS_RGB_BLINK_INDEX_USB, (RGB){HS_LBACK_COLOR_USB}, 200, 1);
            } else {
                rgb_matrix_wls_indicator_set(HS_RGB_BLINK_INDEX_USB, (RGB){HS_PAIR_COLOR_USB}, 500, 1);
            }
        } break;
        case DEVS_BT1: {
            if (reset) {
                rgb_matrix_wls_indicator_set(HS_RGB_BLINK_INDEX_BT1, (RGB){HS_LBACK_COLOR_BT1}, 200, 1);
            } else {
                rgb_matrix_wls_indicator_set(HS_RGB_BLINK_INDEX_BT1, (RGB){HS_PAIR_COLOR_BT1}, 500, 1);
            }
        } break;
        case DEVS_BT2: {
            if (reset) {
                rgb_matrix_wls_indicator_set(HS_RGB_BLINK_INDEX_BT2, (RGB){HS_LBACK_COLOR_BT2}, 200, 1);
            } else {
                rgb_matrix_wls_indicator_set(HS_RGB_BLINK_INDEX_BT2, (RGB){HS_PAIR_COLOR_BT2}, 500, 1);
            }
        } break;
        case DEVS_BT3: {
            if (reset) {
                rgb_matrix_wls_indicator_set(HS_RGB_BLINK_INDEX_BT3, (RGB){HS_LBACK_COLOR_BT3}, 200, 1);
            } else {
                rgb_matrix_wls_indicator_set(HS_RGB_BLINK_INDEX_BT3, (RGB){HS_PAIR_COLOR_BT3}, 500, 1);
            }
        } break;
        case DEVS_BT4: {
            if (reset) {
                rgb_matrix_wls_indicator_set(41, (RGB){RGB_BLUE}, 200, 1);
            } else {
                rgb_matrix_wls_indicator_set(41, (RGB){RGB_BLUE}, 500, 1);
            }
        } break;
        case DEVS_BT5: {
            if (reset) {
                rgb_matrix_wls_indicator_set(42, (RGB){RGB_BLUE}, 200, 1);
            } else {
                rgb_matrix_wls_indicator_set(42, (RGB){RGB_BLUE}, 500, 1);
            }
        } break;
        case DEVS_2G4: {
            if (reset) {
                rgb_matrix_wls_indicator_set(HS_RGB_BLINK_INDEX_2G4, (RGB){HS_LBACK_COLOR_2G4}, 200, 1);
            } else {
                rgb_matrix_wls_indicator_set(HS_RGB_BLINK_INDEX_2G4, (RGB){HS_LBACK_COLOR_2G4}, 500, 1);
            }
        } break;
        default:
            break;
    }
}

static bool mu02_link_up(void) {
    // In USB mode the link is the USB connection itself, whatever the radio module reports.
    if (wireless_get_current_devs() == DEVS_USB) {
        return USB_DRIVER.state == USB_ACTIVE;
    }
    return *md_getp_state() == MD_STATE_CONNECTED;
}

bool rgb_matrix_wls_indicator_cb(void) {

    if (!mu02_link_up()) {
        wireless_devs_change_kb(wireless_get_current_devs(), wireless_get_current_devs(), wls_rgb_indicator_reset);
        return true;
    }

    // refresh led
    led_wakeup();

    return false;
}

void rgb_matrix_wls_indicator(void) {

    if (wls_rgb_indicator_timer) {

        if (timer_elapsed32(wls_rgb_indicator_timer) >= wls_rgb_indicator_interval) {
            wls_rgb_indicator_timer = timer_read32();

            if (wls_rgb_indicator_times) {
                wls_rgb_indicator_times--;
            }

            if (wls_rgb_indicator_times <= 0) {
                wls_rgb_indicator_timer = 0x00;
                if (rgb_matrix_wls_indicator_cb() != true) {
                    return;
                }
            }
        }

        if (wls_rgb_indicator_times % 2) {
            rgb_matrix_set_color(wls_rgb_indicator_index, wls_rgb_indicator_rgb.r, wls_rgb_indicator_rgb.g, wls_rgb_indicator_rgb.b);
        } else {
            rgb_matrix_set_color(wls_rgb_indicator_index, 0x00, 0x00, 0x00);
        }
    }
}

void rgb_matrix_hs_bat_set(uint8_t index, RGB rgb, uint32_t interval, uint8_t times) {
    for (int i = 0; i < HS_RGB_BAT_COUNT; i++) {
        if (!hs_rgb_bat[i].active) {
            hs_rgb_bat[i].active   = true;
            hs_rgb_bat[i].timer    = timer_read32();
            hs_rgb_bat[i].interval = interval;
            hs_rgb_bat[i].times    = times * 2;
            hs_rgb_bat[i].index    = index;
            hs_rgb_bat[i].rgb      = rgb;
            break;
        }
    }
}

void rgb_matrix_hs_bat(void) {
    for (int i = 0; i < HS_RGB_BAT_COUNT; i++) {
        if (hs_rgb_bat[i].active) {
            if (timer_elapsed32(hs_rgb_bat[i].timer) >= hs_rgb_bat[i].interval) {
                hs_rgb_bat[i].timer = timer_read32();

                if (hs_rgb_bat[i].times) {
                    hs_rgb_bat[i].times--;
                }

                if (hs_rgb_bat[i].times <= 0) {
                    hs_rgb_bat[i].active = false;
                    hs_rgb_bat[i].timer  = 0x00;
                }
            }

            if (hs_rgb_bat[i].times % 2) {
                rgb_matrix_set_color(hs_rgb_bat[i].index, hs_rgb_bat[i].rgb.r, hs_rgb_bat[i].rgb.g, hs_rgb_bat[i].rgb.b);
            } else {
                rgb_matrix_set_color(hs_rgb_bat[i].index, 0x00, 0x00, 0x00);
            }
        }
    }
}

void bat_indicators(void) {
    static uint32_t battery_process_time = 0;

    if (charging_state && (bat_full_flag)) {
        rgb_matrix_set_color(HS_MATRIX_BLINK_INDEX_BAT, 0x00, 0x00, 0x00);
        battery_process_time = 0;
    } else if (charging_state) {

        battery_process_time = 0;
        rgb_matrix_set_color(HS_MATRIX_BLINK_INDEX_BAT, 0x00, 0xFF, 0x00);
    } else if (*md_getp_bat() <= BATTERY_CAPACITY_LOW) {

        rgb_matrix_hs_bat_set(HS_MATRIX_BLINK_INDEX_BAT, (RGB){0xFF, 0x00, 0x00}, 250, 1);

        /* Only shut down for an empty battery when the module has actually reported a level
         * and we are running wirelessly on battery. */
        if (md_bat_is_valid() && (*md_getp_bat() <= BATTERY_CAPACITY_STOP) && (wireless_get_current_devs() != DEVS_USB)) {
            if (!battery_process_time) {
                battery_process_time = timer_read32();
            }

            if (battery_process_time && timer_elapsed32(battery_process_time) > 60000) {
                battery_process_time = 0;
                lower_sleep          = true;
                lpwr_set_timeout_manual(true);
            }
        } else {
            battery_process_time = 0;
        }
    } else {
        rgb_matrix_set_color(HS_MATRIX_BLINK_INDEX_BAT, 0x00, 0x00, 0x00);
        battery_process_time = 0;
    }
}

#    endif

#endif

void rgb_blink_dir(void) {
    rgb_matrix_hs_indicator_set(0xFF, (RGB){0, 0, 0}, 250, 1);
}

bool hs_reset_settings_user(void) {

    rgb_matrix_hs_indicator_set(0xFF, (RGB){0x10, 0x10, 0x10}, 250, 3);

    return true;
}

void nkr_indicators_hook(uint8_t index) {

    if ((hs_rgb_indicators[index].rgb.r == 0x6E) && (hs_rgb_indicators[index].rgb.g == 0x00) && (hs_rgb_indicators[index].rgb.b == 0x00)) {

        rgb_matrix_hs_indicator_set(0xFF, (RGB){0x6E, 0x00, 0x00}, 250, 1);

    } else if ((hs_rgb_indicators[index].rgb.r == 0x00) && (hs_rgb_indicators[index].rgb.g == 0x6E) && (hs_rgb_indicators[index].rgb.b == 0x00)) {

        rgb_matrix_hs_indicator_set(0xFF, (RGB){0x00, 0x00, 0x6F}, 250, 1);
    }
}

void rgb_matrix_hs_indicator_set(uint8_t index, RGB rgb, uint32_t interval, uint8_t times) {

    for (int i = 0; i < HS_RGB_INDICATOR_COUNT; i++) {
        if (!hs_rgb_indicators[i].active) {
            hs_rgb_indicators[i].active   = true;
            hs_rgb_indicators[i].timer    = timer_read32();
            hs_rgb_indicators[i].interval = interval;
            hs_rgb_indicators[i].times    = times * 2;
            hs_rgb_indicators[i].index    = index;
            hs_rgb_indicators[i].rgb      = rgb;
            if (index != 0xFF)
                hs_rgb_indicators[i].blink_cb = NULL;
            else {
                hs_rgb_indicators[i].blink_cb = nkr_indicators_hook;
            }
            break;
        }
    }
}

void rgb_matrix_hs_set_remain_time(uint8_t index, uint8_t remain_time) {

    for (int i = 0; i < HS_RGB_INDICATOR_COUNT; i++) {
        if (hs_rgb_indicators[i].index == index) {
            hs_rgb_indicators[i].times  = 0;
            hs_rgb_indicators[i].active = false;
            break;
        }
    }
}

void rgb_matrix_hs_indicator(void) {

    for (int i = 0; i < HS_RGB_INDICATOR_COUNT; i++) {
        if (hs_rgb_indicators[i].active) {
            if (timer_elapsed32(hs_rgb_indicators[i].timer) >= hs_rgb_indicators[i].interval) {
                hs_rgb_indicators[i].timer = timer_read32();

                if (hs_rgb_indicators[i].times) {
                    hs_rgb_indicators[i].times--;
                }

                if (hs_rgb_indicators[i].times <= 0) {
                    hs_rgb_indicators[i].active = false;
                    hs_rgb_indicators[i].timer  = 0x00;
                    if (hs_rgb_indicators[i].blink_cb != NULL)
                        hs_rgb_indicators[i].blink_cb(i);
                    continue;
                }
            }

            if ((hs_rgb_indicators[i].times % 2)) {
                if (hs_rgb_indicators[i].index == 0xFF) {
                    rgb_matrix_set_color_all(hs_rgb_indicators[i].rgb.r, hs_rgb_indicators[i].rgb.g, hs_rgb_indicators[i].rgb.b);
                } else {
                    rgb_matrix_set_color(hs_rgb_indicators[i].index, hs_rgb_indicators[i].rgb.r, hs_rgb_indicators[i].rgb.g, hs_rgb_indicators[i].rgb.b);
                }
            } else {
                if (hs_rgb_indicators[i].index == 0xFF) {
                    rgb_matrix_set_color_all(0x00, 0x00, 0x00);
                } else {
                    rgb_matrix_set_color(hs_rgb_indicators[i].index, 0x00, 0x00, 0x00);
                }
            }
        }
    }
}

bool rgb_matrix_indicators_advanced_kb(uint8_t led_min, uint8_t led_max) {

    if (!rgb_matrix_indicators_advanced_user(led_min, led_max)) {
        return false;
    }

    if (test_white_light_flag) {
        RGB rgb_test_open = hsv_to_rgb((HSV){.h = 0, .s = 0, .v = RGB_MATRIX_VAL_STEP * 5});
        rgb_matrix_set_color_all(rgb_test_open.r, rgb_test_open.g, rgb_test_open.b);

        return false;
    }

    if (ee_clr_timer && timer_elapsed32(ee_clr_timer) > 3000) {
        hs_reset_settings();
        ee_clr_timer = 0;
    }

    if (host_keyboard_led_state().caps_lock)
        rgb_matrix_set_color(HS_RGB_INDEX_CAPS, 0x20, 0x20, 0x20);
    else
        rgb_matrix_set_color(HS_RGB_INDEX_CAPS, RGB_BLACK);
    if (!keymap_is_mac_system() && keymap_config.no_gui)
        rgb_matrix_set_color(HS_RGB_INDEX_WIN_LOCK, 0x20, 0x20, 0x20);
    else
        rgb_matrix_set_color(HS_RGB_INDEX_WIN_LOCK, RGB_BLACK);

#ifdef RGBLIGHT_ENABLE
    if (rgb_matrix_indicators_advanced_rgblight(led_min, led_max) != true) {

        return false;
    }
#endif

#ifdef WIRELESS_ENABLE
    rgb_matrix_wls_indicator();

    if (enable_bat_indicators && !inqbat_flag && !rgbrec_is_started()) {
        rgb_matrix_hs_bat();
        bat_indicators();
        bat_indicator_cnt = timer_read32();
    }

    if (!enable_bat_indicators) {
        if (timer_elapsed32(bat_indicator_cnt) > 2000) {
            enable_bat_indicators = true;
            bat_indicator_cnt     = timer_read32();
        }
    }

#endif

    rgb_matrix_hs_indicator();

    query();
    return true;
}

void hs_reset_settings(void) {
    enable_bat_indicators = false;
    eeconfig_init();
    eeconfig_update_rgb_matrix_default();

#ifdef RGBLIGHT_ENABLE
    extern void rgblight_init(void);
    is_rgblight_initialized = false;
    rgblight_init();
    eeconfig_update_rgblight_default();
    rgblight_enable();
#endif

    eeconfig_read_keymap(&keymap_config);

#if defined(NKRO_ENABLE) && defined(FORCE_NKRO)
    keymap_config.nkro = 0;
    eeconfig_update_keymap(&keymap_config);
#endif

    // #if defined(WIRELESS_ENABLE)
    //     wireless_devs_change(wireless_get_current_devs(), DEVS_USB, false);
    // #endif

    if (hs_reset_settings_user() != true) {

        return;
    }
    hs_rgb_blink_set_timer(timer_read32());
    keyboard_post_init_kb();
}

void lpwr_wakeup_hook(void) {
    hs_mode_scan(false, confinfo.devs, confinfo.last_btdevs);

    if (rgb_matrix_get_val() != 0)
        gpio_write_pin_high(LED_POWER_EN_PIN);
    else
        gpio_write_pin_low(LED_POWER_EN_PIN);

    gpio_write_pin_high(HS_LED_BOOSTING_PIN);
     gpio_write_pin_high(A9);
}

#ifdef VIA_ENABLE
#    include "via.h"

/* VIA custom channel 0 ("MU02"):
 *   value 1: sleep timeout index (r/w, 0-7, see mu02_sleep_minutes)
 *   value 2: battery percent (r)
 *   value 3: charge state (r, 0 = on battery, 1 = charging, 2 = full)
 *   value 4: connection (r, 0 = USB, 1-3 = Bluetooth 1-3, 6 = 2.4G)
 *   value 5: wireless link state (r, module state, 2 = connected)
 *   value 6: battery reading valid (r, 1 once the module has reported a level) */
enum mu02_via_value_id {
    id_mu02_sleep_timeout = 1,
    id_mu02_battery       = 2,
    id_mu02_charge_state  = 3,
    id_mu02_connection    = 4,
    id_mu02_link_state    = 5,
    id_mu02_battery_valid = 6,
};

void via_custom_value_command_kb(uint8_t *data, uint8_t length) {
    uint8_t *command_id = &(data[0]);
    uint8_t *channel_id = &(data[1]);
    uint8_t *value_id   = &(data[2]);
    uint8_t *value_data = &(data[3]);

    if (*channel_id != id_custom_channel) {
        *command_id = id_unhandled;
        return;
    }

    switch (*command_id) {
        case id_custom_set_value: {
            if (*value_id == id_mu02_sleep_timeout) {
                confinfo.sleep_idx = value_data[0] & 0x07;
                mu02_apply_sleep_timeout();
            } else {
                *command_id = id_unhandled;
            }
        } break;
        case id_custom_get_value: {
            switch (*value_id) {
                case id_mu02_sleep_timeout:
                    value_data[0] = confinfo.sleep_idx;
                    break;
#    ifdef WIRELESS_ENABLE
                case id_mu02_battery:
                    value_data[0] = *md_getp_bat();
                    break;
                case id_mu02_charge_state:
                    value_data[0] = charging_state ? (bat_full_flag ? 2 : 1) : 0;
                    break;
                case id_mu02_connection:
                    value_data[0] = wireless_get_current_devs();
                    break;
                case id_mu02_link_state:
                    value_data[0] = *md_getp_state();
                    break;
                case id_mu02_battery_valid:
                    value_data[0] = md_bat_is_valid() ? 1 : 0;
                    break;
#    endif
                default:
                    *command_id = id_unhandled;
                    break;
            }
        } break;
        case id_custom_save: {
            eeconfig_confinfo_update(confinfo.raw);
        } break;
        default:
            *command_id = id_unhandled;
            break;
    }
}
#endif

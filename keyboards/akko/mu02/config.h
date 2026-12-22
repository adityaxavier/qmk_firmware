// Copyright 2024 yangzheng20003 (@yangzheng20003)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#define USB_POWER_EN_PIN                    B1 // USB ENABLE pin
#define LED_POWER_EN_PIN                    A5 // LED ENABLE pin
#define HS_BAT_CABLE_PIN                    A7 // USB insertion detection pin
#define HS_LED_BOOSTING_PIN                 D2 // LED BOOSTING

#define BAT_FULL_PIN                        A15
#define BAT_FULL_STATE                      1

#define HS_RGB_INDICATOR_COUNT              99
#define HS_RGB_BAT_COUNT                    1

#define MD_BT1_NAME                         "Akko Mu02-1"
#define MD_BT2_NAME                         "Akko Mu02-2"
#define MD_BT3_NAME                         "Akko Mu02-3"
#define MD_DONGLE_PRODUCT                   "Akko 2.4G VIA KB"

/* Device Connection RGB Indicator Light Index And Color */
#define HS_RGB_BLINK_INDEX_BT1              49
#define HS_RGB_BLINK_INDEX_BT2              48
#define HS_RGB_BLINK_INDEX_BT3              47
#define HS_RGB_BLINK_INDEX_2G4              46
#define HS_RGB_BLINK_INDEX_USB              45

#define HS_LBACK_COLOR_BT1                  RGB_BLUE
#define HS_LBACK_COLOR_BT2                  RGB_BLUE
#define HS_LBACK_COLOR_BT3                  RGB_BLUE
#define HS_LBACK_COLOR_2G4                  RGB_GREEN
#define HS_LBACK_COLOR_USB                  RGB_WHITE

#define HS_PAIR_COLOR_BT1                   RGB_BLUE
#define HS_PAIR_COLOR_BT2                   RGB_BLUE
#define HS_PAIR_COLOR_BT3                   RGB_BLUE
#define HS_PAIR_COLOR_2G4                   RGB_GREEN
#define HS_PAIR_COLOR_USB                   RGB_WHITE

/* Battery */
#define BATTERY_CAPACITY_LOW                15
#define BATTERY_CAPACITY_STOP               0
#define RGB_MATRIX_BAT_INDEX_MAP            {27, 28, 29, 30, 31, 32, 33, 34, 35, 36}

/* Status Indicator Lamp */
#define HS_MATRIX_BLINK_INDEX_BAT           0
#define HS_RGB_INDEX_CAPS                   53
#define HS_RGB_INDEX_WIN_LOCK               82

#define HS_RGB_BLINK_INDEX_WIN              53
#define HS_RGB_BLINK_INDEX_MAC              54

#define SYSTEM_WIN_PIN                      C15
#define SYSTEM_MAC_PIN                      C14

/* UART to the wireless (BT / 2.4G) module */
#define UART_DRIVER                         SD3
#define UART_TX_PIN                         C10
#define UART_TX_PAL_MODE                    7
#define UART_RX_PIN                         C11
#define UART_RX_PAL_MODE                    7

/* Encoder */
#define ENCODER_MAP_KEY_DELAY               1
#define ENCODER_WAKE_PIN                    B6 // turning the knob wakes the board from sleep

/* Sleep (wireless only). Default idle time before the board sleeps, used until the user
 * picks another value with the VIA "Sleep timeout" setting. The vendor default was 5 min. */
#define LPWR_TIMEOUT                        (10 * 60 * 1000)

/* Wake up by resetting the MCU instead of restoring clocks and peripherals by hand, and only
 * for a key, the knob or the cable. Same as the Bridge75 (same MCU and radio protocol). The
 * radio's messages woke the board over and over during long sleeps, and each hand-made
 * restore was a chance to lock up. */
#define LPWR_WAKEUP_RESET
#define LPWR_UART_WAKEUP_DISABLE

/* SPI */
#define SPI_DRIVER                          SPIDQ
#define SPI_SCK_PIN                         B3
#define SPI_MOSI_PIN                        B5
#define SPI_MISO_PIN                        B4

/* Flash */
#define EXTERNAL_FLASH_SPI_SLAVE_SELECT_PIN C12
#define WEAR_LEVELING_LOGICAL_SIZE          (WEAR_LEVELING_BACKING_SIZE / 2)

/* RGB Matrix */
#define RGB_MATRIX_FRAMEBUFFER_EFFECTS
#define RGB_MATRIX_KEYPRESSES

/* WS2812 */
#define WS2812_SPI_DRIVER  SPIDM2
#define WS2812_SPI_DIVISOR 32

/* rgb_record */
#define ENABLE_RGB_MATRIX_RGBR_PLAY
#define RGBREC_CHANNEL_NUM         4
#define EECONFIG_CONFINFO_USE_SIZE (4 + 16)
#define EECONFIG_RGBREC_USE_SIZE   (RGBREC_CHANNEL_NUM * MATRIX_ROWS * MATRIX_COLS * 2)
/* RGB record data and per-effect colour index live in the user datablock (eeconfig_kb holds confinfo):
 *   [0, EECONFIG_RGBREC_USE_SIZE)                   recorded per-key colours
 *   [EECONFIG_RGBREC_USE_SIZE + 4, +16)             colour index for each quick effect */
#define EECONFIG_USER_DATA_SIZE     (EECONFIG_RGBREC_USE_SIZE + EECONFIG_CONFINFO_USE_SIZE)
#define RGBREC_EECONFIG_OFFSET     0
#define CONFINFO_EECONFIG_OFFSET   (EECONFIG_RGBREC_USE_SIZE)

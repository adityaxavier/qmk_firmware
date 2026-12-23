// Copyright 2026 adityaxavier (@adityaxavier)
// SPDX-License-Identifier: GPL-2.0-or-later

/* Debug log over USB (HID console), built only with MU02_DEBUG_LOG (the "debug" keymap).
 * It is always recorded, but only sent over USB while switched on with KC_DBG (default off).
 * The log lives in RAM that survives an MCU reset, so what happened right before a freeze
 * can still be read after the watchdog recovered the board. Key presses are only counted;
 * which key was pressed is never logged. */

#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef MU02_DEBUG_LOG
void dbg_init(uint32_t boot_reason, uint32_t reset_flags);
void dbg_task(void);
bool dbg_toggle_output(void); // returns whether the log is now sent over USB
void dbg_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void dbg_radio_tx(const uint8_t *data, uint32_t len);
void dbg_radio_tx_result(const uint8_t *data, bool acked, uint32_t tries);
void dbg_radio_rx(const uint8_t *data, uint32_t len, bool checksum_ok);
void dbg_radio_rx_junk(uint8_t byte);
void dbg_wake(void);
void dbg_hang(void);
void dbg_wwdg_arm(void);
#else
static inline void dbg_init(uint32_t boot_reason, uint32_t reset_flags) {}
static inline void dbg_task(void) {}
static inline void dbg_radio_tx(const uint8_t *data, uint32_t len) {}
static inline void dbg_radio_tx_result(const uint8_t *data, bool acked, uint32_t tries) {}
static inline void dbg_radio_rx(const uint8_t *data, uint32_t len, bool checksum_ok) {}
static inline void dbg_radio_rx_junk(uint8_t byte) {}
static inline void dbg_wake(void) {}
static inline void dbg_hang(void) {}
static inline void dbg_wwdg_arm(void) {}
#    define dbg_log(...) ((void)0)
#endif

// Copyright 2026 adityaxavier (@adityaxavier)
// SPDX-License-Identifier: GPL-2.0-or-later

#include <stdarg.h>
#include <string.h>
#include <ch.h>
#include <hal.h>

#include "quantum.h"
#include "printf/printf.h"
#include "usb_main.h"
#include "usb_endpoints.h"
#include "wireless.h"
#include "smsg.h"
#include "transport.h"
#include "uart_isr.h"
#include "dbg.h"
#include "dbg_irq.h"

#define DBG_MAGIC 0x4D553035 // change with the layout below
#define DBG_SIZE 4096        // power of two
#define DBG_REPLAY 2048      // resent after a freeze, in case the Mac missed it
#define DBG_BACKTRACE 10
#define DBG_ALIVE_MS 10000
#define DBG_ALIVE_UNREAD_MS (10 * 60 * 1000) // don't push older lines out of the log
#define DBG_USB_SETTLE_MS 3000

extern usb_endpoint_in_t usb_endpoints_in[USB_ENDPOINT_IN_COUNT];

typedef struct {
    uint32_t valid;
    uint32_t pc, lr, xpsr;
    uint32_t in_interrupt; // number of the interrupt that was running, 0 = none
    uint32_t basepri;
    uint32_t cfsr, bfar;
    uint32_t main_trace[DBG_BACKTRACE]; // code addresses found on the main loop's stack
} dbg_crash_t;

// .ram0 is neither loaded nor cleared at startup.
static struct {
    uint32_t    magic;
    uint32_t    boots;
    uint32_t    head; // total bytes written
    uint32_t    sent; // total bytes sent to USB
    uint32_t    output; // send the log over USB, and keep USB on in the wireless modes for that
    uint32_t    wake_lines;
    uint32_t    wake_irqs[2];
    uint32_t    alive_ms; // last time the main loop ran
    uint32_t    capture_test; // see test_capture()
    dbg_crash_t crash;
    char        buf[DBG_SIZE];
} dbg __attribute__((section(".ram0.dbg")));

volatile dbg_irq_t        dbg_irq __attribute__((section(".ram0.dbg_irq")));
static volatile dbg_irq_t dbg_irq_before __attribute__((section(".ram0.dbg_irq"))); // the reset

// Called by the startup code, before the first interrupt can overwrite the trail.
void __late_init(void) {
    dbg_irq_before.entered = dbg_irq.entered;
    dbg_irq_before.left    = dbg_irq.left;
    dbg_irq_before.depth   = dbg_irq.depth;
    dbg_irq_before.pc      = dbg_irq.pc;
    dbg_irq_before.lr      = dbg_irq.lr;
    dbg_irq.depth          = 0;
}

static struct {
    uint32_t keys_sent, keys_lost, rx_frames, rx_junk, max_loop_ms;
} count;

static void dbg_write(const char *s, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) {
        dbg.buf[dbg.head++ % DBG_SIZE] = s[i];
    }
    if (dbg.head - dbg.sent > DBG_SIZE) {
        dbg.sent = dbg.head - DBG_SIZE; // nobody is reading: drop the oldest
    }
}

void dbg_log(const char *fmt, ...) {
    char     line[224];
    uint32_t now = timer_read32();
    int      n   = snprintf(line, sizeof(line), "[%lu %lu.%03lu] ", (unsigned long)dbg.boots, (unsigned long)(now / 1000), (unsigned long)(now % 1000));
    va_list  args;

    va_start(args, fmt);
    n += vsnprintf(line + n, sizeof(line) - n, fmt, args);
    va_end(args);
    if (n > (int)sizeof(line) - 2) {
        n = sizeof(line) - 2;
    }
    line[n++] = '\n';
    dbg_write(line, n);
}

// Everything else QMK prints goes to the same log.
static int8_t dbg_putc(uint8_t c) {
    dbg_write((const char *)&c, 1);
    return 0;
}

/* The switch lives in the same RAM as the log: it survives sleep and freezes, and is off again
 * once the battery has been disconnected. */
bool usb_stays_connected(void) {
    return dbg.magic == DBG_MAGIC && dbg.output;
}

bool dbg_toggle_output(void) {
    extern bool last_suspend_state;

    dbg.output = !dbg.output;
    dbg_log("log over USB: %s", dbg.output ? "on" : "off");
    if (get_transport() != TRANSPORT_USB) {
        if (dbg.output) {
            last_suspend_state = true; // as in usb_transport_enable()
            usb_power_connect();
            restart_usb_driver(&USB_DRIVER);
        } else {
            usbStop(&USB_DRIVER);
            usbDisconnectBus(&USB_DRIVER);
            usb_power_disconnect();
        }
    }
    return dbg.output;
}

/* ---- Where was it stuck? ---- */

static bool is_code(uint32_t v) {
    return (v & 1) && v >= 0x08000100 && v < 0x08018000;
}

static void capture_main_stack(void) {
    extern uint32_t __process_stack_base__, __process_stack_end__;
    const uint32_t *end = &__process_stack_end__;
    const uint32_t *sp;
    uint32_t        found = 0;

    // The main loop either runs right now (its stack pointer is PSP) or waits for something.
    if (chThdGetSelfX() == &ch0.mainthread) {
        sp                    = (const uint32_t *)__get_PSP();
        dbg.crash.main_trace[found++] = sp[6]; // interrupted PC
    } else {
        sp = (const uint32_t *)ch0.mainthread.ctx.sp;
    }
    if (sp < &__process_stack_base__ || sp >= end) {
        return;
    }
    for (; sp < end && found < DBG_BACKTRACE; sp++) {
        if (is_code(*sp)) {
            dbg.crash.main_trace[found++] = *sp;
        }
    }
}

static void capture(const uint32_t *frame) {
    memset(&dbg.crash, 0, sizeof(dbg.crash));
    dbg.crash.in_interrupt = __get_IPSR();
    if (frame) {
        dbg.crash.lr           = frame[5];
        dbg.crash.pc           = frame[6];
        dbg.crash.xpsr         = frame[7];
        dbg.crash.in_interrupt = frame[7] & 0x1FF;
    }
    dbg.crash.basepri = __get_BASEPRI();
    dbg.crash.cfsr    = SCB->CFSR;
    dbg.crash.bfar    = SCB->BFAR;
    capture_main_stack();
    dbg.crash.valid = DBG_MAGIC;
}

void dbg_hang(void) {
    capture(NULL);
}

/* The window watchdog raises its interrupt one step (about 0.3 ms) before it resets the MCU.
 * At priority 0 it gets through ChibiOS' locks, so it can note what was running. */
__attribute__((used)) static void dbg_wwdg_c(const uint32_t *frame) {
    capture(frame);
    while (1) { // the reset is on its way
    }
}

__attribute__((used)) static void dbg_fault_c(const uint32_t *frame) {
    extern void mu02_fault_reset(void);
    capture(frame);
    mu02_fault_reset();
}

#define FRAME_HANDLER(name, target) \
    __attribute__((naked)) void name(void) { __asm volatile("tst lr, #4\n ite eq\n mrseq r0, msp\n mrsne r0, psp\n b " #target "\n"); }

FRAME_HANDLER(Vector40, dbg_wwdg_c) // IRQ 0, WWDG
FRAME_HANDLER(HardFault_Handler, dbg_fault_c)
FRAME_HANDLER(NMI_Handler, dbg_fault_c)

// Reached by a call from the default handlers, so there is no stack frame to look at.
void _unhandled_exception(void) {
    dbg_fault_c(NULL);
}

/* Bytes of a stack that were never used. The startup code fills both with this pattern. */
static uint32_t stack_free(const uint32_t *base, const uint32_t *end) {
    const uint32_t *p = base;
    while (p < end && *p == 0x55555555) {
        p++;
    }
    return (uint32_t)(p - base) * sizeof(uint32_t);
}

void dbg_wwdg_arm(void) {
    WWDG->SR = 0;
    WWDG->CFR |= WWDG_CFR_EWI;
    NVIC_SetPriority(WWDG_IRQn, 0);
    NVIC_ClearPendingIRQ(WWDG_IRQn);
    NVIC_EnableIRQ(WWDG_IRQn);
}

void dbg_wake(void) {
    dbg.wake_lines   = EXTI->PR;
    dbg.wake_irqs[0] = NVIC->ISPR[0];
    dbg.wake_irqs[1] = NVIC->ISPR[1];
}

/* ---- Radio ---- */

static const char *radio_command(uint8_t c) {
    switch (c) {
        case MD_SND_CMD_DEVCTRL_USB: return "select USB (radio off)";
        case MD_SND_CMD_DEVCTRL_2G4: return "select 2.4G";
        case MD_SND_CMD_DEVCTRL_BT1: return "select BT1";
        case MD_SND_CMD_DEVCTRL_BT2: return "select BT2";
        case MD_SND_CMD_DEVCTRL_BT3: return "select BT3";
        case MD_SND_CMD_DEVCTRL_PAIR: return "pair";
        case MD_SND_CMD_DEVCTRL_CLEAN: return "forget pairing";
        case MD_SND_CMD_DEVCTRL_INQVOL: return "ask battery";
        case MD_SND_CMD_DEVCTRL_SLEEP_BT_EN: return "auto-sleep BT on";
        case MD_SND_CMD_DEVCTRL_SLEEP_2G4_EN: return "auto-sleep 2.4G on";
        case MD_SND_CMD_DEVCTRL_CHARGING: return "charging";
        case MD_SND_CMD_DEVCTRL_CHARGING_STOP: return "not charging";
        case MD_SND_CMD_DEVCTRL_CHARGING_DONE: return "charged";
        case MD_SND_CMD_DEVCTRL_FW_VERSION: return "ask version";
        default: return "?";
    }
}

static const char *radio_status(uint8_t c) {
    switch (c) {
        case MD_REV_CMD_DEVCTRL_BAT_LOW: return "battery low";
        case MD_REV_CMD_DEVCTRL_BAT_PWROFF: return "battery first reading/off";
        case MD_REV_CMD_DEVCTRL_BAT_NORMAL: return "battery normal";
        case MD_REV_CMD_DEVCTRL_PAIRING: return "PAIRING";
        case MD_REV_CMD_DEVCTRL_CONNECTED: return "CONNECTED";
        case MD_REV_CMD_DEVCTRL_DISCONNECTED: return "DISCONNECTED";
        case MD_REV_CMD_DEVCTRL_DONE: return "switching/done";
        case MD_REV_CMD_DEVCTRL_RECONNECT: return "reconnecting/no link";
        case MD_REV_CMD_DEVCTRL_REJECT: return "REJECTED";
        case MD_REV_CMD_DEVCTRL_UNPAIRED: return "unpaired";
        case MD_REV_CMD_DEVCTRL_MD_WAKEUP: return "radio woke up";
        case MD_REV_CMD_DEVCTRL_CLS_UART: return "radio closes UART";
        default: return "?";
    }
}

static bool is_report(uint8_t cmd) {
    return cmd >= MD_SND_CMD_SEND_KB && cmd <= MD_SND_CMD_SEND_MOUSE && cmd != MD_SND_CMD_DEVCTRL;
}

// Polled every few seconds: only worth a line when they fail.
static bool is_routine(const uint8_t *data) {
    static uint8_t last_charge = 0;

    if (data[0] != MD_SND_CMD_DEVCTRL) {
        return false;
    }
    if (data[1] >= MD_SND_CMD_DEVCTRL_CHARGING && data[1] <= MD_SND_CMD_DEVCTRL_CHARGING_DONE) {
        bool same   = (data[1] == last_charge);
        last_charge = data[1];
        return same;
    }
    return data[1] == MD_SND_CMD_DEVCTRL_INQVOL;
}

void dbg_radio_tx(const uint8_t *data, uint32_t len) {
    if (is_report(data[0])) {
        count.keys_sent++;
    } else if (data[0] == MD_SND_CMD_DEVCTRL) {
        if (!is_routine(data)) {
            dbg_log("to radio: %02X %02X %s", data[0], data[1], radio_command(data[1]));
        }
    } else {
        dbg_log("to radio: %02X (%lu bytes)", data[0], (unsigned long)len);
    }
}

void dbg_radio_tx_result(const uint8_t *data, bool acked, uint32_t tries) {
    // Never print the payload: it can hold key presses.
    if (acked) {
        if (tries > 2) {
            dbg_log("radio took %02X only after %lu tries", data[0], (unsigned long)tries);
        }
        return;
    }
    if (is_report(data[0])) {
        count.keys_lost++;
    }
    dbg_log("radio NEVER ANSWERED %02X %s (%lu tries)", data[0], data[0] == MD_SND_CMD_DEVCTRL ? radio_command(data[1]) : "", (unsigned long)tries);
}

void dbg_radio_rx(const uint8_t *data, uint32_t len, bool checksum_ok) {
    static uint8_t last_battery = 0xFF, last_level = 0xFF;

    count.rx_frames++;
    if (!checksum_ok) {
        dbg_log("from radio: BAD CHECKSUM %02X %02X %02X (%lu bytes)", data[0], data[1], data[2], (unsigned long)len);
        return;
    }
    switch (data[0]) {
        case MD_REV_CMD_DEVCTRL:
            // Comes with every battery reading.
            if (data[1] >= MD_REV_CMD_DEVCTRL_BAT_LOW && data[1] <= MD_REV_CMD_DEVCTRL_BAT_NORMAL) {
                if (data[1] == last_level) {
                    break;
                }
                last_level = data[1];
            }
            dbg_log("from radio: %02X %02X %s", data[0], data[1], radio_status(data[1]));
            break;
        case MD_REV_CMD_BATVOL:
            if (data[1] != last_battery) {
                last_battery = data[1];
                dbg_log("from radio: battery %u%%", data[1]);
            }
            break;
        case MD_REV_CMD_MD_FW_VERSION:
            dbg_log("from radio: firmware version %u", data[1]);
            break;
        case MD_REV_CMD_HOST_STATE:
            dbg_log("from radio: computer %s", data[1] ? "awake" : "suspended");
            break;
        case MD_REV_CMD_INDICATOR:
            dbg_log("from radio: caps/num lights %02X", data[1]);
            break;
        default:
            dbg_log("from radio: %02X (%lu bytes)", data[0], (unsigned long)len);
            break;
    }
}

void dbg_radio_rx_junk(uint8_t byte) {
    static uint32_t last = 0;

    count.rx_junk++;
    if (!last || timer_elapsed32(last) > 1000) {
        last = timer_read32();
        dbg_log("from radio: unexpected byte %02X (%lu so far)", byte, (unsigned long)count.rx_junk);
    }
}

/* ---- Setup and main loop ---- */

enum { TEST_NEVER = 0, TEST_RUNNING, TEST_PASSED, TEST_FAILED };

/* Once per power-up: let the watchdog expire on purpose, to know whether its interrupt gets to
 * note the location on this chip. Without that, "no location" says nothing. Takes 22 ms. */
static void test_capture(void) {
    dbg.capture_test = TEST_RUNNING;
    chSysLock();
    rccEnableAPB2(RCC_APB2ENR_WWDGEN);
    WWDG->CFR = WWDG_CFR_WDGTB | WWDG_CFR_W;
    WWDG->CR  = WWDG_CR_WDGA | WWDG_CR_T;
    dbg_wwdg_arm();
    for (volatile uint32_t i = 0; i < 4000000; i++) { // about half a second, in case there is no reset
    }
    dbg.capture_test = TEST_FAILED;
    chSysUnlock();
}

static void log_trail(uint32_t alive_ms) {
    volatile dbg_irq_t *irq = &dbg_irq_before;

    dbg_log("last seen at %lu.%03lu s: thread pc=%08lx lr=%08lx", (unsigned long)(alive_ms / 1000), (unsigned long)(alive_ms % 1000), (unsigned long)irq->pc, (unsigned long)irq->lr);
    dbg_log("last interrupt in=%ld out=%ld, still running: %ld (-1 = tick, 0 = watchdog, 32 = radio)", (long)irq->entered - 16, (long)irq->left - 16, (long)irq->depth);
}

static void log_crash(void) {
    dbg_crash_t *c = &dbg.crash;

    dbg_log("stuck at pc=%08lx lr=%08lx irq=%ld lock=%02lx", (unsigned long)c->pc, (unsigned long)c->lr, c->in_interrupt ? (long)c->in_interrupt - 16 : -1L, (unsigned long)c->basepri);
    if (c->cfsr) {
        dbg_log("fault cfsr=%08lx bfar=%08lx", (unsigned long)c->cfsr, (unsigned long)c->bfar);
    }
    for (uint32_t i = 0; i < DBG_BACKTRACE; i += 5) {
        uint32_t *t = &c->main_trace[i];
        dbg_log("main loop: %08lx %08lx %08lx %08lx %08lx", (unsigned long)t[0], (unsigned long)t[1], (unsigned long)t[2], (unsigned long)t[3], (unsigned long)t[4]);
    }
}

void dbg_init(uint32_t boot_reason, uint32_t reset_flags) {
    bool kept = (dbg.magic == DBG_MAGIC) && (dbg.head - dbg.sent <= DBG_SIZE);

    if (!kept) {
        memset(&dbg, 0, sizeof(dbg));
        dbg.magic = DBG_MAGIC;
    }
    uint32_t alive_ms = dbg.alive_ms;

    if (dbg.capture_test == TEST_NEVER) {
        test_capture();
    }
    dbg.boots++;
    print_set_sendchar(dbg_putc);
    if (dbg.capture_test == TEST_RUNNING) {
        dbg.capture_test = (dbg.crash.valid == DBG_MAGIC) ? TEST_PASSED : TEST_FAILED;
        dbg.crash.valid  = 0;
        dbg_log("self-test: the watchdog %s note where the code was", dbg.capture_test == TEST_PASSED ? "can" : "can NOT");
    }

    switch (boot_reason & 0xF) {
        case 0:
            dbg_log(boot_reason ? "=== BOOT after a FREEZE: hardware watchdog" : "=== BOOT: power-up or reset by the user");
            break;
        case 1:
            dbg_log("=== BOOT: woken from sleep, lines=%05lx irqs=%08lx %08lx", (unsigned long)dbg.wake_lines, (unsigned long)dbg.wake_irqs[0], (unsigned long)dbg.wake_irqs[1]);
            dbg_log("(irqs: 000007c0 or 00000000 00000002 = a key, 00010000 = knob or cable)");
            break;
        case 2:
            dbg_log("=== BOOT after a FREEZE: main loop stuck");
            break;
        case 4:
            dbg_log("=== BOOT: reset while asleep, not by the wake-up code");
            break;
        default:
            dbg_log("=== BOOT after a FREEZE: processor fault");
            break;
    }
    dbg_log("reset flags %02lx (1 = low power, 2 = watchdog, 8 = software, 10 = power, 20 = pin)", (unsigned long)reset_flags);

    if (boot_reason && (boot_reason & 0xF) != 1) {
        if (dbg.crash.valid == DBG_MAGIC) {
            log_crash();
        } else if ((boot_reason & 0xF) != 4) {
            dbg_log("no location from the watchdog (self-test: %s)", dbg.capture_test == TEST_PASSED ? "works" : "doesn't work");
        }
        log_trail(alive_ms);
        uint32_t kept_bytes = MIN(dbg.head, (uint32_t)DBG_SIZE);
        dbg.sent            = MIN(dbg.sent, dbg.head - MIN(kept_bytes, (uint32_t)DBG_REPLAY));
    }
    dbg.crash.valid = 0;
}

static void log_changes(void) {
    static const char *const sleep_names[] = {"awake", "going to sleep", "ready to stop", "waking up"};
    static const char *const link_names[]  = {"unknown", "pairing", "connected", "disconnected", "rejected"};

    static uint8_t  last_sleep = LPWR_NORMAL, last_link = MD_STATE_NONE, last_usb = 0xFF;
    static uint32_t last_stops = 0;

    uint8_t sleep = lpwr_get_state(), link = *md_getp_state(), usb = USB_DRIVER.state;

    if (sleep != last_sleep) {
        last_sleep = sleep;
        dbg_log("power: %s (idle %lu s)", sleep_names[sleep & 3], (unsigned long)(last_input_activity_elapsed() / 1000));
    }
    if (link != last_link) {
        last_link = link;
        dbg_log("link: %s", link < ARRAY_SIZE(link_names) ? link_names[link] : "?");
    }
    if (usb != last_usb) {
        last_usb = usb;
        dbg_log("usb: state %u", usb);
    }
    if (md_uart_isr_stops() != last_stops) {
        last_stops = md_uart_isr_stops();
        dbg_log("RADIO LINE STUCK: receiver paused %lu times", (unsigned long)last_stops);
    }
}

static void log_stacks(void) {
    extern uint32_t __process_stack_base__, __process_stack_end__, __main_stack_base__, __main_stack_end__;

    static uint32_t timer = 0, last_main = UINT32_MAX, last_irq = UINT32_MAX;

    if (timer_elapsed32(timer) < 1000) {
        return;
    }
    timer = timer_read32();

    uint32_t main = stack_free(&__process_stack_base__, &__process_stack_end__);
    uint32_t irq  = stack_free(&__main_stack_base__, &__main_stack_end__);
    if (main < last_main || irq < last_irq) {
        last_main = main;
        last_irq  = irq;
        dbg_log("stack never used: main loop %lu bytes, interrupts %lu bytes", (unsigned long)main, (unsigned long)irq);
    }
}

static void log_alive(void) {
    static uint32_t timer = 0;
    bool            read  = dbg.output && (USB_DRIVER.state == USB_ACTIVE) && (dbg.sent == dbg.head);

    if (timer_elapsed32(timer) < (read ? DBG_ALIVE_MS : DBG_ALIVE_UNREAD_MS)) {
        return;
    }
    timer = timer_read32();
    dbg_log("alive: idle %lu s, mode %u, link %u, cable %u, battery %u, reports %lu sent %lu lost, radio frames %lu junk %lu, slowest loop %lu ms", (unsigned long)(last_input_activity_elapsed() / 1000), wireless_get_current_devs(), *md_getp_state(), (unsigned)gpio_read_pin(HS_BAT_CABLE_PIN), *md_getp_bat(), (unsigned long)count.keys_sent, (unsigned long)count.keys_lost, (unsigned long)count.rx_frames, (unsigned long)count.rx_junk,
            (unsigned long)count.max_loop_ms);
    count.max_loop_ms = 0;
}

static void flush_usb(void) {
    static uint32_t active_since = 0;
    static bool     hinted       = false;
    uint8_t         packet[CONSOLE_EPSIZE] = {0};
    usb_endpoint_in_t *endpoint = &usb_endpoints_in[USB_ENDPOINT_IN_CONSOLE];

    if (USB_DRIVER.state != USB_ACTIVE) {
        active_since = 0;
        hinted       = false;
        return;
    }
    if (!active_since) {
        active_since = timer_read32() | 1;
    }
    // Give the reader on the Mac time to open the device again, and never wait for it.
    if (timer_elapsed32(active_since) < DBG_USB_SETTLE_MS || !usb_endpoint_in_is_inactive(endpoint)) {
        return;
    }
    if (!dbg.output) {
        // Fits one packet, and waits in the endpoint until somebody reads.
        if (!hinted) {
            strcpy((char *)packet, "Log is off. Fn+D starts it\n");
            hinted = usb_endpoint_in_send(endpoint, packet, sizeof(packet), TIME_IMMEDIATE, false);
        }
        return;
    }
    if (dbg.sent == dbg.head) {
        return;
    }
    uint32_t n = MIN(dbg.head - dbg.sent, (uint32_t)sizeof(packet));
    for (uint32_t i = 0; i < n; i++) {
        packet[i] = dbg.buf[(dbg.sent + i) % DBG_SIZE];
    }
    if (usb_endpoint_in_send(endpoint, packet, sizeof(packet), TIME_IMMEDIATE, false)) {
        dbg.sent += n;
    }
}

void dbg_task(void) {
    static uint32_t last_loop = 0;

    if (last_loop) {
        count.max_loop_ms = MAX(count.max_loop_ms, timer_elapsed32(last_loop));
    }
    last_loop = timer_read32();

    dbg.alive_ms = last_loop;

    log_changes();
    log_stacks();
    log_alive();
    flush_usb();
}

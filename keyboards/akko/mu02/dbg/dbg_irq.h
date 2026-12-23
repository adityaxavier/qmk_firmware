// Copyright 2026 adityaxavier (@adityaxavier)
// SPDX-License-Identifier: GPL-2.0-or-later

/* A trail left by every interrupt, in RAM that survives a reset. If the MCU stops so hard that
 * not even the watchdog's own interrupt gets through, this tells what ran last. The system tick
 * comes every 10 us, so it is never older than that. */

#pragma once

#include <stdint.h>

typedef struct {
    uint32_t entered; // exception number of the last interrupt that started
    uint32_t left;    // and of the last one that finished
    uint32_t depth;   // interrupts running (nested)
    uint32_t pc, lr;  // where the interrupted thread was
} dbg_irq_t;

extern volatile dbg_irq_t dbg_irq;

#define DBG_IRQ_ENTER()                                      \
    do {                                                     \
        uint32_t        dbg_ipsr;                            \
        const uint32_t *dbg_psp;                             \
        __asm volatile("mrs %0, ipsr" : "=r"(dbg_ipsr));     \
        __asm volatile("mrs %0, psp" : "=r"(dbg_psp));       \
        dbg_irq.entered = dbg_ipsr;                          \
        dbg_irq.depth++;                                     \
        dbg_irq.lr = dbg_psp[5];                             \
        dbg_irq.pc = dbg_psp[6];                             \
    } while (0)

#define DBG_IRQ_LEAVE()                                      \
    do {                                                     \
        uint32_t dbg_ipsr;                                   \
        __asm volatile("mrs %0, ipsr" : "=r"(dbg_ipsr));     \
        dbg_irq.left = dbg_ipsr;                             \
        dbg_irq.depth--;                                     \
    } while (0)

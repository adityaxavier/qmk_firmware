// Copyright 2026 adityaxavier (@adityaxavier)
// SPDX-License-Identifier: GPL-2.0-or-later

/* Replacement for the interrupt handler of ChibiOS' WB32 serial driver, for the radio's UART.
 *
 * The stock handler loops until the line status register shows no data and no error, with
 * interrupts masked and no upper bound. If an error doesn't clear (for instance while the
 * radio holds its TX line low), it never returns: no keys, no animations, no system tick, so
 * no software timer can recover the board either. This one gives up after a bounded number of
 * reads, turns the receiver's interrupts off and lets the main loop turn them on again. */

#include <ch.h>
#include <hal.h>
#include <string.h>

#include "quantum.h"
#include "uart_isr.h"

#define VECTOR_COUNT (16 + CORTEX_NUM_VECTORS)
// More than the 16 byte FIFO can hold.
#define RX_MAX_READS 32
#define RX_RETRY_MS 100

extern const uint32_t _vectors[];

// VTOR needs the table aligned to its size rounded up to a power of two.
static uint32_t ram_vectors[VECTOR_COUNT] __attribute__((aligned(256)));
_Static_assert(sizeof(ram_vectors) <= 256, "vector table needs a larger alignment");

static volatile bool rx_stopped   = false;
static volatile uint32_t rx_stops = 0;

static OSAL_IRQ_HANDLER(md_uart_isr) {
    OSAL_IRQ_PROLOGUE();

    SerialDriver *sdp = &UART_DRIVER;
    UART_TypeDef *u   = sdp->uart;
    uint32_t id       = u->IIR & UART_IIR_INTID_Msk;
    uint32_t lsr      = 0;
    uint32_t reads    = 0;

    osalSysLockFromISR();

    for (; reads < RX_MAX_READS; reads++) {
        lsr = u->LSR;
        if (!(lsr & (UART_LSR_DR | UART_LSR_OE | UART_LSR_PE | UART_LSR_FE))) {
            break;
        }
        uint8_t data = (uint8_t)u->RBR;
        if (lsr & UART_LSR_DR) {
            sdIncomingDataI(sdp, data);
        }
    }

    if (reads == RX_MAX_READS) {
        u->IER &= ~(UART_IER_RDAIE | UART_IER_RLSIE);
        rx_stopped = true;
        rx_stops++;
    } else if (reads == 0 && id == UART_IIR_INTID_CTI) {
        (void)u->RBR; // timeout without data: only a read clears it
    } else if (id == UART_IIR_INTID_BUSY) {
        (void)u->USR;
    }

    if ((u->IER & UART_IER_THREIE) && (lsr & UART_LSR_THRE)) {
        msg_t b = oqGetI(&sdp->oqueue);
        if (b < MSG_OK) {
            chnAddFlagsI(sdp, CHN_OUTPUT_EMPTY);
            u->IER &= ~UART_IER_THREIE;
        } else {
            u->THR = b;
        }
    }

    osalSysUnlockFromISR();

    OSAL_IRQ_EPILOGUE();
}

void md_uart_isr_install(void) {
    chSysLock();
    memcpy(ram_vectors, _vectors, sizeof(ram_vectors));
    ram_vectors[16 + WB32_UART3_NUMBER] = (uint32_t)md_uart_isr;
    __DSB();
    SCB->VTOR = (uint32_t)ram_vectors;
    __DSB();
    chSysUnlock();
}

uint32_t md_uart_isr_stops(void) {
    return rx_stops;
}

void md_uart_isr_task(void) {
    static uint32_t retry_timer = 0;

    if (!rx_stopped) {
        retry_timer = timer_read32();
    } else if (timer_elapsed32(retry_timer) >= RX_RETRY_MS) {
        retry_timer = timer_read32();
        chSysLock();
        rx_stopped = false;
        UART_DRIVER.uart->IER |= UART_IER_RDAIE | UART_IER_RLSIE;
        chSysUnlock();
    }
}

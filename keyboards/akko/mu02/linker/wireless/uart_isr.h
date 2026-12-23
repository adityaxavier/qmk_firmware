// Copyright 2026 adityaxavier (@adityaxavier)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdint.h>

void md_uart_isr_install(void); // call before uart_init()
void md_uart_isr_task(void);
uint32_t md_uart_isr_stops(void); // times the receiver had to be paused

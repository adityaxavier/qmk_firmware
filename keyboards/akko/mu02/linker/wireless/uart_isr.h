// Copyright 2026 adityaxavier (@adityaxavier)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

void md_uart_isr_install(void); // call before uart_init()
void md_uart_isr_task(void);

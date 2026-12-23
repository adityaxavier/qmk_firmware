// Copyright 2026 adityaxavier (@adityaxavier)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include_next <chconf.h>

#if defined(MU02_DEBUG_LOG) && !defined(_FROM_ASM_)
#    include "dbg/dbg_irq.h"
#    undef CH_CFG_IRQ_PROLOGUE_HOOK
#    define CH_CFG_IRQ_PROLOGUE_HOOK() DBG_IRQ_ENTER()
#    undef CH_CFG_IRQ_EPILOGUE_HOOK
#    define CH_CFG_IRQ_EPILOGUE_HOOK() DBG_IRQ_LEAVE()
#endif

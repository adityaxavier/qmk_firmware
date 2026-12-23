# The via keymap plus a debug log on an extra USB channel. See "Debug log" in the readme.
VIA_ENABLE = yes
CONSOLE_ENABLE = yes
# The MCU has three USB endpoints: keys, VIA and the log.
KEYBOARD_SHARED_EP = yes
OPT_DEFS += -DMU02_DEBUG_LOG
SRC += $(TOP_DIR)/keyboards/akko/mu02/dbg/dbg.c
# Room for formatting the log lines.
USE_PROCESS_STACKSIZE = 0xC00

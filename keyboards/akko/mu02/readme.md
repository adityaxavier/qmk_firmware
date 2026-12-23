# Akko MU02

75% tri-mode (USB, Bluetooth, 2.4G) keyboard with a rotary encoder, WB32FQ95 MCU.

* Keyboard Maintainer: [yangzheng20003](https://github.com/yangzheng20003) (vendor code), ported to current QMK by [adityaxavier](https://github.com/adityaxavier)
* Hardware Supported: Akko MU02, ISO / international layout (`akko/mu02/iso`)

Make example for this keyboard (after setting up your build environment):

    make akko/mu02/iso:via

Flashing example for this keyboard:

    make akko/mu02/iso:via:flash

See the [build environment setup](https://docs.qmk.fm/#/getting_started_build_tools) and the [make instructions](https://docs.qmk.fm/#/getting_started_make_guide) for more information. Brand new to QMK? Start with our [Complete Newbs Guide](https://docs.qmk.fm/#/newbs).

## Bootloader

The WB32 DFU bootloader is in ROM, so a failed flash can always be retried. Connect the keyboard with a USB cable first. Enter the bootloader in one of these ways:

* **Bootmagic reset**: with the battery disconnected, hold `Esc` while plugging in the USB cable (this also clears saved settings).
* **Keycode**: hold `Fn` + `Right Shift`, then press `Esc` (`QK_BOOT`). Saved settings are kept.

## Flashing from macOS

1. Install the flasher: `brew install wb32-dfu-updater_cli`
2. Put the keyboard in bootloader mode (see above). The LEDs stay off.
3. Check it is detected: `wb32-dfu-updater_cli -l` should print `Found DFU`.
4. Flash: `wb32-dfu-updater_cli -D akko_mu02_iso_via.bin`
5. Start the new firmware: `wb32-dfu-updater_cli -R`

Step 5 is required. The battery keeps the MCU powered, so unplugging USB does not leave the bootloader.

## VIA

Build the `via` keymap. In [usevia.app](https://usevia.app), enable *Settings → Show Design tab*, load `via/mu02_iso.json` in the Design tab, then the keyboard can be configured. The **MU02** menu sets the sleep timeout used on battery.

The same settings are on VIA custom channel 0 for other tools:

| Value id | Access | Meaning |
|---|---|---|
| 1 | read/write | Sleep timeout index: 0 default (10 min), 1 = 1 min, 2 = 3, 3 = 5, 4 = 15, 5 = 30, 6 = 60, 7 = never |
| 2 | read | Battery percent |
| 3 | read | 0 on battery, 1 charging, 2 full |
| 4 | read | Connection: 0 USB, 1-3 Bluetooth, 6 2.4G |
| 5 | read | Wireless link state (2 = connected) |
| 6 | read | 1 once the battery level has been reported by the radio module |

## Changes from the vendor firmware

* The default keymap was written in matrix order and did not match the ISO layout, so several keys (Caps Lock row, Enter, Page Up, Up/End) were shifted. The keymap now follows the layout.
* The RGB matrix LED coordinates had x and y swapped, so directional effects ran the wrong way.
* The radio send queue reset its retry counter on every timeout, so a packet the module never acknowledged blocked all typing until power-cycled.
* A corrupted UART length byte could overrun the receive buffer.
* The low-power code failed to clear pending interrupts before STOP (`<` instead of `<<`).
* The "battery empty" sleep could trigger on a missing battery reading and disabled every key as a wake source, so only USB or pulling the battery brought the board back. It now needs a real reading and any key wakes it.
* The board no longer polls the radio module every second while asleep, and reconnect requests after waking are rate-limited instead of restarted on every key press.
* Sleep timeout defaults to 10 minutes (was 5) and is configurable through VIA. Turning the knob also wakes the board.

## Bluetooth

* `Fn` + `E` / `R` / `T`: Bluetooth 1 / 2 / 3. Hold for 3 seconds to pair. Double-tap the slot already in use to restart the radio and reconnect; a single tap is enough if the link is down.
* The radio stops looking for the host when the slot in use is selected again, so the firmware selects it once and doesn't touch it while it reconnects. If it isn't reconnecting, typing restarts it.
* If the link stays down for 30 seconds while the keyboard is awake (2 minutes while it is reconnecting), the firmware restarts the radio once by itself.
* Waking from sleep restarts the keyboard's main chip, so the first key press may only wake it.

## Freeze recovery

If the firmware freezes it resets itself. The whole board then flashes three times: red if the hardware watchdog did it (interrupts were blocked), purple if the main loop was stuck, yellow after a processor fault. A normal wake-up doesn't flash.

## Debug log

The `debug` keymap is the `via` keymap plus a log on an extra USB channel (QMK's HID console). It records radio commands and replies, link and mode changes, sleep and wake-up, and where the code was stuck before a freeze.

The log is always recorded in RAM (the last 4 KB, kept across a reset), but only sent over USB while that is switched on:

* `Fn` + `Right Shift` + `D` switches it on (two cyan flashes) or off (one white flash). It is off by default. The setting survives sleep and freezes, but not disconnecting the battery.
* While it is on, USB stays connected in the Bluetooth modes. While it is off, USB behaves as in the other builds.
* On the Mac, run `swift dbg/mu02-log.swift` (or `qmk console`). It shows what was recorded earlier first, then new lines, saves them to a file and reconnects by itself. The number in brackets is the time since the keyboard last started, which is the one to go by for earlier lines.

Which keys are pressed is never logged, only how many reports were sent. Resolve the addresses after a freeze with `arm-none-eabi-addr2line -pfiae akko_mu02_iso_debug.elf <address>`, using the ELF of the same build.

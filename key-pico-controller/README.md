# key-pico-controller

A Raspberry Pi Pico firmware that connects a real Atari XL/XE keyboard to the
emulator as a **USB HID keyboard**.

The Pico scans the Atari keyboard matrix and presents one boot-protocol USB
keyboard to the Pi. Select the emulator's **ATARI keyboard** mode
(`KEYBOARD=1`); there is no GPIO link and no Pi-side driver.

## Status

The XL harness and key table have been verified on a real 800XL: **A is
GP5–GP14** (ribbon 6–16) and **L is GP4–GP11** (ribbon 5–13). The XL
SHIFT, CONTROL and BREAK pins have also been confirmed. The XE harness and its
modifier mapping remain unverified and are derived from the equivalent OUT
lines.

## Ribbon-order wiring

The connector pins are used in ribbon order, with the power/ground/unused pins
skipped. `GP0..GP19` are signals; `GP20` selects the profile.

### XL / 600XL / 800XL harness

| Pico GPIO | Ribbon pin | Function |
|---|---:|---|
| GP0 | 1 | OUT1 |
| GP1 | 2 | OUT4 |
| GP2 | 3 | OUT6 |
| GP3 | 4 | OUT2 |
| GP4 | 5 | OUT7 |
| GP5 | 6 | OUT0 |
| GP6 | 7 | OUT3 |
| GP7 | 8 | OUT5 |
| GP8 | 10 | IN4 |
| GP9 | 11 | IN6 |
| GP10 | 12 | IN2 |
| GP11 | 13 | IN7 |
| GP12 | 14 | IN5 |
| GP13 | 15 | IN1 |
| GP14 | 16 | IN0 |
| GP15 | 17 | IN3 |
| GP16 | 20 | START |
| GP17 | 21 | SELECT |
| GP18 | 22 | OPTION |
| GP19 | 23 | RESET |
| GP20 | — | profile strap: open = XL |
| GP21 | 9 | RSC — common for SHIFT/CONTROL/BREAK |

Connect **ribbon pin 18 to Pico GND**. Leave pins 19 and 24 unconnected.

XL modifiers: SHIFT = GP7 (ribbon 8), CONTROL = GP4 (ribbon 5), BREAK = GP0
(ribbon 1), all against RSC on GP21 (ribbon 9).

> XL pin 1 is **OUT1**, not +5 V.

### XE / 65XE / 130XE harness

| Pico GPIO | Ribbon pin | Function |
|---|---:|---|
| GP0 | 4 | IN6 |
| GP1 | 5 | OUT3 |
| GP2 | 6 | OUT5 |
| GP3 | 7 | OUT7 |
| GP4 | 8 | IN2 |
| GP5 | 9 | IN7 |
| GP6 | 10 | IN5 |
| GP7 | 11 | IN1 |
| GP8 | 12 | OUT6 |
| GP9 | 13 | OUT1 |
| GP10 | 14 | OUT4 |
| GP11 | 15 | OUT2 |
| GP12 | 16 | IN3 |
| GP13 | 17 | IN0 |
| GP14 | 18 | OUT0 |
| GP15 | 19 | IN4 |
| GP16 | 21 | START |
| GP17 | 22 | SELECT |
| GP18 | 23 | OPTION |
| GP19 | 24 | RESET |
| GP20 | — | profile strap: connect to GND = XE |
| GP21 | 20 | RSC — common for SHIFT/CONTROL/BREAK (assumed) |

Connect **ribbon pin 3 to Pico GND**. Leave pins 1 (+5 V/LED supply) and 2 (LED)
unconnected.

XE modifier assumption: SHIFT = GP2 (ribbon 6), CONTROL = GP3 (ribbon 7),
BREAK = GP9 (ribbon 13), all against RSC on GP21 (ribbon 20).

## Electrical notes

- The Atari matrix is passive; when the keyboard is disconnected from the Atari,
  the Pico's 3.3 V scan is the only supply in the system.
- Drive only one row LOW at a time. The matrix has no diodes.
- Rows are outputs; columns and console inputs use internal pull-ups.
- Use separate XL and XE harnesses. Their pin functions are not interchangeable.
- Connect the keyboard ground to Pico ground so the console switches have a
  common reference.

> **About the XE +5 V pin.** XE ribbon pin 1 is the supply for the keyboard's
> power LED, not a keyboard signal. With the single ribbon removed from the
> Atari and plugged into the Pico harness, the Atari cannot power the keyboard,
> so pin 1 is not live. Leave it unconnected anyway: a pass-through tap, test
> clips on a keyboard still inside a powered Atari, or reconnecting the
> keyboard to a powered Atari with the Pico still attached would make it +5 V,
> and a Pico GPIO is not 5 V tolerant. Do not connect Pico VBUS or any external
> 5 V supply to the ribbon either.

### Optional protection

Neither of these is required for a short bench lead. In the isolated-keyboard
setup there is no Atari 5 V source, so these parts are not voltage protection;
they are insurance against wiring mistakes and long-ribbon effects.

- **330–470 Ω in series with each row output**  
  The GPIO already drives the row; the resistor is not needed for normal logic.
  It limits the current if a row is accidentally shorted to ground or to another
  row while wiring, and it damps ringing on a long ribbon. It does **not** protect
  a GPIO against the Atari +5 V line. Prefer 330 Ω or more: 3.3 V across 220 Ω is
  about 15 mA, while 330 Ω limits it to about 10 mA.

- **10 kΩ pull-ups on columns and console inputs**  
  The RP2040 internal pull-ups are weak, roughly tens of kilohms. With a long
  ribbon their RC time constant and leakage can make a released line slow or
  noisy. A 10 kΩ pull-up gives a firmer HIGH and faster recovery. Use it only if
  the ribbon is long or the readings are unreliable; with a short lead the
  internal pull-ups are sufficient. Each closed key then draws about 0.33 mA,
  which is negligible.

Do not add series resistors to the column inputs, and do not add pull-ups to the
row outputs — the rows are actively driven.

## USB behaviour

The Pico enumerates as one boot-protocol HID keyboard. It does not expose a CDC
serial port.

| Atari input | USB HID |
|---|---|
| SHIFT / CONTROL | modifiers |
| HELP | F5 |
| SHIFT + HELP | F12 (OSD menu) |
| START / SELECT / OPTION | F6 / F7 / F8 |
| RESET | F10 |
| BREAK | F9 |
| CAPS | Caps Lock |
| ATARI / inverse | Num Lock |
| Cursor keys | arrow keys |
| TAB | Tab; SHIFT+Tab sets a tab stop, CONTROL+Tab clears one |
| `<` / `>` | Shift+`,` / Shift+`.` |
| SHIFT + `<` / `>` | Shift+Delete / Shift+Insert (delete/insert line) |
| CONTROL + `<` / `>` | Shift+Escape / Insert (Clear / Insert) |
| `,` / `.` | `,` / `.`; SHIFT gives `[` / `]` |
| `+` | keypad `+`; SHIFT gives `\` |

Ordinary matrix keys are sent as the HID usages that the Pi's existing USB
keyboard mapping expects. The special cases above exist because the physical
Atari positions do not correspond to the same PC legends. In ATARI keyboard
mode the Pi uses this map directly and ignores `usbkeys.cfg`.

## Status LED and error codes

The Pico's built-in LED shows the firmware state:

- **No error:** LED on continuously.
- **Error:** the LED blinks a group of short flashes, then pauses, and repeats.

The number of flashes identifies the error:

| Flashes | Error |
|---:|---|
| — | No error; LED steady on |
| 1 | USB stack initialisation failed |
| 2 | Keyboard matrix line fault: a row cannot be driven HIGH, or a column is stuck LOW with all rows HIGH |
| 3 | USB host did not enumerate the Pico within 5 seconds |
| 4 | HID interface did not become ready within 2 seconds after enumeration |
| 5 | HID keyboard report failed repeatedly |

The blink pattern is: **1 second off**, then one or more 150 ms flashes separated
by 200 ms, then the next group. Errors are checked continuously and the LED
returns to steady on when the condition clears, except for a failed USB stack
initialisation, which is fatal.

If several conditions are present, the first one in this order is shown:
USB initialisation, matrix fault, USB timeout, HID timeout, report failure.

On a Pico W the LED is on the wireless chip; the firmware uses it in the same
way through the CYW43 API.

## Bench test

For an XL profile, leave GP20 open:

```text
A:       GP5  (pin 7)  ─────  GP14 (pin 19)
L:       GP4  (pin 6)  ─────  GP11 (pin 15)
SHIFT:   GP21 (pin 26) ─────  GP7  (pin 10)
CONTROL: GP21 (pin 26) ─────  GP4  (pin 6)
BREAK:   GP21 (pin 26) ─────  GP0  (pin 1)
```

> **Use GPIO numbers, not physical pin positions.** Pico physical pin 5 is
> GP3 and physical pin 14 is GP10; that pair is **T**. `A` is GP5
> (physical pin 7) to GP14 (physical pin 19).

`A` is at ribbon pins 6 and 16; `L` is at ribbon pins 5 and 13. For uppercase A,
also connect the SHIFT pair. A good key contact measures roughly 100–150 Ω on
the keyboards checked so far; an open key measures megohms.

## Build

The project is built against a separately installed Pico SDK. On this machine:

```powershell
cmake -S key-pico-controller -B build\key-pico-controller -G Ninja `
  -DCMAKE_MAKE_PROGRAM=C:\Tools\Gnu\ninja-win\ninja.exe `
  -DPICO_SDK_PATH=C:\Tools\Gnu\pico-sdk `
  -DPICO_TOOLCHAIN_PATH=C:\Tools\Gnu\ArmDev\arm-none-eabi `
  -DPICO_BOARD=pico `
  -Dpicotool_DIR=C:\Tools\Gnu\picotool

cmake --build build\key-pico-controller
```

For a Pico W, change the board and add the installed `pioasm` package:

```powershell
cmake -S key-pico-controller -B build\key-pico-controller-pico-w -G Ninja `
  -DCMAKE_MAKE_PROGRAM=C:\Tools\Gnu\ninja-win\ninja.exe `
  -DPICO_SDK_PATH=C:\Tools\Gnu\pico-sdk `
  -DPICO_TOOLCHAIN_PATH=C:\Tools\Gnu\ArmDev\arm-none-eabi `
  -DPICO_BOARD=pico_w `
  -Dpicotool_DIR=C:\Tools\Gnu\picotool `
  -Dpioasm_DIR=C:\Tools\Gnu\pioasm

cmake --build build\key-pico-controller-pico-w
```

The flashable image is:

```text
build/key-pico-controller/key_pico_controller.uf2
```

Flash it by holding BOOTSEL, connecting the Pico to the PC, and copying the
`.uf2` to the `RPI-RP2` drive.

The Pico is then powered from the emulator Pi's USB port. A data cable is
required.

## Testing

1. Continuity-check each harness with the keyboard disconnected.
2. Verify no +5 V reaches any Pico GPIO.
3. Confirm only one row is LOW at a time.
4. Test every key, SHIFT, CONTROL, BREAK and the four console keys.
5. Test SHIFT+HELP for the OSD.
6. Check that the Pi enumerates the Pico as a USB keyboard.
7. Test both XL and XE harnesses.
8. Hold a key for more than a minute to confirm the report remains held.

## Source layout

| File | Purpose |
|---|---|
| `src/main.c` | USB HID setup, scan/report loop |
| `src/keyboard.c` | XL/XE ribbon profiles, matrix scan, debounce, report builder |
| `src/keymap_xl.c` | XL matrix-to-HID table |
| `src/keymap_xe.c` | XE matrix-to-HID table |
| `src/status_led.c` | Built-in LED and blink error patterns |
| `src/usb_descriptors.c` | TinyUSB device, configuration and HID descriptors |
| `src/tusb_config.h` | TinyUSB HID-only configuration |

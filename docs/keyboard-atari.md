# Keyboard: connecting a real Atari keyboard

A real Atari XL/XE keyboard is connected through the
[`key-pico-controller`](../key-pico-controller/README.md) adapter. The Pico scans
the keyboard matrix and presents it to the Raspberry Pi as a standard USB HID
keyboard.

> **Direct wiring of the keyboard matrix to the Pi's GPIO header is no longer
> supported.** The only supported way to use a real Atari keyboard is the Pico
> adapter. The old direct-GPIO wiring is not documented here.

The Pico adapter uses **no pins on the host Raspberry Pi's 40-pin GPIO
header**; it connects to the Pi only by USB. It therefore conflicts with neither
the two 9-pin joystick ports nor PWM audio on that header, and works the same on
every supported host Pi model.

---

## A working XL/XE adapter

The same physical adapter was used to verify both the XL and XE wiring and the
current Pico firmware against real keyboards. Only the wiring between the
adapter and the Pico changed between the two tests.

It is built from a **generic 2.54 mm (0.1 inch) pitch, 2×25-pin edge connector**,
not an Atari-specific replacement part. That connector is easy to obtain, and
only one side of it is used. It is not a perfect fit:

- one row has one more position than the ribbon cable;
- the ribbon must be aligned carefully with the connector contacts, or the
  wrong pin will be driven;
- a small piece of plastic is inserted under the ribbon to hold the connection
  firm.

The connector carries the ribbon on one side, and individual wires are soldered
to its pins and run to the Pico. The first complete setup — XL keyboard, adapter,
Pico and a Pi 3 running the emulator — was then tested with the firmware in this
repository.

![Generic connector and ribbon cable](keyboard-connector.jpg)
*The generic connector with the ribbon cable attached. The extra position is
visible beside the ribbon.*

![Connector with soldered wires](keyboard-wiring.jpg)
*The same connector with the wires soldered on and the plastic shim holding the
ribbon against the contacts.*

![Pico connected to the adapter](keyboard-pico.jpg)
*The Pico wired to the adapter, ready to plug into the Pi.*

### XE harness

The XE keyboard uses the same Pico firmware and the same physical adapter;
connecting **GP20 to GND** selects the XE profile, and the wires between the
adapter and the Pico follow the XE ribbon order instead of the XL order.

The first XE build left the shared modifier return — **GP21 to ribbon pin 20**
(KR2/RSC) — unconnected. The matrix worked, but SHIFT, CONTROL and BREAK did not,
because all three modifier switches return through that line. Connecting GP21 to
pin 20 fixed all three.

After that correction every XE key was exercised successfully, including SHIFT,
CONTROL, BREAK and the console keys. The screen photo shows the XE setup typing
through the emulator.

![XE keyboard connected to the adapter](keyboard-xe-harness.jpg)
*The XE keyboard and adapter connected to the Pi 3.*

![Text typed on the XE keyboard](keyboard-xe-screen.jpg)
*The emulator display after typing on the XE keyboard.*

## Hardware

- Raspberry Pi Pico or Pico H — Pico W also works, but a plain Pico is simpler;
- USB data cable from the Pico to the Pi;
- a 24-pin breakout for the XL or XE ribbon;
- the same breakout can be rewired for either keyboard; the pin functions
  differ, so the wiring must match the profile.

The Pico is powered from the Pi USB port. Do not power it from a separate supply
while its USB port is connected to the Pi.

The adapter appears to the emulator as a normal USB keyboard. Select
**ATARI keyboard** under **Other options → Keyboard** for the real Atari
keyboard; use **USB keyboard** for an ordinary USB keyboard. No special Pi-side
driver is required.

## 600XL / 800XL harness

The harness follows ribbon order and skips the unused pins.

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
| GP20 | — | profile strap: **open = XL** |
| GP21 | 9 | RSC — common for SHIFT/CONTROL/BREAK |

Connect **ribbon pin 18 to Pico GND**. Leave pins 19 and 24 unconnected.

XL modifiers: SHIFT = GP7 (ribbon 8), CONTROL = GP4 (ribbon 5), BREAK = GP0
(ribbon 1), all against RSC on GP21 (ribbon 9).

## 65XE / 130XE harness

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
| GP20 | — | profile strap: **connect to GND = XE** |
| GP21 | 20 | RSC — common for SHIFT/CONTROL/BREAK |

Connect **ribbon pin 3 to Pico GND**. Leave pins 1 (+5 V/LED supply) and 2 (LED)
unconnected.

XE modifiers: SHIFT = GP2 (ribbon 6), CONTROL = GP3 (ribbon 7), BREAK = GP9
(ribbon 13), all against RSC on GP21 (ribbon 20).

### About the XE +5 V pin

XE ribbon pin 1 is the supply for the keyboard's power LED, not a signal. With
the single ribbon removed from the Atari and plugged into the Pico, it is not
live; the Pico's 3.3 V scan is the only supply. Leave it unconnected anyway, and
do not connect Pico VBUS or any external 5 V supply to the ribbon.

## Electrical rules

- The matrix is passive. The Pico drives **one row LOW at a time** and reads the
  columns as inputs with pull-ups.
- The matrix has no diodes, so never drive two rows LOW together.
- Use 3.3 V logic only. Do not connect the Pico VBUS/5 V pin to the ribbon.
- A short bench lead needs no extra components.
- For a permanent harness, optional 330–470 Ω series resistors on the row
  outputs limit current if a row is accidentally shorted, and 10 kΩ pull-ups on
  columns/console inputs help with a long ribbon. These are wiring measures,
  not voltage protection.
- SHIFT, CONTROL and BREAK are **separate switches**, not matrix cells. Their
  RSC common and signal lines are confirmed on the XL; the XE equivalents still
  need verification. See the modifier section below.

### Connector orientation

The pin numbers are the Atari J8 numbering, with pin 1 at the marked end and
pin 18 as ground. If the keyboard is turned upside down, the numbers run the
other way; do not renumber the connector. Identify pin 18 by continuity to the
keyboard's metal frame, and confirm the console keys: START is pin 20 and should
connect to pin 18 while pressed.

With the correct orientation, the measured pairs are:

```text
A: pins 6 and 16
L: pins 5 and 13
```

These map to the Pico as A = GP5–GP14 and L = GP4–GP11.

## USB key mapping

The Pico sends the HID usage that the Pi's USB keyboard driver expects:

| Atari input | HID |
|---|---|
| SHIFT / CONTROL | modifiers, from the separate RSC switches |
| HELP | F5 |
| SHIFT + HELP | F12 — opens the OSD |
| START / SELECT / OPTION | F6 / F7 / F8 |
| RESET | F10 |
| BREAK | F9, from the separate RSC switch |
| CAPS | Caps Lock |
| ATARI / inverse | Num Lock |
| Cursor keys | arrow keys |
| TAB | Tab; SHIFT+Tab sets a tab stop, CONTROL+Tab clears one |
| `<` / `>` | Shift+`,` / Shift+`.` |
| SHIFT + `<` / `>` | Shift+Delete / Shift+Insert (delete/insert line) |
| CONTROL + `<` / `>` | Shift+Escape / Insert (Clear / Insert) |
| `,` / `.` | `,` / `.`; SHIFT gives `[` / `]` |
| `+` | keypad `+`; SHIFT gives `\` |

Ordinary matrix keys are mapped by position, so the Atari's own Shift handling
still decides the character.

The Pico defines the key map. In **ATARI keyboard** mode the Pi ignores
`usbkeys.cfg`; in ordinary USB keyboard mode the file still applies.

## Status LED

The Pico's built-in LED is steady on when there is no error. On an error it
blinks a group of short flashes:

| Flashes | Error |
|---:|---|
| 1 | USB stack initialisation failed |
| 2 | Matrix line fault |
| 3 | USB host did not enumerate the Pico within 5 seconds |
| 4 | HID interface not ready within 2 seconds after enumeration |
| 5 | Repeated HID report failure |

See the [project README](../key-pico-controller/README.md) for the exact timing
and build instructions.

## Bench test without a harness

For an XL profile, leave GP20 open and connect a jumper between:

```text
GP5 (physical pin 7)  ─────  GP14 (physical pin 19)
```

That is **A**: physical ribbon pins 6 and 16, logically ROW7/COL7.

For a cross-check, connect:

```text
GP4 (physical pin 6)  ─────  GP11 (physical pin 15)
```

That is **L**: physical ribbon pins 5 and 13, logically ROW0/COL0.

The connector's physical OUT/IN numbering runs opposite to the logical matrix:
logical ROW0 is OUT7 and logical COL0 is IN7. The old assumption that A was
GP4–GP11 was wrong; that pair is L.

> **Use GPIO numbers, not physical pin positions.** Pico physical pin 5 is
> GP3 and physical pin 14 is GP10; connecting those two produces **T**, not A.
> For A use **GP5 (physical pin 7)** and **GP14 (physical pin 19)**.

For uppercase A, add the modifier connection:

```text
GP21 (RSC, ribbon 9)  ─────  GP7 (SHIFT, ribbon 8)
```

together with `A` on GP5–GP14.

- CONTROL: `GP21` ↔ `GP4` (ribbon 9 ↔ 5)
- BREAK: `GP21` ↔ `GP0` (ribbon 9 ↔ 1)

## SHIFT, CONTROL and BREAK

On the real 800XL keyboard these are **not matrix cells**. They are separate
switches. The connector's pin 9 is labelled **RSC** and is their common; the
service data places SHIFT on pin 8, CONTROL on pin 5 and BREAK on pin 1.

The XL and XE adapters use the pairs below:

| Modifier | Ribbon test pair | Pico test pair |
|---|---|---|
| SHIFT | pin 9 ↔ pin 8 | GP21 ↔ GP7 |
| CONTROL | pin 9 ↔ pin 5 | GP21 ↔ GP4 |
| BREAK | pin 9 ↔ pin 1 | GP21 ↔ GP0 |

The three signal pins are also matrix row outputs, so the firmware briefly
stops driving them, pulls them up, drives RSC LOW, reads the modifiers, then
restores the row outputs. The XL and XE SHIFT, CONTROL and BREAK pairs have all
been confirmed on real hardware.


The Pico project has its own CMake configuration and build instructions in
[`key-pico-controller/README.md`](../key-pico-controller/README.md). The result
is:

```text
key_pico_controller.uf2
```

Copy it to the Pico in BOOTSEL mode, then plug the Pico into the Pi. It appears
as a normal USB keyboard.

## Limitations

- The XL and XE harnesses and key tables have been verified on real hardware.
- A Pico W works, but its built-in LED is on the wireless chip and the build
  needs the CYW43/PIO support described in the project README.
- The Pico adapter does not conflict with the 9-pin GPIO joystick ports or PWM
  audio, because it connects only by USB and uses no pins on the host Pi's
  40-pin GPIO header.

---

## The key matrix

The Pico scanner uses this logical matrix:

```text
        COL0    COL1    COL2    COL3    COL4      COL5      COL6    COL7
ROW0    L       J       ;       F1      F2        K         +       *
ROW1    O       -       P       U       RETURN    I         MINUS   =
ROW2    V       HELP    C       F3      F4        B         X       Z
ROW3    4       -       3       6       ESCAPE    5         2       1
ROW4    ,       SPACE   .       N       -         M         /       ATARI
ROW5    R       -       E       Y       TAB       T         W       Q
ROW6    9       -       0       7       BACKSPACE 8         <       >
ROW7    F       H       D       -       CAPS      G         S       A
```

`-` means no ordinary key at that intersection. SHIFT, CONTROL and BREAK are
**not** matrix cells on the real keyboard; they are separate switches.  The
logical matrix above is still used for the ordinary keys, with ROW0/COL0 at
the physical OUT7/IN7 end of the connector. F1–F4 are fitted only on the
1200XL; on a 600XL/800XL those intersections do nothing.

`ATARI` is the inverse-video key. `CAPS` is the Atari Caps key; Shift+Caps is the
CAPSLOCK code, exactly as on the machine.

> **Verify the matrix against the actual keyboard.** The table is the logical
> layout; different XL/XE keyboard revisions and connector pinouts can differ.
> Check continuity before assuming a key is on a particular row/column
> intersection.

---

## Troubleshooting

1. Check that the Pico enumerates as a USB keyboard. The LED should be steady on
   once enumeration succeeds.
2. If the LED blinks, decode the flash count with the table above.
3. Check the GP20 strap: open for XL, grounded for XE.
4. Confirm the wiring matches the selected XL or XE profile; the pin functions
   are not interchangeable.
5. Check that ribbon ground is connected to Pico ground.
6. Verify one row is driven LOW at a time and that no row/column is shorted.
7. Do not connect XE pin 1 (+5 V/LED) or pin 2 (LED) to the Pico.

See also [Troubleshooting](troubleshooting.md#the-pico-keyboard-adapter-does-not-work).

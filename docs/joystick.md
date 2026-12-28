# Joysticks and controllers

The emulator can feed its two Atari joystick ports from any of three interfaces:

- **two USB gamepads**, plugged into any USB port;
- **two real 9-pin Atari joysticks**, wired to the Raspberry Pi's GPIO header;
- **keys on the USB keyboard**, bound in usbkeys.cfg — a joystick made of keys.

One interface at a time. They would be competing for the same two ports, so
mixing them has no meaning and is not offered.

Which one is in use, and whether the two ports are swapped, is chosen in the OSD:
**F12 → Joysticks**. Both are also settings-file keys (`JOY_INTERFACE`,
`JOY_SWAP`), and both are described below.

An XL/XE has two controller ports, so that is what this project drives: `STICK(0)`
and `STICK(1)`. The core also has inputs 2 and 3 for the four ports an Atari 800
had; those are left unbound, and a game that reads them sees a released joystick
rather than a fault.

---

## The Joysticks screen

| Row | Values | Effect |
|---|---|---|
| Interface | `USB gamepads` / `9-pin GPIO ports` / `keyboard keys` | which controller feeds the two ports |
| Swap ports | `Off` / `On` | exchanges the two |

**Swapping applies immediately.** It is only a question of which controller the
platform layer finds in which port, so the menu re-binds the two and says
`Ports swapped` in its footer. With swapping off, gamepad 1 (or GPIO port 1)
drives `STICK(0)` and gamepad 2 (or port 2) drives `STICK(1)`; with it on, they
trade places. Note what that means with a single controller attached: swapping
moves *that* controller to the other Atari port.

**Changing the interface needs a restart** — the controllers are created before
the emulator runs, so the menu stores the choice and tells you to switch the Pi
off and on. The next start comes up with the interface you chose.

---

## Navigating the OSD with a joystick

A USB gamepad or a 9-pin joystick also drives the OSD while it is open:

| Controller | Menu |
|---|---|
| Up / Down / Left / Right | cursor keys |
| Fire | Enter |

Up and Down repeat like the keyboard arrows; Left and Right adjust the current
setting. The first controller that produces a fresh input owns the menu session,
so two pads cannot move the selection against each other. A control held while
the menu opens is ignored until it has been released once.

Every settings submenu opens with a **`..`** row first, already selected. Fire on
it returns to the main menu; Down reaches the first real setting.

The USB-keyboard joystick interface is not used as a menu source: its keys are
already handled by the keyboard driver, and feeding them in twice would double
every press. Joystick input is withheld from the emulated machine while the menu
is open.

---

## The keyboard as a joystick

Choose `keyboard keys` as the interface (**F12 → Joysticks → Interface**) and
the two Atari joysticks are driven by keys on the USB keyboard. Open **F12 →
Other options → Edit USB key bindings** and enter, for example:

```ini
U(NUM_8) = A(Joy1_Up)
U(NUM_4) = A(Joy1_Left)
U(NUM_5) = A(Joy1_Down)
U(NUM_6) = A(Joy1_Right)
U(NUM_0) = A(Joy1_Fire)
U(F11)   = A(Joy_OnOff)
```

The ten direction and fire names are `Joy1_Up`, `Joy1_Down`, `Joy1_Left`,
`Joy1_Right`, `Joy1_Fire` and the same for `Joy2`, which drives the second
Atari port. The separate `Joy_OnOff` action toggles between keyboard joystick
mode and normal keyboard mode; see
[Switching between keyboard and joystick mode](#switching-between-keyboard-and-joystick-mode).
All of them are listed with the rest of the Atari functions in
[the keyboard map](usbkeys.md).

Three things are worth knowing before using it:

- **Nothing is bound by default.** A direction works only if the file names it, so
  a keyboard that is also a joystick does not start steering the moment the
  interface is selected. Bind only what you need: with just `Joy1_Up` and
  `Joy1_Down` mapped, only those two directions exist.
- **A key bound to a joystick action stops typing while joystick mode is active.**
  The stroke has one meaning there, and it is the joystick; keyboard mode restores
  the normal keyboard meaning. Two or more keys bound to the same direction all
  work, and the same key may also be bound to a Shift or Control variant
  separately: `U(Shift+NUM_8) = A(Joy1_Up)` is a stroke of its own.
- **This interface needs the USB keyboard.** A real Atari keyboard on the Pico
  adapter is a USB keyboard, so it can be used as the joystick source.

The keys are read by a driver of their own, which listens to the same USB reports
as the keyboard. So the keyboard keeps working while the joystick does: a game
that asks for both — a typist's joystick, a racing game's steering keys — gets
both, as long as the bindings do not overlap.

### Switching between keyboard and joystick mode

With the keyboard joystick interface selected, bind a key to
`A(Joy_OnOff)` to toggle between:

- joystick mode, where the `Joy1_*` / `Joy2_*` bindings drive the Atari ports;
- keyboard mode, where those strokes behave as if their joystick bindings were
  not defined, so their normal keyboard functions work again.

For example:

```ini
U(F11) = A(Joy_OnOff)
```

Joystick mode is the default at power-on. The toggle takes effect once all keys
are released, and it is ignored while the OSD is open. The mode is runtime-only
and resets at power-on. For one second after a toggle, a white-on-dark popup
near the bottom of the display reads `Joystick mode On` or `Joystick mode Off`.

### Modifier keys as buttons

Shift, Ctrl and Alt (both left and right of each) can be bound like any other
joystick key:

```ini
U(Shift) = A(Joy2_Fire)
U(Ctrl)  = A(Joy1_Fire)
```

The modifier still qualifies other strokes. With both `U(Shift)=A(Joy2_Fire)`
and `U(Shift+NUM_8)=A(Joy1_Up)`, holding Shift and NUM_8 produces Up and Fire at
the same time. In keyboard mode these bindings are ignored and the modifiers
work as usual.

### Keyboard rollover and ghosting

A normal USB keyboard is a matrix of rows and columns, and most keyboards do not
put a diode on every key. Pressing three keys can therefore create a fourth,
phantom path through the matrix. The keyboard controller detects that and drops
one of the keys rather than reporting the phantom one.

This is a property of the keyboard, not of the emulator. Different keyboards have
different matrix layouts, so one may drop Fire on `Left + Down + Fire` while
another drops it on `Right + Down + Fire`. Two keys, including diagonals, are
normally fine; the problem appears when a third key completes the wrong rectangle.

The emulator receives only the six key usages in the USB HID report. When the
keyboard omits Fire, there is nothing left to read: the keyboard joystick driver
loops over all six reported keys and has no three-key limit of its own.

To work around it:

- bind Fire to a key in a different part of the keyboard matrix (trial and error
  is needed, because matrices differ);
- use a keyboard with N-key rollover or a genuine anti-ghosting zone;
- use a USB gamepad instead of the keyboard for directions and Fire;
- bind an alternative Fire key as well, if one of the two is outside the blocked
  combination.

Adding a software “hold Fire until released” latch is not a fix: if Fire
disappears while the directions stay held, the emulator cannot tell a blocked key
from a real release, and the result is stuck fire.

See [Troubleshooting](troubleshooting.md#a-keyboard-joystick-drops-fire-with-some-diagonals)
for how to confirm it with the keyboard on another machine or in a text editor.

---

## USB gamepads

Plug one in at any time, before or after power-on. **Two** are watched, and a
controller attached later is noticed without restarting. Unplugging one releases
whatever it was holding, and a different controller plugged into the same slot is
mapped afresh — the two are not assumed to be the same device.

### What gets mapped

| Controller | Atari |
|---|---|
| D-pad, and the left stick if it has one | The four directions |
| **A** / Cross, **B** / Circle | Fire |
| **X** / Square, **Y** / Triangle | Fire |
| **L1** / LB, **R1** / RB | Fire |
| **L2** / LT, **R2** / RT | Fire |
| **Start** | Fire |

Every button that could reasonably mean "fire" is accepted, because the Atari has
exactly one button and there is nothing else to map them to. A player should not
have to discover which of four buttons the emulator happens to want.

That table is what a **controller Circle has a driver for** gets. There the button
numbers are the ones Circle's own enum defines, so they mean specific physical
buttons. A controller Circle does *not* recognise — a generic "USB joystick"
adapter, for instance — reports its buttons in whatever order its HID descriptor
lists them, and then a number says nothing about which button it is. Those are
matched one at a time, from the measurements recorded in
[project progress](progress.md#8-usb-gamepads--where-this-stands): on such a pad
the measured directions and fire buttons work, and an unidentified button does
nothing rather than firing by accident.

The **Speedlink Competition Pro** reports as `ven40b-6533` (MOSIC USB 2A4K
GamePad). Its stick is on the first two axes and all four of its buttons are
fire. The Android variant (`ven79-181c`) has a best-effort mapping from the SDL
controller database; its four buttons are bits `0x1`, `0x2`, `0x8` and `0x10`.

The **8BitDo Pro 2 Wired for Xbox** is one of the named controllers: it presents
as an Xbox One pad (`2dc8-2000/2014/201e`) and uses Circle's Xbox One driver.
That driver needed its ID in the factory table, the LED-on/auth-done GIP init
packets that Linux sends, and acceptance of its 36-byte GIP reports; all three
are limited to the three 8BitDo IDs, so a genuine Xbox controller is unaffected.
The change is carried by a patch so a fresh source fetch keeps it.

On such a controller the D-pad and the left stick are read **together**: either
one steers, so a player can move between them without lifting off. A hat also
reports its diagonals, and a diagonal pushes both of the directions it lies
between.

### Analog sticks and the dead zone

An analog stick is read as a direction once it passes a quarter of its travel
from the centre. That is deliberately generous. A stick at rest is never exactly
centred and a controller's range is rarely symmetric, so a tighter threshold
would make the emulated joystick drift on its own — much worse than needing a
deliberate push.

### When a controller goes quiet

If no report arrives for a second, the controller is treated as released. Without
that, unplugging a controller mid-press would leave the emulated joystick stuck
in that direction, which is a state the player cannot correct without a reset.

### Unrecognised controllers

Circle understands the common controller families and normalises them. For a
controller it does not recognise, the raw buttons, axes and hat are still
reported, and this driver reads whichever of them the pad's own mapping says
carries each direction — which is why an unusual pad usually works even though
its name is unknown.

The log says which mapping a controller was given, once, when it is attached:

```
usbjoy: USB gamepad 1 attached (ven57e-2009): 21 buttons, 0 hats, 4 axes, map buttons (Circle driver)
```

### What the log says

A controller is named when it is attached and when it is removed — not while it
is being used:

```
usbjoy: USB gamepad 1 attached (ven57e-2009): 21 buttons, 0 hats, 4 axes, map buttons (Circle driver)
usbjoy: USB gamepad 1 removed
```

The attachment line names the controller's USB ID, what it reports, and the rule
that was chosen for it, which is enough to tell "not attached" from "attached but
the wrong buttons". Per-press direction and fire lines existed while the mapping
was being brought up; they were removed once every pad had been measured, because
one line per press is a card write per press in the middle of the frame loop.

---

## 9-pin joysticks on GPIO

An actual Atari joystick — or a Competition Pro, or a Tac-2 — wired to the
40-pin header. This is what the machine originally had, including the feel of a
real microswitched stick.

Select them with **F12 → Joysticks → Interface**, then switch the Pi off and on.

> **Read [the pin budget](#the-pin-budget) before wiring.** The 9-pin ports and
> the Pico keyboard adapter use different hardware, so they can be used at the
> same time: the Pico adapter takes no pins on the host Pi's 40-pin GPIO header
> and connects only by USB.

### How the port is wired

The Atari 9-pin controller port is about as simple as an interface gets. Inside
the joystick there are five switches — up, down, left, right and fire — and each
one, when closed, connects its pin on the port to the common ground on pin 8.
There is no matrix, no multiplexing and no power: the port is six wires, one per
switch plus ground.

| Atari 9-pin pin | Signal |
|---|---|
| 1 | Up |
| 2 | Down |
| 3 | Left |
| 4 | Right |
| 6 | Fire |
| 8 | Ground |
| 5 | Paddle potentiometer — **not connected** |
| 7 | +5 volts — **not connected** |
| 9 | Not connected |

> **Do not connect pin 7 to anything.** It carries five volts on the real
> machine, and a GPIO pin will not tolerate that. Only pins 1, 2, 3, 4, 6 and 8
> are used here.

Each switch goes between its GPIO pin and a ground pin. **No resistors are
needed**: the GPIO inputs use their internal pull-ups, so an open switch reads
HIGH and a closed one reads LOW.

### Pin assignment

Port 2 uses GPIO 17, 27, 22, 18 and 23; Port 1 uses GPIO 2/3 (I2C1) and
GPIO 14/15 (UART). Those buses must not be used while Port 1 is active, and the
serial logger stops producing output once the port is initialised.

**Port 1**

| Signal | BCM GPIO | Physical pin | Atari 9-pin pin |
|---|---|---|---|
| Up | GPIO 2 | 3 | 1 |
| Down | GPIO 3 | 5 | 2 |
| Left | GPIO 4 | 7 | 3 |
| Right | GPIO 14 | 8 | 4 |
| Fire | GPIO 15 | 10 | 6 |

GPIO 2/3 are I2C1 SDA/SCL and have fixed 1.8 kΩ pull-ups on the Pi board.  They
still read correctly as switch inputs: an open switch reads HIGH and a closed
one reads LOW.  GPIO 14/15 are UART TX/RX.

**Port 2**

| Signal | BCM GPIO | Physical pin | Atari 9-pin pin |
|---|---|---|---|
| Up | GPIO 17 | 11 | 1 |
| Down | GPIO 27 | 13 | 2 |
| Left | GPIO 22 | 15 | 3 |
| Right | GPIO 18 | 12 | 4 |
| Fire | GPIO 23 | 16 | 6 |

Port 2's pins are also PCM_CLK / GPIO 18; the current HDMI audio does not use it,
but PWM/I2S audio would.

**Ground** — any of pins 6, 9, 14, 20, 25, 30, 34, 39. Both ports' pin 8 go to
one of these.

### The pin budget

This is the constraint that shapes the whole design, so it is worth stating
plainly.

A 40-pin header does not have many usable GPIO pins: some are power and ground,
and GPIO 0 and 1 are reserved by the firmware. That leaves about 26. Two 9-pin
joystick ports need ten of them. The Pico keyboard adapter uses none, so the two
do not compete for pins.

| Keyboard | GPIO joysticks | USB gamepads |
|---|---|---|
| USB keyboard or Pico keyboard adapter | **yes**, both ports | yes |

### Both kinds at once

A USB gamepad and the GPIO ports can be used together, and when both are present
the USB gamepad takes the slot: it is the more informative of the two, and a port
silently overridden by a stick nobody is holding would be worse.

### What a GPIO joystick cannot do

There is no way to detect whether anything is plugged in. A joystick is a set of
switches with no electronics at all, so "present" can only mean "configured and
ready to be read". A port with nothing attached reads as centred with the button
open, which is exactly what an Atari with no joystick does — so an empty port
behaves correctly rather than needing to be detected.

There is also no debouncing, and none is wanted. The emulation core reads a
controller port once per frame and does its own edge detection on top, and a
joystick is read by a person's hand rather than by a fast scan. Debouncing here
would only make the controller feel unresponsive.

### Pi 5

On the Pi 5 the GPIO block lives behind the RP1 southbridge rather than being
part of the main SoC. The kernel checks that RP1 is up before configuring
anything; if it is not, each port reports that it did not initialise and the
emulator carries on without it. Every GPIO access on the Pi 5 is a round trip
over PCIe, but a controller read is five reads per frame, which is nothing.

---

## If a controller does not work

See [Troubleshooting](troubleshooting.md#a-joystick-or-gamepad-does-not-work).

# Atari XL/XE bare-metal emulator for Raspberry Pi

A complete Atari 8-bit home computer emulator that runs **directly on Raspberry Pi
hardware, without Linux**. You switch the Pi on and you are looking at an Atari.

It is built on two upstream projects:

| Component | Project | What it provides |
|---|---|---|
| Hardware access | [Circle](https://github.com/rsta2/circle) | Bare-metal drivers: framebuffer, audio, USB, SD card, GPIO, interrupts, timers |
| Emulation | [Atari800](https://github.com/atari800/atari800) | The emulated machine: 6502 CPU, ANTIC, GTIA, POKEY, PIA, SIO, memory, cartridges, cassettes |

The result is in the same spirit as [BMC64](https://github.com/randyrossi/bmc64)
(a bare-metal Commodore 64 for the Pi). The Atari800 sources and Circle library are used mostly 
unmodified.

## Example setup

A Pi 3 running the emulator in a custom-made case, with a compact USB keyboard,
a portable 15-inch monitor and a real 9-pin Atari joystick connected. The second
picture shows *Draconus* running.

![The portable emulator setup](docs/portable-setup.jpg)
*The complete setup: Pi 3, compact keyboard, 15-inch monitor and the real 9-pin
Atari joystick.*

![Game running on the portable setup](docs/portable-game.jpg)
*Game running on the emulator.*

---

## What it does

**Emulated machines**
- Atari XL (600XL / 800XL) and XE (65XE / 130XE)
- RAM configurations: 64 kB, 128 kB, 192 kB, 320 kB RAMBO XL, 320 kB Compy Shop, 576 kB and 1088 kB (1 MB)

**Display**
- PAL and NTSC, switchable while running
- Upscaled to 1280x720 by default; the resolution row cycles through 1920x1080,
  1280x720, 1024x768, 720x576 (576p) and 720x480 (480p) (fixed 1920x1080 on
  Pi 5)
- Original Atari aspect ratio preserved: the picture fills the screen height and
  is padded left and right with black rather than stretched to 16:9 — or, at the
  press of a menu key, scaled by an exact 2x, 3x or 4x for square, pixel-perfect
  output in a border (4x only where the display can hold 1344x960, i.e. 1080p)
- Cropping in the Screen menu: Off, or 8, 16, 20 or 24 lines removed from both
  the top and bottom of the Atari field. Cropping preserves pixel proportions
  and widens the native picture (10:7, 20:13, 8:5 or 5:3); the integer modes
  keep the full frame
- PAL colour blending and NTSC artifacting, selectable
- Scanlines: a dim band once per Atari line, switched on and off and set to
  85 %, 90 % or 95 % brightness from the menu while the machine runs

**Sound**
- Full POKEY emulation, mono or stereo (two POKEYs)
- Volume control from the OSD menu

**Storage**
- Up to four disk drives: ATR and XFD images **read and write**, plus read-only ATX/VAPI copy-protected disks
- Cartridges in CAR and ROM format
- Cassettes in CAS format, **read and write**, in both standard and turbo timing —
  a turbo tape is detected when it is inserted and needs a power cycle to switch
  the machine into the mode it requires
- Disk, cartridge and cassette images live on the **SD card** (`SD:/USERDATA`)
  by default, or on a **USB drive** after selecting `USB:` as the user
  directory; settings, snapshots and the OS ROM images live on the **SD card**

**Input**
- *Mode 1:* a USB keyboard, with the Atari console keys and cursor keys mapped on
- *Mode 2:* a real Atari keyboard through the **Pico USB adapter**, selected as
  **ATARI keyboard** under **Other options → Keyboard**, with the adapter
  presenting itself as a standard **ATARI keyboard**
- USB remapping through `usbkeys.cfg`, including the left, right and either-side
  Windows keys (`U(LWin)`, `U(RWin)`, `U(Win)`) and `U(Win+...)` combinations
- Emulator meta actions in `usbkeys.cfg`: quick save/load, volume up/down with
  an on-screen level popup, and direct opening of the Monitor, File Manager
  and Runtime Log (Escape from a shortcut-opened screen closes the OSD too)
- Two joystick ports, fed by **two USB gamepads**, by **two real 9-pin joysticks**
  on the GPIO header, or by **keys on the USB keyboard** bound in `usbkeys.cfg` —
  one interface at a time, chosen in the menu, and the two ports can be swapped
  from there without a restart

**Other**
- OSD menu (F12, or Shift+Help on an Atari keyboard), drawn in the Atari
  character set, with compact 12x12/8x8 variants for the narrow 480p/576p
  modes, and a power cycle for the cases a reset cannot fix
- **6502 Monitor** under **Machine and memory → Monitor**: registers, memory
  examine/deposit through the Atari's own map, disassembly, breakpoints,
  single-step, direct PC control, 128-command history, a source-file picker and
  text selection/copy/cut/paste for the assembler editor
- **Crash Monitor**: with `CRASH_ACTION=MONITOR`, an illegal CPU crash opcode
  or a diagnostic BRK stop (`CONTINUE_ON_BRK=0`) opens the 6502 Monitor at the
  faulting instruction instead of restarting or hanging
- **Machine-aware OSD brand**: the main header is `BM800XL` for Atari XL and
  `BM130XE` for Atari XE
- **MAC/65-compatible assembler** in the Monitor: a plain-text source editor
  that loads and saves source files from the active user volume, with automatic
  display line numbers, macros, conditionals and data directives; code is
  assembled directly into emulated memory
- Adaptive fill: if a frame cannot be drawn within its deadline, the picture is
  skipped rather than the emulation, and the skip is reported in the log
- Machine snapshots: save, save as new, load and erase
- All settings persisted on the SD card automatically

---

## Getting started: prepare an SD card

Nothing has to be built to run the emulator. The
[releases page](https://github.com/tomsiw/bm800xl/releases) carries two files:

| Asset | What it is |
|---|---|
| `BM800XL-sd.img.zip` | the card image, ready to write: partition table, FAT32 filesystem and all the files in one |
| `BM800XL-sd.zip` | the same files loose, for copying onto a card you formatted yourself (`BM800XL.zip` in older releases) |

### 1. Write the image (the short way)

Unpack `BM800XL-sd.img.zip` to get `BM800XL-sd.img`, a 256 MB image, and write it
to the card:

- **Raspberry Pi Imager**: *Choose OS → Use custom* → pick the `.img`. It also
  takes the `.zip` directly and unpacks it itself.
- **Rufus**: pick the file and answer **yes** to the "DD mode" prompt.
- **balenaEtcher**: either file works.

**There is nothing to format first**, and no FAT32 caveat in this path: the image
brings its own partition table and FAT32 filesystem, and writing it replaces
whatever was on the card. Any card of 256 MB or more will do, and everything below
that size is left unallocated. Media images live in `SD:/USERDATA` by default;
you can select a USB drive instead with **Other options → User directory**. If
you intend to keep many images in the SD-card directory, extend the partition
with a partition tool afterwards.

### 2. Or copy the files

This is the path to take if you would rather see what lands on the card, or if you
want a particular partition layout of your own. It is the only one that needs the
card prepared first.

**The card must be FAT32.** The Raspberry Pi firmware reads the files from a FAT
partition, so exFAT and NTFS cards will not boot — the screen simply stays dark.
Use one FAT32 partition, the first on the card, marked bootable.

Windows' own formatter refuses FAT32 on anything larger than 32 GB. For a bigger
card, create the partition with `diskpart` and then run `format /FS:FAT32`, or use
a tool such as Rufus, which will force it.

Unpack `BM800XL-sd.zip`. It contains a directory `SD-card-content/`, and it is
**the contents of that directory** that belong in the root of the card — not the
directory itself:

```
kernel8.img        kernel_2712.img    kernel8-rpi4.img
config.txt         cmdline.txt
bootcode.bin       start.elf   start4.elf   fixup.dat   fixup4.dat
bcm*.dtb           armstub8-rpi4.bin
ATARI/             ROMS/        USERDATA/
```

Three kernel images ship, and they are alternatives rather than additions: two of
them cover every supported model and the third is the Pi 4-only optimisation, so
copying them all means the card works in any board without a decision. The
firmware loads the one its model needs and ignores the others, and `config.txt` is
already set up for that — it needs no editing.

### 3. Supply the ROMs

The Atari OS, BASIC and 5200 ROM images are **copyrighted and not included**;
`ROMS/` ships empty on purpose, with a note listing what it wants. Add these to it
— in the image's case after writing the card, which Windows will mount as an
ordinary drive. Copy them in:

| File | Size | Needed for |
|---|---|---|
| `ATARIXL.ROM` | 16384 | XL/XE OS — **the one that matters**: without it there is no real machine |
| `ATARIOSA.ROM` | 10240 | Atari 800 OS rev. A |
| `ATARIOSB.ROM` | 10240 | Atari 800 OS rev. B |
| `ATARIBAS.ROM` | 8192 | Atari BASIC |
| `atari5200.rom` | 2048 | Atari 5200 BIOS |

The emulator matches each file by length and CRC32 against the core's table of
known images, and reports a file it cannot identify in the log. With no usable OS
ROM at all it falls back to **AltirraOS**, a free replacement compiled into the
kernel: it starts and runs, but it is not a genuine Atari OS.

Disk, cartridge and cassette images are *not* ROMs and are the user's own
collection. They live in `USERDATA/` at the card's root by default. Choosing
`USB:` under **User directory** switches the browser to a USB drive instead.

### 4. First-run options in the OSD

Press **F12** and open **Other options**. Two rows worth checking on a first run
are:

| Row | Values | What it does |
|---|---|---|
| **Static OSD** | On or Off | On, the default, draws the menu on an opaque panel over the frame already on screen and stops updating the picture behind it. Off puts the menu on a dimmed, live picture, which costs noticeably more compute power — useful on a Pi 4, usually left On on a Zero 2 W. |
| **User directory** | `SD:` (default) or `USB:` | `SD:` keeps disk, cartridge and cassette images on the card and offers **only** `SD:/USERDATA` to the file browser. `USB:` offers the whole USB drive. Media are never read from the rest of the card, because that part belongs to the emulator. |

The OSD saves each change immediately; there is no need to edit `settings.cfg`
by hand for these options. Machine type, RAM size, video, sound, volume and
joystick settings are in the same menu. The settings file remains available as
a reference in [Using the emulator](docs/using.md#the-settings-file).

### 5. Power on

Insert the card, plug in a USB keyboard, and switch the Pi on. Two logs on the
card, `ATARI/bootlog.txt` and `ATARI/runtimelog.txt`, say what happened if the
screen stays dark; see [Troubleshooting](docs/troubleshooting.md).

How to use the machine once it is running — the OSD menu and its keys, loading
disks, cartridges and tapes, the standard and turbo cassette modes, snapshots,
and the controls for every adjustable setting — is in
[Using the emulator](docs/using.md).

For a card built by hand, file by file, including which firmware files your model
needs, see [SD card setup](docs/sd-card-setup.md).

---

## Quick start

If you would rather build the emulator yourself, everything is compiled for 64-bit
(AArch64). **Three images cover every supported model**, and they can sit on one
SD card because the firmware picks between them by name:

```powershell
# kernel8.img - the general A53 build: Pi Zero 2 W, Pi 3, Pi 400
# (Pi 4 only if the [pi4] section is removed from config.txt)
pwsh -ExecutionPolicy Bypass -File scripts\build.ps1 -Profile kernel64

# kernel_2712.img - the Raspberry Pi 5
pwsh -ExecutionPolicy Bypass -File scripts\build.ps1 -Profile kernel64-pi5

# kernel8-rpi4.img - the A72 build selected by config64.txt on a Pi 4
pwsh -ExecutionPolicy Bypass -File scripts\build.ps1 -Profile kernel64-pi4

# confirm the images are sound and named for the right boards
pwsh -ExecutionPolicy Bypass -File scripts\verify.ps1
```

All three build to roughly 1 MiB each (the Pi 3 profile is about 1.05 MiB),
comfortably inside Circle's **2 MiB** kernel limit. Then follow
[Building](docs/building.md), or jump straight to
[docs/sd-card-setup.md](docs/sd-card-setup.md) if you already have the images.

---

## Supported models

`RASPPI` selects the compiler target **and** the boot filename, so it is what
decides which models an image can run on.

| Build profile | Image file | Runs on |
|---|---|---|
| `kernel64` | `kernel8.img` | Pi Zero 2 W, Pi 3, Pi 4, Pi 400, CM3/CM4 |
| `kernel64-pi5` | `kernel_2712.img` | Raspberry Pi 5 |
| `kernel64-pi4` | `kernel8-rpi4.img` | Pi 4, Pi 400, CM4 — Cortex-A72-optimised |

**Recommended:** build all three and copy all three images plus
`armstub8-rpi4.bin` to the SD card. With the stock `config64.txt`, the Pi 4
firmware selects `kernel8-rpi4.img`; the other boards select `kernel8.img` or
`kernel_2712.img`.

`kernel64-pi4` is the Cortex-A72 build. It is not optional when using the stock
`config64.txt` on a Pi 4, because that file names `kernel8-rpi4.img` in its
`[pi4]` section. It will not run on a Zero 2 W or Pi 3; to use the general
`kernel8.img` on a Pi 4 instead, remove the `[pi4]` `armstub` and `kernel` lines.

### Why a Pi 5 needs its own image

This is not a tuning difference, and it is worth understanding because the
symptom of getting it wrong is a blank screen.

The Pi 5's peripherals — GPIO, USB, the SD interface — do not hang off the SoC
the way they do on earlier models. They live behind the **RP1 southbridge**,
which is reached over PCIe. Circle compiles that support in only when
`RASPPI=5`; there are around 290 `RASPPI` conditionals in the library, covering
things as fundamental as which interrupt controller and which GPIO registers to
use.

So a `kernel8.img` built for `RASPPI=3` contains no RP1 code at all, and on a Pi 5
it would address the BCM2711 peripherals that are not there. Circle's own
documentation is explicit that the Pi 5 image *"has the name kernel_2712.img"* and
lists the extra files it needs. Hence the separate build.

### A single kernel, as far as the firmware is concerned

The Pi 5 firmware looks for `kernel_2712.img` first and `kernel8.img` on every
other model. The Pi 4 section of `config64.txt` selects `kernel8-rpi4.img`.
Put the images on the card and nothing needs configuring: the right one is
loaded without you choosing.

There is no 32-bit build. Every supported model has a 64-bit core, and the Pi 5
can only run AArch64, so an AArch32 image would add a second toolchain and a
second set of build products to cover no model that the 64-bit one does not.

---

## Documentation

| Document | Contents |
|---|---|
| [Building](docs/building.md) | Toolchain, commands, what each build step produces, how to verify an image |
| [SD card setup](docs/sd-card-setup.md) | Exactly which files go where, and the `config.txt` needed |
| [Using the emulator](docs/using.md) | OSD menu, settings file, snapshots, disk and cassette handling |
| [The 6502 Monitor](docs/monitor.md) | Monitor commands, breakpoints, memory rules, assembler syntax and source editor |
| [Keyboard: USB](docs/keyboard-usb.md) | Complete USB key to Atari key mapping |
| [Keyboard: a real Atari keyboard](docs/keyboard-atari.md) | Pico USB adapter wiring and build |
| [Joysticks](docs/joystick.md) | USB gamepads, and 9-pin Atari joysticks on GPIO |
| [Architecture](docs/architecture.md) | How the pieces fit together, for anyone modifying it |
| [Atari800 integration](docs/atari800-integration.md) | How the core is configured and the changes made to it |
| [Troubleshooting](docs/troubleshooting.md) | What to do when there is no picture, no sound, or no disk |
| [Progress](docs/progress.md) | The working ledger: what was changed and why, measured results, known limitations, what has been tested |
| [Backlog](docs/backlog.md) | Planned work that is waiting on hardware or a decision |

Two longer reference documents are also kept here. They are working notes rather
than manuals, but they record the API details the port depends on, each cited to
the exact upstream file and line:

| Reference | Contents |
|---|---|
| [Circle API guide](docs/circle-implementation-guide.md) | Verified behaviour of this Circle revision: models, boot filenames, framebuffer, sound, USB, FatFs, GPIO, timing — including what could *not* be established from the sources |
| [Atari800 core analysis](docs/atari800-libatari800-baremetal-integration.md) | The emulation core's integration surface: platform contract, source list, runtime configuration, screen and audio formats, save states |

---

## Repository layout

```
Makefile.core        Builds the Atari800 core + this project's platform layer
                     into build/lib/libatari800.a
Makefile.app         Links the kernel image, driven by Circle's own Rules.mk
Makefile.probe       The same for the USB/gamepad probe kernels in probe/
scripts/
  env.ps1            Toolchain paths and profiles (edit here if your tools differ)
  build.ps1          Builds the core, Circle and the image; cleans on target change
  build.bat          One-line wrapper that runs build.ps1 from cmd.exe
  build-armstub.ps1  Builds Circle's Pi 4 ARM stub (armstub8-rpi4.bin)
  build-probe.ps1    Builds the bring-up probes in probe/
  build-diagnostic.ps1
                     Builds a kernel that reports stage colours on screen
  bootlog_test.c     Stand-alone test of the boot log's ring buffer
  asm6502_test.cpp   Host test of the Monitor assembler and disassembler
  monitor_command_test.cpp
                     Host test of Monitor command-line splitting
  monitor_history_test.cpp
                     Host test of Monitor command history
  monitor_debug_test.c
                     Host test of Monitor breakpoint/single-step state
  fetch-firmware.ps1 Downloads the Raspberry Pi boot firmware for the SD card
  verify.ps1         Checks each image's AArch64 type, entry point, name and size
  fetch-sources.ps1  Fetches the pinned upstream revisions and applies the patches
patches/
  atari800-statesav-size.patch
                    Save-state buffer size override, with the reason
  atari800-monitor-core.patch
                    Monitor debug CPU loop and its upstream hooks
probe/               Bring-up kernels: USB keyboard, gamepad, display, timing
docs/                The manual and the reference notes listed above
key-pico-controller/ Pico USB HID adapter for a real Atari keyboard
src/
  kernel.cpp/.h      Main application: bring-up order and the frame loop
  main.cpp           Circle entry point
  main_probe.cpp     Same, for the probe kernels
  bootlog.cpp/.h     Boot log, stage colours and the runtime log file
  core/config.h      The Atari800 core's build configuration (replaces autoconf)
  port/              The platform layer: everything the core calls out to
    atari_port.h       The interface the rest of the kernel uses
    platform.c         Platform hooks, machine configuration, snapshots
    sound_bridge.c     POKEY output to the audio device
    audio_out.h        The audio device interface the port uses
    host_services.h    What the port needs from the kernel
    vfs.c/.h           The file system the core sees (over FatFs)
    ui_stub.c          Headless stand-in for the core's own menu
  video/             Framebuffer, scaling, and the drawing primitives
  audio/             The Circle sound device
  input/             USB keyboard, USB gamepads, GPIO joysticks
  storage/           SD card and USB file access
  config/            Settings persistence
  osd/               The on-screen menu and its font
  monitor/           The 6502 Monitor, its assembler and disassembler
external/
  circle/            Circle, unmodified (revision recorded in SOURCES.txt)
  atari800/          Atari800, with the documented integration changes
  SOURCES.txt        Pinned upstream revisions and their SHA-256 checksums
ROMS/                The OS ROM images to copy onto the SD card (not in git)
```

---

## What has and has not been tested

This matters, so it is stated plainly rather than buried.

**Verified in this repository (build-time):**

- All kernel images build cleanly and link as AArch64
  (`aarch64-none-elf`); the Pi 3 profile is about 1.05 MiB.
- `scripts/verify.ps1` confirms each image is ELF64/AArch64, has its entry point
  at 0x80000, contains `_start`, carries the filename the firmware looks for on
  that board, and that its `.bss` ends before Circle's 2 MiB kernel region.
- Every module compiles warning-free, including with Circle's own flags
  (`-nostdinc++`, `-fno-exceptions`, `-fno-rtti`, `-std=c++17`).
- The `audio_sink_t` contract, the keyboard interface and the VTAB/VFS redirection
  were each checked against the real upstream headers.

The Monitor's assembler/disassembler has been exercised by a host-side test
harness, and its debugger state transitions have been host-tested. The OSD
walkthrough has been exercised on hardware; the 1.3.6 layout, command and editor
fixes from that pass plus the 1.3.7-1.4.1 debugger, logging, help, command
parsing, listing, deposit, history, assembler-error, machine-label and
Windows-key, meta-action, source-file, source-picker, editor-cursor,
editor-clipboard, F5 auto-save and routing fixes, crash-Monitor and Atari800
7.3.3 changes, the 480p/576p modes, compact OSD, Cropping, the crop row
alignment fix and the 12x12 glyph sampling changes await a second confirmation.

**Verified on hardware (Raspberry Pi 400, 720p, HDMI):**

- It boots to BASIC, and the emulated machine runs.
- Video output at the correct aspect ratio with side bars.
- USB keyboard; the on-screen menu opens, navigates and closes.
- USB gamepads — a generic pad and a Switch Pro — attached before power-on and
  while running, with unplug, re-plug and swap.
- Mounting disk images, cartridges and cassettes from USB storage, and running
  them; ejecting and re-mounting; visiting the menu with an image loaded and
  cold-resetting afterwards.
- All settings are applied at startup and persist across a power cycle —
  machine type, RAM size (64/128/192/320/576/1088 kB), video standard, and the rest.
- The crash marker ejects all media and restores machine defaults on the next
  boot, so a bad image cannot trap the machine in a crash loop.
- **Sound over HDMI**, at the correct pitch.
- **Frame rate: 49.8 fps against the 50 fps target.** The emulation costs about
  1.5 ms per frame and the picture fill a few milliseconds, so the frame has room
  to spare. Two earlier faults are worth naming because they were the whole
  reason for the low rates: the renderer once wrote the framebuffer one pixel at
  a time into memory the ARM cannot cache (30 fps), and the scaler once walked
  destination pixels and chased three dependent loads for each of them (18 ms of
  a 20 ms frame on a Zero 2 W). Both are fixed; `e2773e4` is the second.
- **OSD**: opening and closing, navigation with the USB keyboard, and the
  power cycle that is the only way out of a cold reset that inherited a console
  key mask from the software that ran before it.
- **Disk write-back**: an ATR mounted read/write is genuinely writable, and its
  mode can be changed while it stays inserted.

**Verified on hardware (Raspberry Pi Zero 2 W, 720p, HDMI, no audio on the display):**

- It boots to BASIC and runs at **49.8 fps in PAL and 59.9 fps in NTSC**, using
  the `kernel64` image (`kernel8.img`), with **no picture skipped**. The same
  board used to skip every second picture in PAL and could only reach 56 fps in
  NTSC, with visible flicker; the picture fill cost 17.9 ms and now costs 4.8 ms,
  so the adaptive fill skip is in the code but no longer fires.
- Boot reaches the first frame in about 6.6 s: 4.1 s of firmware (before any of
  this project's code runs), 0.4 s of Circle's own init, and the rest storage,
  core start-up and the first picture.
- The USB keyboard works **connected directly**. Through a USB hub it is not
  enumerated — see below.

**Verified on hardware (the same image, five boards):**

`kernel8.img` — the `kernel64` build — runs on a **Zero 2 W, a 3B, a 3B+, a 4 and
a 400**, at **720p or 1080p**, and works on all of them: it boots to BASIC, the
picture is correct, the keyboard and menu work, and images load and play.  The two
lists above are what was exercised in detail on the boards used for the feature
work; on the others the check was that the machine runs and is playable.

The original RAM configurations -- 64 / 128 / 192 / 320 (RAMBO) / 320 (Compy Shop)
kB -- and both video standards, PAL and NTSC, were exercised across these boards.
The 576 kB and 1088 kB modes use the same core bank-switching support but have not
yet been hardware-verified.

The scanline renderer was measured on a **3B+ at 1080p**: the fill is 7.3 ms with
the effect off and 14.4 ms with it on, and a frame lands at 19.6-19.7 ms either
way, so scanlines leave very little room there but fit at 720p and 2x.  The frame
rate was not separately measured on the 3B (non-plus), so what is claimed for it
is that it works, not how much room it has.  The A72-optimised build
(`kernel8-rpi4.img`) has been run on the 4 / 400 class as well and works.

The **8BitDo Pro 2 Wired for Xbox** was checked on a Pi 3: it attaches through
Circle's Xbox One driver and its controls reach the Atari.  The support is one
permitted Circle patch; the ledger records why it was needed and its scope.

**Verified on hardware (Raspberry Pi 5 and Pi 500, 1080p, HDMI):**

- Both boot to BASIC with `kernel_2712.img`.
- HDMI video and HDMI audio work.
- USB keyboard and USB gamepads work.
- Frame cost is about 3.7 ms, of which roughly 0.4 ms is emulation and 3.3 ms
  drawing.
- The OSD is steady at idle, during cursor navigation and with popup messages.
  Pi 5 and Pi 500 use a separate composition buffer and copy the finished frame
  to the display; they do not use virtual-offset page flipping.

### A USB hub is not enumerated on the Zero 2 W

A keyboard plugged **directly** into the Zero 2 W works. The same keyboard behind
a USB hub does not, and worse, it used to stop the machine before the first
frame: Circle's plug-and-play enumeration found a device it could not read a
descriptor from (`usbdev0-1: Cannot get device descriptor (short)`) and retried
it without returning.

That enumeration is no longer driven during start-up — it is left to the frame
loop, where a bad device costs frames rather than the boot — so a hub no longer
prevents the machine from starting. It still does not deliver its keyboard.

This was confirmed with Circle's own `sample/08-usbkeyboard`, unmodified, which
shows the same behaviour with none of this project's code involved. It is a
limitation of Circle's USB stack on BCM2837, not of the emulator. If a hub is
needed, use one that enumerates correctly on this board, or connect the keyboard
directly.

### HDMI audio requires the HDMI0 port

The firmware only enables HDMI audio packets on **HDMI0**. Video works on both
ports, so a machine can look perfectly normal while the sound device refuses to
start with `Requires HDMI display with audio support` — a statement about the
port, not about the display.

On the Pi 400 used for testing, HDMI0 turned out to be the port **second from
the power connector**, not the nearest one. Circle's own `sample/34-sounddevices`
is the quickest way to identify which port is which on a given board: it plays a
tone and prints its progress, with no emulator involved.

`hdmi_force_edid_audio=1` is set in `config.txt` for displays whose EDID does not
advertise audio clearly. It is harmless on a display without speakers.


---

## Licence

This project's own code — `src/`, `scripts/`, `docs/`, `patches/` and the
Makefiles — is released under the **MIT licence**; see [`LICENSE`](LICENSE).

It builds against two upstream projects that are not MIT and are vendored under
`external/` so that the build is reproducible. They keep their own licences:

| Component | Licence |
|---|---|
| Circle | GNU General Public License **version 3** (`external/circle/LICENSE`) |
| Atari800 | GNU General Public License **version 2 or later** (`external/atari800/COPYING`) |
| FatFs (inside Circle) | permissive, ChaN's terms (`external/circle/addon/fatfs/LICENSE.txt`) |

That distinction matters for a **binary**. The kernel links Circle and Atari800
into one image, so a distributed image is a combined work under the GPL version 3
— with the GPL's obligations, including making the corresponding source
available. MIT applies to this project's source as published; it cannot and does
not relicense the components it links. Atari800's "or later" clause is what makes
the combination lawful: GPLv2-only code could not be merged with Circle's GPLv3.

Atari OS ROM images are **not** part of this repository — `ROMS/` is excluded from
version control and the images must be supplied by whoever runs the emulator.
The OSD font in `src/osd/atari_font.cpp` is a different matter: its shapes were
extracted from an XL/XE OS image and are compiled in as data, so they are
distributed here even though the ROM is not. They are Atari's glyph designs. If
that is a concern for your redistribution, the font is the one piece to replace.

Atari, Atari 800, Atari XL and Atari XE are trademarks of Atari Interactive,
Inc. This project is not affiliated with or endorsed by Atari.

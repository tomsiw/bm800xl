# Project progress

A bare-metal Atari XL/XE emulator for the Raspberry Pi, cross-compiled on Windows.
Circle provides the hardware layer; Atari800 provides the emulation core; this
project is the seam between them.

This document records where the project stands, what has been established by
measurement rather than assumption, and what to do next. It is written to be read
cold, without the history that produced it.

**Last updated:** 1 January 2027, at version **1.4.2** following `b485420`.
The tree also records the 1.1.9 fill-path cleanup and the 1.1.10 RAM
profiles described below.
The Atari800 core is **7.3.3** (`ATARI800_7_3_3`), which includes the
7.3.2 zeropage-indirect pointer-wrap fix and the 7.3.3 XEGS 64 KB cartridge
write fix, plus the turbo/VBL and state-file diagnostic fixes. The project
title banner is unchanged; the package version string in `src/core/config.h`
identifies the 7.3.3 core.

The emulator runs on Pi Zero 2 W, Pi 3, Pi 4/400, Pi 5 and Pi 500. It has
four disk drives over ATR/XFD (read/write) and ATX/VAPI (read-only), XEX loading from the Disk drives screen, CAR
and ROM cartridges, CAS cassettes with standard/turbo detection and a rewind
prompt, a two-panel file manager, snapshots, USB/Pico keyboard input, USB,
GPIO and keyboard joystick modes, selectable HDMI/jack/both audio output, and a
native 6502 Monitor with disassembler, breakpoints, stepping and a MAC/65-syntax
assembler.
RAM configurations are 64, 128, 192, 320 (RAMBO XL or Compy Shop), 576 and
1088 kB; the last two are ordinary XE memory expansions, not Ultimate 1MB.
The build and verification scripts refuse a kernel that does not fit in Circle's
2 MB region.

Display support is resolution-aware. The menu chooses 1280x720 (default),
1024x768, 1920x1080, 720x480 or 720x576 on Pi 3/4; Pi 5 and Pi 500 are fixed at
1920x1080 because their Circle firmware framebuffer cannot change the HDMI
mode. The OSD uses generated 16x16, 24x24 or 32x32 Atari-character glyph
families, with all layout dimensions scaled to match, and the panel is centred
in the picture. Firmware 480p/576p framebuffers are too narrow for the 16x16
panel, so they use generated 12x12 glyphs (or 8x8 when even that will not fit)
and may draw the compact panel over the side borders. The Screen menu's
Cropping setting can remove 8, 16, 20 or 24 rows from each edge of the native
picture. It keeps the source pixels' proportions by widening the picture to
10:7, 20:13, 8:5 or 5:3, and the integer scales ignore it. The
transparent-background tint is fused into `FillScreen`; stable OSD backgrounds
skip idle timed redraws. The runtime log carries the 30-second `stats` line
with the frame budget, skip count when there was one, and OSD open/close.
See the record below for the older measurements and the corrections they need.

---

## 1. Status at a glance

| Area | State |
|---|---|
| Video | 1280x720 (default), 1024x768, 1920x1080, 720x480 or 720x576 on Pi 3/4; 4:3 picture plus exact 2x/3x/4x integer modes; Pi 5/500 fixed at 1920x1080 |
| Frame rate, Pi 400 | **49.8 fps** against a 50 fps target |
| Frame rate, Pi Zero 2 W | **49.8 fps PAL, 59.9 fps NTSC**, no picture skipped — the primary target, verified |
| RAM | 64, 128, 192, 320 (RAMBO XL), 320 (Compy Shop), 576 or 1088 kB; 576/1088 still need hardware verification |
| Sound | HDMI, 3.5 mm jack or both selectable; volume applies live; stereo needs a restart; output is muted while the OSD is open |
| Disk / cartridge / cassette | ATR/XFD read-write and empty-disk creation; ATX/VAPI copy-protected disks read-only; XEX loading from Disk drives; CAR/ROM cartridges; CAS read/write with standard/turbo detection and rewind prompt; media from USB or `SD:/USERDATA` |
| File manager | two-panel copy/move/delete browser for `SD:/USERDATA` and USB; directory creation, progress and cancellation, ATR browsing, uppercase name input, rename, per-panel filter, read-only text/binary viewer, one-line footer and H help |
| Keyboard | USB verified direct; `usbkeys.cfg` remapping verified; Pico ATARI-keyboard adapter; keyboard joystick mode; hub unsupported on Zero 2 W |
| Snapshots | save, save-as-new, load and erase **verified on hardware** |
| OSD menu | opens, navigates, applies settings; 16x16/24x24/32x32 Atari-character font variants selected by display size, with compact 12x12/8x8 variants for 720-pixel-wide modes; scaled layout; warm reset, cold reset and power cycle; no flicker; stable backgrounds skip idle redraws |
| 6502 Monitor | OSD console with mapped-memory examine/deposit, CPU registers, disassembly, eight breakpoints, single-step, direct PC control and 128-command history; `CRASH_ACTION=MONITOR` opens it at an illegal/CIM opcode or a diagnostic BRK; MAC/65-syntax source editor/assembler with plain-text includes, 256 KiB source-file load/save, a Ctrl+L source-file picker, selection/copy/cut/paste and F5 saving named modified sources. Build and host logic tests pass; first hardware walkthrough done, 1.3.6-1.3.28 changes awaiting confirmation |
| Activity LED | lit while the machine runs, dark while a file is read or written, 1 Hz blink after a failure; replaces the SD driver's per-transfer blinking |
| Pixel scaling | 4:3 aspect fit, or exact 2x/3x in a border, chosen in the menu and applied live; 2x costs under half the fill, 3x at 1080p costs what 720p 4:3 used to; 4x (1344x960) is offered only where it fits, i.e. 1080p |
| Cropping | Off / 8 / 16 / 20 / 24 lines from both top and bottom, applied live; pixel proportions preserved by widening the native picture (4:3, 10:7, 20:13, 8:5 or 5:3); the 2x/3x/4x modes ignore it; OSD font choice is unchanged |
| Scanlines | off/on and the 85/90/95 % factor, both applied live; the dim band repeats once per upscaled Atari line; at 1080p 4:3 the fill is 7.4 ms off and 7.8 ms on, so the effect is nearly free; also free at 2x and 720p |
| Boot to first frame | ~6.6 s on Zero 2 W, ~7 s on Pi 400 |
| USB gamepads | resolver, hot plug and both pad kinds **verified on hardware** — see section 8 |
| Joystick ports | two inputs (`STICK(0)`, `STICK(1)`); one interface at a time, chosen in the OSD as USB gamepads, the two 9-pin GPIO ports, or keys on the USB keyboard (`Joy1_Up` .. `Joy2_Fire` in `usbkeys.cfg`, nothing bound by default), with the ports swappable live; the 9-pin path and keyboard joystick are verified on hardware |
| Pi 3, Pi 4 / 400 | `kernel8.img` runs on a Zero 2 W, 3B, 3B+, 4 and 400 at 720p or 1080p, and so does the A72 build on the 4 / 400; the new 480p/576p modes await hardware confirmation |
| Pi 5 / Pi 500 | `kernel_2712.img` verified at 1080p: HDMI video and audio, USB keyboard and gamepads, and a steady OSD using a separate composition buffer. Resolution is locked to 1080p because Circle's Pi 5 firmware framebuffer cannot change the HDMI mode. |

---

## 2. Architecture

```
src/
  kernel.cpp/.h        CAtariKernel: boot stages, frame loop, settings apply
  bootlog.cpp/.h       buffered start-up log, written to SD once mounted
  main.cpp             entry point
  audio/audio_out.cpp  HDMI/jack/both audio device
  video/video_out.cpp  framebuffer, scaler, fused tint, OSD drawing primitives
  input/               USB keyboard, Pico keyboard, USB/GPIO/keyboard joystick, keymap
  osd/                 menu, shared chrome, file manager, generated Atari fonts
  port/                the C seam: platform.c, sound_bridge.c, vfs.c, atari_port.h
  storage/             FatFs volumes ("SD:", "USB:"), ATR/XFD image tools, ATX read-only via core
  update/updater.cpp   USB update staging and replacement
external/
  circle/              GPLv3; carries the small 8BitDo/Xbox and GetLastReport patches
  atari800/            one permitted patch: STATESAV_MAX_SIZE
probe/gamepad/         standalone USB gamepad probe (section 8)
Makefile.probe         builds the probe; links Circle + SDCard + FatFs only
```

Build profiles (`scripts/build.ps1`):

| Profile | Image | Target |
|---|---|---|
| `kernel64` | `kernel8.img` | **Pi Zero 2 W**, Pi 3, Pi 4 (RASPPI=3) |
| `kernel64-pi4` | `kernel8-rpi4.img` | Pi 4 / 400, tuned for Cortex-A72 |
| `kernel64-pi5` | `kernel_2712.img` | Pi 5 |

```
pwsh -ExecutionPolicy Bypass -File scripts\build.ps1 -Profile kernel64-pi4
```

Switching profiles rebuilds Circle for that RASPPI; the script enforces it.

The probe:

```
make -f Makefile.probe AARCH=64 RASPPI=4 PREFIX=aarch64-none-elf- \
     CIRCLEHOME=<abs>/external/circle OUT=<abs>/build/probe
```

---

## 3. Measured results

### Frame cost, Pi 400 (the measurement that drove the video work)

Before:

```
emulate 1530 us, fill 31148 us, menu 0, present 261, total 32940   (~30 fps)
```

After the renderer fix:

```
emulate 14454 us, fill 5547 us, menu 0, present 0, total 20005     (49.8 fps)
```

`emulate` here includes the frame pacer's idle wait; the true emulation cost is
about **1.5 ms**.

The separate frame-cost line has since been removed from the kernel: it answered
its question. Since `8f79f42` the 30-second `stats` line carries the same split --
`frame` (the work: emulation + fill + OSD) and `pace` (the sleep to the deadline) --
so these numbers can be read without a special build. The figures above are still
the ones the renderer work was judged by, and they are worth keeping:

### Fill cost, Zero 2 W (temporary measurement, `e2773e4`)

The fill was split into its two halves to decide where to optimise:

```
before:  stage 16,383 us   copy 1,516 us   (fill 17.9 ms of a 20 ms frame)
after:   stage  3,305 us   copy 1,490 us   (fill  4.8 ms)
```

`stage` is the scaling loop, `copy` is the write into the un-cacheable
framebuffer. The copy was expected to dominate and did not: 1.38 MB at 920 MB/s
is 1.5 ms, so nothing was wrong with the framebuffer path and a DMA engine would
have optimised 8% of the cost. The scaling loop was the whole story, and it was
slow for a structural reason — three dependent loads per *destination* pixel on
an in-order core.

Rewriting it to walk the *source* and write each pixel's run of two or three
destinations, plus scaling each source row once instead of three times, cut it
five-fold. The effect on the machine:

| | before | after |
|---|---|---|
| PAL, Zero 2 W | 49.2–49.8 fps, ~half the pictures skipped | **49.8 fps, nothing skipped** |
| NTSC, Zero 2 W | 56.0 fps against 60, visible flicker | **59.9 fps, nothing skipped** |

The adaptive skip is still there, but it is a safety net now rather than the
normal state of the machine.


### Scanlines, Pi 3B+ at 1080p (`e540f93`)

| Mode | emulation | fill | work | pace | period |
|---|---|---|---|---|---|
| 4:3, scanlines off | 2.2 | 7.3 | 9.5 | 10.1 | 19.6 ms |
| 4:3, scanlines on | 2.2 | 14.4 | 16.6 | 3.1 | 19.7 ms |
| 2x, scanlines on | 2.2 | 8.2 | 10.4 | ~9 | ~20 ms |

`work` is emulation + fill; `period` is work + pace. The `2x` row is approximate
because its figures were read to the nearest millisecond. Scanlines roughly double
the fill at 1080p 4:3, which leaves almost no pace there; those windows logged one
skipped picture in three, while the 720p and `2x` cases fit comfortably.
`emulation` stayed at 2.2 ms throughout.

### Scanlines after the dark palette

Measured at 1080p 4:3 after the dark-palette renderer; the table above is the
renderer it replaced.

| Mode | emulation | fill | work | pace | period |
|---|---|---|---|---|---|
| 4:3, scanlines off | 2.2 | 7.4 | 9.6 | 10.1 | 19.7 ms |
| 4:3, scanlines on | 2.3 | 7.8 | 10.1 | 9.7 | 19.8 ms |

The fill drops from 14.4 ms on to 7.8 ms, and the one skipped picture the old
renderer logged is gone.  `work` is emulation + fill; `period` is work + pace,
rounded to the nearest tenth.  The four aspects and both `STATIC_OSD` settings
were checked; the integer scales and 720p remain cheap.

### USB gamepad cost in the measured frame (Pi 3B+, 1080p 4:3)

A controller attached is not free, and its cost is not specific to the renderer:

| | emulation | fill | work |
|---|---|---|---|
| no USB gamepad | 2.1 ms | 7.3 ms | 9.4 ms |
| USB gamepad attached | 2.2 ms | 7.7 ms | 9.9 ms |

The emulation and fill timers are wall-clock intervals. A connected gamepad
keeps Circle's asynchronous HID interrupt-in request active, so USB interrupt
handling, report decoding, the gamepad status handler and request resubmission
are charged to whichever phase is running. Since fill occupies most of the frame,
most of the roughly 0.5 ms interrupt cost lands there; the fill algorithm itself
did not slow down. The per-frame `GetDirections`/`GetTrigger` state copies are a
much smaller second cost. Comparison runs should either unplug the controller or
keep the same controller attached throughout.

### Fill-path cleanup in 1.1.9

Two unconditional initializers in `FillScreen` were removed. `Palette565Dim`
was zeroed (512 bytes) every frame even when scanlines were off, and `bDark`
was zeroed for every source row; both are only read after the scanline code has
initialized them. This is a small safe saving, not a claimed large improvement;
the fill measurements above predate it. The fused transparent tint and the
compile-time normal/tinted `FillScreen` specializations from 1.1.6 remain.

### Boot breakdown, Zero 2 W

```
4079 ms  firmware + Circle's init   (of which Circle's own init is 401 ms)
+~600 ms SD, mounts, settings
+~120 ms framebuffer, sound, core
+~370 ms first frame
= ~6.6 s to the first picture
```

`config.txt` trimming outside this repository (initial_turbo, arm_boost, gpu_mem,
fewer overlays) recovered about **1.5 s** of firmware time on the Pi 400.

`boot timing:` is logged on every boot by reading `CNTPCT_EL0`/`CNTFRQ_EL0`
directly, because Circle's `CTimer` does not yet exist when the interesting part
happens.

### Audio

```
audio: opened 44100 Hz, 1 channel(s), 2-byte samples, 885 frames per video frame
```

885 = `ceil(44100 / 49.86)`: one video frame of audio, which is what
`PLATFORM_SoundAvailable()` must report.

---

## 4. Defects found and fixed

Each entry is a root cause, not a change list. Several cost days and are recorded
here so they are not rediscovered. A row marked *(this commit)* is the commit that
carries this table; a commit cannot name its own hash.

| Commit | Defect | Root cause |
|---|---|---|
| `579c092` | 30 fps; OSD flicker | `FillScreen` and `DimRect` wrote the framebuffer one pixel at a time. The framebuffer is not cacheable from the ARM, so every store was a bus transaction: 31 ms per frame in the scaler, 69 ms in the menu dim. Fixed by staging each row in cached memory and copying with `memcpy`. |
| `1bb226e` | sound distorted beyond recognition | `CAtariAudioDevice` overrode `GetChunk()`, which bypasses `GetChunkInternal()` — the only place IEC958 subframe framing (control bits, parity, preamble) is inserted. The DMA was fed raw PCM where S/PDIF was expected. Fixed by removing the override and using Circle's queue via `Write()`. |
| `72b2004` | dead code | the ring buffer became unused; removed |
| `f4a3323` | sound late after using the OSD | the pacer repaid lateness by running frames back to back (only giving up past 200 ms). Each catch-up frame generated 20 ms of audio in no wall-clock time, filling the output queue permanently. Fixed by resynchronising whenever late. |
| `f4a3323` | cartridge restarted on closing the OSD | `ATARI_MountCartridge()` always defers a cold start; the boot-time mount set the flag and nothing cleared it, so the first menu close reset the machine. |
| `a585699` | text console at start-up | removed; it allocated its own framebuffer and was replaced by the emulator's |
| `a585699` | `stereo change deferred (0 -> 1 channels)` on every boot | compared against a static that was only written on the path where this project opens the sink; the core opens it first. Now reads `Sound_out.channels`. |
| `1ed3886` | volume changes did nothing until sound was toggled | `POKEYSND_SetVolume()` only sets a variable; the mixer copies it into gain tables at init (`mzpokeysnd.c`). Fixed by calling `POKEYSND_DoInit()` — no device reopen, which matters because reopening the HDMI sink hangs. |
| `dc94dd0` | Zero 2 W: black screen, no log | `CTimer::GetClockTicks()` used as a clock *frequency* in the keyboard wait, so the wait never expired. Masked on the Pi 400 because its keyboard is built in. |
| `dc94dd0` | Zero 2 W: black screen with a USB hub | USB enumeration was driven during start-up; a device failing its descriptor read was retried forever. Start-up now only scans; enumeration is left to the frame loop. |
| `7b8153a` | a controller plugged in later was never seen; the Switch Pro never appeared at all | `UpdatePlugAndPlay()` was **unreachable**: the only call was in `CUSBAtariKeyboard::Update()`, and nothing ever called `Update()`. So port-status events were never drained, and a failed enumeration was never retried. |
| `aed2e43` | generic pads reported a constant wrong `STICK`; every hat direction read as "up" | the resolver was still only in the probe: the adapter used fixed bits 15–18 and axis trim, and read the hat as degrees when Circle reports the raw HID value 0–7. |
| `7713607` | MAC/65's DDT could not take control: the emulator stopped at its BRK | the core's `LIBATARI800` build treats BRK as "the program ended" and longjmps out of the frame unless `libatari800_continue_on_brk` is set. The instruction is abandoned after its opcode fetch, so the push and the vector never happen. Now `CONTINUE_ON_BRK` in the settings file, default 1, which runs BRK as the machine does. |
| `3c74b8b` | the two 9-pin joystick ports could never be used | the USB loop filled **all four** controller slots with driver objects even when no pad was attached — deliberately, so a later plug-in is noticed without polling — and the GPIO loop skipped any port that already had a handle. So the slots the 9-pin ports wanted always held placeholders that reported themselves absent, and nothing in the log said why. Replaced rather than patched: one interface at a time, two inputs, chosen in the OSD. |
| `9981c01` | the docs say Delete ejects an image, and it never did | the menu only receives the keys the keyboard drivers classify as menu keys, and neither list contained Delete: `MenuKeyForUsage()` on USB and `MenuKeyForPosition()` on GPIO both stopped at the arrows, Return, Escape and Space. The menu's handler for it was unreachable, in the same way `UpdatePlugAndPlay()` was. Delete is now classified on USB, and the GPIO driver maps BACK SPACE to it, because the Atari's Delete is CTRL+BACK SPACE and the menu cannot see modifiers. |
| `9981c01` | no way to remove an old snapshot | the Snapshots screen could write and read files but never erase one. Erasing now has a screen of its own, *Erase snapshot*, reached like the others: the save and load browsers were the wrong place to put it, because a file could then be lost in a screen opened for another purpose. Return or Delete asks, a second press erases, and any other key cancels **and takes the question off the screen** — leaving it there made a cancelled action look pending. |
| `6712e7b` | a long directory listing ran past the bottom of the menu panel | the browser drew a fixed 20 rows, but the panel holds about 14 at the font the menu used: the last rows were drawn over the status line and the footer, and a transient message was drawn on top of them. The row count is derived from the panel and the font now, and limited by the message line. |
| `fabd27b` | a disk mounted read/write was still write-protected, and one mounted read-only could not be made writable | three faults, each enough on its own. The ATR header's write-protect byte forced the drive read-only whatever mode the file was opened in, and the menu's `[ro]` setting was never consulted. `ATARI_VFS_Open` decoded `"rb+"` as read-only, so even a read/write mount dropped every sector the machine wrote while `SIO_WriteSector` reported success. And the mode is fixed when the file is opened, so toggling `[ro]` changed only the setting — while ejecting reset it to read-only, so re-inserting the same image always came back protected. All three are fixed, the mount log now reports the mode the drive actually has, and the cassette had the same shape of bug in its toggle. |
| `a7f62b6` | the OSD panel sat against the left edge of the picture at 720p, so it looked like it leaned left | the centring code clamped the computed margin against `MenuMarginX`, which is an absolute position and starts at 40, not a margin. At 720p the picture is 960 wide and a 900-wide panel needs a 30-pixel margin, so `30 > 40` was false and the margin was dropped: flush left, 30 pixels short on the right. The panel is centred whenever it fits now, and falls back to the picture's edge otherwise; the vertical expression had the same shape and was fixed with it. Only 720p showed the fault, because the 1080p margin (270) is larger than 40. |
| `1c48244` | a cold reset left some software in charge: BOOT ERROR instead of BASIC, as though OPTION were still held | a cold start is the CPU's RESET line, and POKEY and GTIA have no reset pin, so GTIA's console-key mask survived — and software can set it by writing `$D01F`, where a masked key reads back as pressed. RAM survived as well. There was no way out of that state, because no reset clears what the OS was misreading. *Power cycle* on the main menu now builds the machine again: RAM zeroed, every chip at power-up, ROMs reloaded, media mounted again. The audio device is deliberately left open across the rebuild, since reopening the HDMI sink hangs this hardware. |
| `e540f93` | after closing the menu, the black side margins could alternate between black and the panel's edge strips on every flip, while the middle of the picture stayed steady | `InvalidatePadding()` deferred clearing to the next fill, and a fill composes one half of the double buffer and then sets the once-only flag, so the other half kept the panel's edges until something repainted it whole. An integer scale can make the picture narrower than the 900-pixel OSD panel, which draws over the margins, so the fault appeared there. Both halves are now cleared in one bounded pass when the menu closes. |
| `a243567` | the black bars above and below the picture were rewritten on every fill at integer scales | the once-only flag guarded only the side strips; the top and bottom block ran on every fill.  At 2x on 1080p that is 1.15 million pixels a frame against 0.32 million of picture -- several milliseconds rewriting bytes that cannot have changed.  `ClearMargins()` now clears the top and bottom bars and both side strips in both halves when the flag says they are stale, and the OSD-close path calls it immediately. |
| `a6ff28d` | the transparent OSD was slow because the panel dim spent three integer divisions per pixel | a 900x480 panel is 1.3 million divisions per redraw.  The per-channel results are tabulated once per call -- five bits for red and blue, six for green -- and looked up in the pixel loop; the values are unchanged, so the panel looks the same.  Only `STATIC_OSD=0` calls `DimRect()`. |
| `53cdf22` | after closing the menu with `STATIC_OSD=0`, the machine sometimes stuttered and the sound was choppy, especially after an aspect or scanline change or the thirty-second log line | the setting save and the runtime-log write are long SD blocks.  The pacer resynchronises, but the core's own audio sync buffer can stay full; `Sound_Update()` then sleeps one hardware buffer at a time inside `Atari800_Frame()`, charged to emulation, and once production and consumption match it never drains.  The menu-close transition now pauses the core's audio, rebuilds the buffer with `Sound_SetLatency()` and continues; the device is not reopened, and a short silence on close is expected. |
| `c1334b6` | scanlines doubled the 1080p 4:3 fill and left only 3.1 ms of pace, with one skipped picture per window | the dark row was produced by darkening every pixel of the already-scaled row -- three integer multiplies per destination pixel of every dark row.  A 256-entry dark palette is now built once per frame, and each row run builds only the lit row, the dark row, or both; the per-destination-row memcpy sequence is unchanged, so the framebuffer write pattern and its audio/pacing interaction stay comparable to the renderer it replaces.  Fill 14.4 -> 7.8 ms, frame 10.1, pace 9.7, nothing skipped. |
| `cfab5ee` | `SCANLINES` and `SCANLINE_FACTOR` in `settings.cfg` were ignored on the next boot, and `JOY_INTERFACE=USB` reset the saved aspect ratio | the `SCANLINES` branch assigned the parser's stale `bValue` without calling `ParseBool()`; `SCANLINE_FACTOR` tested the same stale `bValue` without calling `ParseInt()`, so neither value ever reached the settings; and the `JOY_INTERFACE` USB branch also wrote `nAspect = AtariAspect43`.  All three now parse and validate their own values; the other boolean keys already used `ParseBool()`. |
| `9a63c6e` | Robbo would not shoot left or right with Shift+arrow, although up and down worked | the Atari cursor keys are Ctrl+Plus/Asterisk/Minus/Equal.  ORing Shift onto Left or Right produced Ctrl+Shift+Plus/Asterisk, which the core's ghost-key filter drops; Up and Down are Ctrl+Shift+Minus/Equal, which that filter does not match.  The shift switch now maps the four arrows to Plus/Asterisk/Minus/Equal before the shift bit is added -- the same codes the SDL frontend sends -- so Shift+arrow produces the legal shifted symbols. |
| `33321aa` | the 8BitDo Pro 2 Wired for Xbox was rejected by Circle as "Function is not supported" and never reached the gamepad adapter | the controller is a GIP/Xbox One device reporting `2dc8-2000/2014/201e`, but Circle's static USB factory had no entry for those IDs, so it never selected the Xbox One driver that already speaks the protocol.  The factory now routes them to `CUSBGamePadXboxOneDevice`; because a third-party GIP pad can bind and still wait for the rest of the init sequence, the driver also sends LED-on and auth-done for those three IDs only -- a genuine Xbox controller keeps the original power-on path.  It also accepts the 8BitDo's 36-byte GIP reports, whose standard gamepad fields are still the first 18 bytes, for those IDs only; a genuine pad keeps the 18/48-byte rule.  The resolver lists the IDs so the D-pad and left stick steer and A/B fire.  This is the single permitted Circle source change, carried by `patches/circle-8bitdo-xbox.patch`. |
| `55a82f0` | there was no way to restart the Raspberry Pi from the OSD; Power cycle only rebuilt the emulated machine, and the Pi itself could only be power-cycled by hand | the kernel's frame loop had no exit.  A new main-menu item, *Restart Pi*, asks the host for a restart; the host sets a flag, `Run()` returns `ShutdownReboot` after the frame, and `main.cpp` passes that to Circle's `reboot()`.  The action is exempt from the cassette-mode override because booting the Pi rebuilds the emulator anyway. |
| `4ca8791` | a power cycle was only reachable through the OSD, and F10 alone was a warm reset | the keyboard layer now latches Shift+F10 instead of passing it to the core, and the kernel consumes the request at the top of the next frame and calls `PowerCycle()`.  F10 without Shift is unchanged; the latch clears on release so a held combination rebuilds once. |
| `e95c2a6` | the file browser showed no sign that files were hidden above or below the visible rows | the browser now draws the Atari up/down arrow glyphs in the header and footer corners when `m_nBrowseTop` leaves rows above, or when more entries remain below the visible rows.  The OSD font gained glyphs at 0x1E/0x1F, and the title reserves the up-arrow width. |
| `7d295c1` | holding Up or Down in the OSD moved the selection once, then repeated forever after release; auto-repeat was missing with `STATIC_OSD=1` | the keyboard layer now reports menu presses and releases as events, and `CAtariMenu` owns the repeat policy: 400 ms before the first repeat, then every 80 ms while Up/Down is held.  Release, unplug and menu close cancel it; Return, Space, Escape and Delete are one-shot.  The held-key bitmap was also stored after the Atari key scan had consumed it, so every press looked new and no release was visible; it is now saved before the scan. |
| `5474d59` | the Warm reset, Power cycle and Close menu rows did not show the host shortcuts that trigger the same actions | the rows' value column now shows `<F10>`, `<Shift+F10>` and `<F12> / <Esc>`.  The 900 px panel leaves about 27 characters in that column, so the labels are unchanged. |
| `2d745f4` | F10 and Shift+F10 only worked with the OSD closed; inside it every key was withheld, so the reset shortcuts did nothing | F10 is now classified as a menu key while the OSD is open, and the event carries the Shift state.  `CAtariMenu` maps the press to `ExitWarmReset` or `ExitPowerCycle`, so it closes and runs the same host action as the row, including the cassette-mode override and power-cycle failure handling.  A latch stops the still-held key from firing the global shortcut again after the menu closes. |
| `3ffee97` | USB Caps Lock did nothing on the Atari: the built-in map sent `0x7c`, which is Shift+Caps, instead of the Caps key's base code `0x3c` | `AtariKeyForUsage()` and the `A(Caps)` remap entry now use `ATARI_KEY_CAPSTOGGLE`.  `A(CapsToggle)` remains as an alias.  This matches the GPIO driver's note that the physical Caps key is `0x3c` and Shift+Caps is `0x7c`. |
| `b650d5e` | the OSD Warm reset/Power cycle hints were hardcoded `<F10>`/`<Shift+F10>`, so they lied after a `usbkeys.cfg` remap and in GPIO keyboard mode | `CUSBKeyMap` now reports the last effective `A(Reset)` binding, and `CAtariMenuHost` carries the formatted labels to the menu.  Shift+Reset is power-cycle-only; no binding or GPIO mode shows `<unbound>`, and GPIO's Close menu hint is `<Esc>`.  The keymap is queried only while drawing the OSD; the input path is unchanged. |
| `bdedf0a` | Joystick port 1 was wired to the GPIO keyboard pins and could not use the requested header layout | Port 1 now reads Up/Down from GPIO 2/3 (I2C1) and Right/Fire from GPIO 14/15 (UART), with Left on GPIO 4.  The inputs remain active-low with pull-ups; serial logger output and I2C1 become unavailable while the port is initialised.  Port 2 was unchanged at that commit. |
| `71d782f` | Joystick port 2 still used GPIO 10/11/12/13/16 | Port 2 now uses GPIO 17/27/22/18/23.  These remain active-low switch inputs; GPIO 18 is also PCM_CLK, so PWM/I2S audio would conflict, and the GPIO keyboard conflict remains. |
| `0ad42dd` | F10 still reset the machine inside the OSD after `A(Reset)` was moved to F1, even though the OSD hint showed `<F1>` | `MenuKeyForUsage()` returned `ATARI_KEY_WARMSTART` for F10 unconditionally, bypassing the keymap.  The hard-coded F10 case is gone; the keyboard now asks the keymap whether a stroke is the effective Reset key and queues that as the menu reset event, with Shift selecting power cycle.  A removed F10 is therefore no longer a reset key inside or outside the menu. |
| `1d0e968` | A gamepad or 9-pin joystick could only play the emulated machine; the OSD was keyboard-only | Added a menu joystick source that polls the two controller handles and maps directions to the arrow keys and fire to Return.  The first pad with a fresh input owns the menu session; controls held when the OSD opens are ignored until neutral.  The platform layer answers both controller ports as centred while the OSD is open, so the same pad cannot also drive the emulated machine. |
| `1d0e968` | Fixed submenus had no visible back row; a gamepad-only user had to use Escape or F12 | Added a synthetic `..` row as the first item of every fixed settings submenu.  Native item indexes are unchanged; only the displayed index is shifted.  Submenus open with `..` selected, and activating it returns to the main menu.  The file browser and main menu are unchanged. |
| `c524ccf` | "Save snapshot" always opened the file browser, even when nothing had been saved or loaded yet; there was no current snapshot to overwrite | Added a runtime-only current snapshot path.  Save snapshot writes that file directly; with no current file it calls the Save-as-new routine, which creates the first unused name and makes it current.  Loading or saving a snapshot makes it current, and erasing it clears the path.  The current path deliberately does not survive a restart. |
| `7d12710` | Escape from the snapshot browser at `SD:/ATARI` walked up to `SD:/` instead of returning to the Snapshots menu | `BrowserGoUp()` bounded the media browsers to the user base but not the snapshot browsers.  Added `AtBrowserRoot()` for both families and used it when starting the ascent and when skipping empty directories.  Escape from the snapshot root now leaves for the Snapshots screen; subdirectories still go up one level first. |
| `7247c0d` | The browser had no backward choice for a gamepad-only user; Escape was keyboard-only | Added a synthetic `..` row above the listing without changing real entry indexes.  Up from the first entry selects it, Down returns to the first entry, and Return/Fire either goes up a directory or leaves the browser at its root.  The row costs one visible listing row; entry lookup, filtering and paths are unchanged. |
| `8bcefb8` | A CPU crash warm-reset the machine into the same fault, writing "Resetting the machine after a CPU crash" indefinitely and leaving the user unable to reach the menu | The first CPU crash now writes the frame-error and crash entries, closes both logs, copies them to `bootlog.crash` and `runtimelog.crash`, clears all disk/cartridge/cassette paths from the settings file, and restarts the Pi.  The crash is handled once; no warm reset is attempted. |
| `dbf3275` | Left/Right in the file browser fell through to the menu's default action and closed the OSD | Left/Right now move one page of file rows.  Left on the first page selects `..`; Right on the last page selects the last file.  Page size is the number of visible file rows, and scrolling follows the selected page. |
| `a7f632c` | Saving or loading the current snapshot required opening the Snapshots submenu and its browser | Added main-screen shortcuts: `S` runs Save snapshot and `L` loads the current snapshot directly.  A successful save or load closes the OSD; no current snapshot makes `L` open the normal Load-snapshot browser.  The current path remains runtime-only. |
| `24cadbf` | `STATIC_OSD`, `CONTINUE_ON_BRK`, `NUMPAD_CURSOR`, `KEYBOARD` and `USER_DIR` were settings-file-only, with no OSD entry | Added an Other options screen under the main menu.  It exposes Static OSD, Continue on BRK, NumPad as cursor, Keyboard (USB/GPIO, next start) and User directory (SD:/USB:).  SYSTEM_DIR remains file-only because the storage setup ignores it. |
| `1cc5b0a` | A CPU crash always cleared the media and restarted the Pi; there was no way to inspect the halted state or get a visible warning first | Added `CRASH_ACTION` and an Other options row.  `COLOURS_RESTART` is the default: archive the logs, clear media, show white/yellow/red for one second each and reboot.  `RESTART` archives and reboots without the colour delay; `HALT` archives, shows red and halts without clearing media (the media-clearing behaviour was added later in `ae3e922`). |
| `18082ca` | The OSD bars, cursor and panel were fixed blue/grey, with no way to change the theme | Added `OSD_THEME` and an Other options row with Blue, Red, Green, Black, Orange, Purple, Teal and Magenta.  Bars, cursor and static panel use the light/dark theme pair; with `STATIC_OSD=0`, the live picture is tinted with the dark theme instead of being dimmed toward black. |
| `0a8ac32` | A key held while the USB keyboard was first enumerated was lost: Circle processed the first report before the raw handler was attached, and no new report arrived while the key stayed held | Added `CUSBKeyboardDevice::GetLastReport()` to Circle and replayed that report to the listeners when the raw handler is attached.  F8/Option held at power-on, and any other pre-enumeration key, is now present on the first emulated frame. |
| `48bbd4b` | A new kernel image could only be installed by removing the SD card and copying it from a PC | Added `Check for updates` to Other options.  The USB root must contain `update.emu` with the current compatibility code (`Noal`) and one or more accepted kernel/armstub files; the updater validates sizes and SD free space, stages and verifies copies, replaces the files, then renames the marker to `update.done` or deletes it if the rename fails.  There is no target-board check, backup or rollback, and the USB drive must be inserted before power-on. |
| `9c74869` | The OSD header said only `Atari XL/XE`, with no visible way to identify the running release | Added `src/version.h` with a single `ATARI_VERSION` string, shown as `BM800XL v0.8.8` in the main OSD header and recorded in the first boot-log line.  Submenu titles are unchanged.  The updater now deletes `update.emu` first and only renames it to `update.done` if deletion fails. |
| `1385551` | Updated kernel files were created with zero FAT dates because the bare-metal board has no valid clock, and no metadata was carried over from the USB source | `CAtariStorage::CopyTimestamps()` applies the source `FILINFO` with `f_utime()` to each staged file before replacement.  FatFs is built with `FF_FS_CRTIME=1`, so both creation and modification times are preserved; the Circle patch carries the option. |
| `600c8de` | Inserting a cartridge queued a cold start at menu close, but ejecting one left the machine running with the old cartridge removed | `ATARI_MountCartridge("")` now queues the same deferred cold start after removing the cartridge.  The OSD message says `Cartridge removed; reset on close`. |
| `afb853a` | Snapshots could only be saved or loaded from the OSD, with no way to bind a game-time quick key | Added `A(Meta_QuickSave)` and `A(Meta_QuickLoad)` with no default bindings.  The keyboard queues them as meta actions; the kernel saves or loads at a frame boundary while the OSD is closed.  The target is the existing current snapshot when it still exists, otherwise `SD:/ATARI/QuickSave.sav`. |
| `8de0151` | The main OSD footer did not mention the S/L snapshot shortcuts, and the release was still 0.8.8 | Bumped the version to 0.8.11 and added `S-save  L-load` to the main footer. |
| `ca0dd41` | A large directory could only be searched by scrolling, with no way to type a file-name fragment | Added browser filtering.  USB and GPIO keyboards report printable characters only while a browser is open; the menu builds a filtered view of the cached listing, with Backspace editing the filter, Escape clearing it, Delete keeping its existing meaning, and only `..` shown when nothing matches. |
| `a124243` | The S/L hint appeared on every submenu because they share the main-screen drawing path | Select the footer hint from the current screen: the main menu keeps `S-save  L-load`, submenus do not. |
| `8462a1b` | The main menu had no direct shortcuts, and S/L in the footer were not shown as inverse characters | Added sparse case-insensitive shortcuts `D` Disk drives, `T` Cartridges, `C` Cassettes and `R` Cold reset, drawn as inverse characters.  S and L in the main footer are inverse too.  Version bumped to 0.8.16. |
| `8dd684f` | The directory listing stopped at 192 entries, so files beyond it could not be shown or filtered | Replaced the fixed static entry array with a heap-backed listing that grows as the directory is read.  Names are allocated at their exact length; the browser view grows too.  A 4096-entry/512 KB soft budget prevents unbounded heap use, and a truncated listing is still safe to browse. |
| `ae3e922` | Red halt left the crashing disk/cartridge/cassette paths in the settings, so a reset re-mounted the image and crashed again | Clear the saved media paths in the red-halt branch, as the restart actions already do, before showing red and halting. |
| `fa874b8` | The browser listed directories and files in FAT order, which made large directories hard to scan | Sort each listing once after it is read: directories first, then files, each group alphabetically and case-insensitively.  The existing filter view inherits the order without re-sorting. |
| `f61fba8` | Left/Right paged through the browser only one page per press, so reaching a distant page meant repeated presses | Make Left/Right repeat in the file browser after 400 ms, then every 200 ms.  Submenu Left/Right stays non-repeating so settings are not written repeatedly. |
| `6b39c70` | The machine kept running behind the OSD, with no way to freeze it while changing settings or browsing | Added `PAUSE_ON_OSD`, default off.  When enabled, the kernel skips `ATARI_RunFrame()` while the OSD is open, releases the keyboard source, keeps the last picture, and resets audio and frame pacing on resume.  With `STATIC_OSD=0`, each OSD redraw repaints the frozen frame before tinting, so transparent mode does not accumulate tint or cursor shadows.  **Check for updates** is now the last Other options row.  Exposed as Other options → Pause on OSD and in `settings.cfg`. |
| `0e3e8ab` | `runtimelog.txt` could only be read by removing the SD card, and **Check for updates** needed a stable last position | Added a read-only runtime-log viewer in Other options: it indexes the newest 4096 lines when opened, scrolls with Up/Down and horizontally with Left/Right, repeats held scroll keys, marks clipped text with `<`/`>`, reads only the visible lines, and frees its file handle and index on exit.  **Check for updates** remains last.  Version bumped to 0.9.1. |
| `25b4280` | OSD themes were always fixed for a session, with no way to vary the look automatically | Added `OSD_THEME=RANDOM`: at each OSD opening it chooses one of the eight existing themes, avoiding an immediate repeat, and keeps it for that session.  Drawing uses a resolved active theme, so no new colours are generated. |
| `1c9f256` | The Speedlink Competition Pro USB joystick was unrecognised and its attach details were not in the runtime log | Added the measured `ven40b-6533` mapping (axes 0/1, all four buttons as fire) and a runtime-log attach line naming the ID, report counts and selected mapping. |
| `c7dc5f0` | The Android Competition Pro variant had no mapping | Added an explicitly unverified `ven79-181c` mapping from the SDL database: axes 0/1, fire on bits `0x1`, `0x2`, `0x8` and `0x10`. |
| (this change) | A real Atari keyboard had to be wired directly to the Pi, consuming the GPIO header and conflicting with the 9-pin joystick ports | Added `key-pico-controller`, a Pico USB HID adapter that scans an XL or XE keyboard and presents it as a standard USB keyboard. Repurposed `KEYBOARD=1` as the ATARI keyboard mode, removed the direct-GPIO keyboard selection and documentation, added a built-in LED error-code display, and rewrote `docs/keyboard-atari.md` around the Pico path. Added the time-multiplexed RSC/SHIFT/CONTROL/BREAK path using the XL pins 9/8/5/1 and equivalent XE lines.  Version bumped to 0.9.3. |
| (this commit) | Several documents still described the older menu labels, two-image SD layout, browser limit and configuration details | Reviewed the documentation against the current source: corrected the main OSD diagram and key table, `Screen`/`Save states` naming, Other options order, random-theme behaviour, runtime-log controls, Competition Pro variants, three-image SD layout and image sizes.  Version bumped to 0.9.2. |

### Additions after c7dc5f0 (condensed)

The table above is historical; these later changes bring the project to the
current state:

- **File manager and media** (`41313dc` onward): two-panel copy/move/delete
  browser for USB and `SD:/USERDATA`, with progress/cancellation, directory
  creation, uppercase filename entry and ATR browsing. `fa768e6` added empty
  cassette/disk creation; `64280e5` added XFD virtual directories; `20cd4ae`
  recognized DSK disks; `4d40954` added XEX loading from Disk drives;
  `3ea203e` added the cassette rewind prompt.
- **Input and audio**: `1ad2d75` added HDMI/jack/both output selection;
  `f89f104` allows sound to be enabled after starting muted; `31d1302` exposes
  the keyboard-joystick mode in the menu; `5a9d71e` allows Shift, Ctrl and Alt
  as keyboard joystick buttons. The Pico keyboard adapter and its later mapping
  fixes are included here as well as in the rows above.
- **Pi 5 and Pi 500** (`9cfea5f`, `dde45ec`): a separate composition buffer is
  used only while the OSD is open; `9eb4a03` added power-button shutdown.
  `211fa0d` fixed the 720p/1024x768 top-left placement by locking Pi 5 to
  1920x1080; Circle's Pi 5 firmware framebuffer cannot change the HDMI mode
  (`hdmi_group`/`hdmi_mode` and `video=` have no effect there). The
  `FORCE_RESOLUTION` experiment was removed; do not add it back for Pi 5.
- **Atari800 core**: `573a9f0` moved the bundled core to 7.3.1; the current
  tree uses 7.3.3 (see Version 1.3.23).
- **OSD and performance**: `565ae21` shared the OSD chrome and added the
  viewport layout; `acda692` added resolution-selected 16x16, 24x24 and 32x32
  Atari-font variants with scaled layout, fused transparent-background tint
  into `FillScreen`, and suppressed idle OSD redraws on a stable background.
  `b20aed1` fixed Numpad-as-cursor outside the OSD; `725ea45` cached runtime-log
  rows; `4f7900e` precomputed keymap lookup tables; `8fcef72` skips keyboard
  menu cleanup when the menu state is unchanged.
- **Version 1.1.9 change**: removed the unconditional
  `Palette565Dim` and `bDark` initializers described under measured results.
- **Version 1.1.10 change**: added the Atari800 core's 576 kB and 1088 kB XE
  bank-switching profiles, exposed them in the RAM row and `RAM_KB`, and raised
  `STATESAV_MAX_SIZE` to 2 MB on the heap so their snapshots fit. These are
  ordinary XE memory modes, not U1MB hardware emulation. The core makefile now
  makes every object depend on itself, so changing a compiler flag such as
  `STATESAV_MAX_SIZE` cannot leave `statesav.o` built to the old limit. The
  1.1.10 Pi 3 image is built and verified; 576/1088 kB remain untested on
  hardware.
- **Version 1.1.11 change**: a successful Load snapshot from the snapshot
  browser now closes the whole OSD immediately, as the main-menu L shortcut
  already did. A failed load still stays on the browser with its error. The
  existing snapshot notice/message path and settings save still run first.
- **Version 1.1.12 change**: exposes Atari800's ATX/VAPI read path in the disk
  browser. ATX images are forced read-only, the row reports `[ro]`, a failed
  attempt to clear it is reported, and the setting is normalized from the
  core's actual drive state after mount. ATR/XFD behavior is unchanged; ATX is
  not opened as an ATR filesystem by the file manager.
- **Version 1.1.13 fix**: F8/Option no longer closes the OSD from the generic
  file browser. The browser receives console keys as menu keys because File
  manager uses F5-F8 for copy, move, create and delete; its unhandled-key
  fallback was calling `Close()`. The browser now consumes those keys, and only
  Escape or F12 leave it. File manager's F8=Delete behavior is unchanged.
- **Version 1.1.14 change**: File manager gained an editable **R** rename
  prompt for host files and directories, per-panel **F** substring filtering
  that clears multi-selection on every query change, and a read-only **V**
  viewer with ATASCII, ASCII and binary modes. Long lines wrap at the panel
  width; the text modes interpret their own line terminators (ATASCII `$9B`,
  ASCII CR/LF and CR+LF) and the binary view pairs ATASCII cells with hex.
  The normal two-line footer was reduced to the one-line
  `Tab panel  F5 copy  Space select  H help  Esc up`, with **H** opening a
  complete shortcut list. Rename is limited to FAT; the viewer also supports
  files inside ATR/XFD virtual directories.
- **Version 1.1.15 fix**: viewer mode keys 1/2/3 now read printable characters
  as well as Atari key codes, matching the File Manager text-input path; mode
  switching works. The active panel's filter indicator is now just `[query]`
  and appears at the beginning of the title instead of an explanatory suffix.
- **Version 1.1.16 fix**: Space now auto-repeats in File Manager browse mode.
  With text input enabled it arrives as printable `' '` rather than
  `ATARI_KEY_SPACE`, so the printable-character handler now arms repeat under
  the key code carried by the release event.
- **Version 1.1.17 change**: viewer status now shows the current 1-based
  logical line number (`Line N`) and size in ATASCII and ASCII modes. Soft
  wraps stay on the same line; CR+LF counts once. Binary keeps the byte
  `Offset` and size. The line counter is maintained incrementally while
  scrolling and recalculated when a text mode is selected.
- **Version 1.1.18 fix**: stepping back one viewer row no longer searches for
  any earlier byte offset that happens to wrap to the same next offset. On
  long wrapped ATASCII/ASCII lines several such offsets exist and the first
  match could jump near the start of the file while the line counter only
  moved by one. The viewer now finds the logical line start and replays that
  line's wrapping to choose the actual preceding row.
- **Version 1.1.19 fix**: File Manager now calls `RefreshUserVolume()` when it
  opens. USB mass storage on Pi 5/500 can finish enumerating after the boot-time
  mount attempt; without this refresh the USB panel showed an empty directory
  even though the drive was present. The frame loop also retries the mount when
  plug-and-play reports a USB device-tree change. Reopen File Manager after
  plugging in a drive if it was already open.
- **Version 1.1.20 fix**: both new USB mount-refresh calls are compiled only
  for `RASPPI == 5`. They fixed the Pi 5/500 late-enumeration path but broke USB
  on Pi 4, so Pi 4 (and the other non-Pi-5 profiles) retain their previous USB
  enumeration and mount behavior.
- **Version 1.1.21 change**: the OSD closes itself after five minutes with no
  user interaction. Keyboard/gamepad presses, held-key repeats (including
  File Manager's own repeats) and File Manager selection auto-repeat restart
  the period. File operations suspend it and restart a full period after
  completion. The check is one counter comparison in the existing OSD tick,
  only while the OSD is open; closed-OSD running adds no timer work. The
  timeout uses the same ExitClose path as F12.
- **Version 1.1.22 fix**: the idle deadline now uses `CTimer::GetUptime()` in
  seconds rather than `GetTicks()`. Circle's tick counter runs at 100 Hz, so
  the first implementation's 300-tick deadline expired after three seconds.
- **Version 1.2.1 fix**: File Manager's Rename editor now auto-repeats Left,
  Right, Backspace and Delete through its existing key-repeat timer.
  Backspace's release is now delivered to the OSD (its press is a printable
  character) so the repeat stops when the key is released.
- **Version 1.2.2 change**: added eight OSD themes: Lagoon, Sunset, Meadow,
  Lilac, Cranberry, Cocoa, Ocean and Olive. Each keeps at least 4.5:1 contrast
  for white header/selected text against its light colour and for the yellow
  title/message colour against its dark colour after RGB565 quantization; the
  dark shades also keep the secondary grey labels at or above 4.5:1. They
  appear in the OSD theme cycle, `OSD_THEME` names and the Random theme pool.
- **Version 1.2.3 fix**: Left/Right on Sound → Volume now auto-repeats in 5%
  steps. Repeats apply the live volume immediately, but defer the settings-file
  write until the key is released (or the OSD closes), avoiding a stream of SD
  writes while the key is held.
- **Version 1.2.4 change**: the Joystick Interface option now labels its
  keyboard mode `keyboard keys` instead of `ATARI keyboard keys`. The
  documentation uses the same name.
- **Version 1.2.5 change**: USB F1-F4 no longer have built-in Atari function
  key bindings. They remain available as `U(F1)`-`U(F4)` left-hand names and
  `A(F1)`-`A(F4)` right-hand functions, so `usbkeys.cfg` can assign the 1200XL
  codes or any other function or action explicitly. Existing config that
  relied on the old implicit F-key mappings must add those lines.
- **Version 1.2.6 change**: Other options now contains **Edit USB key
  bindings**, an OSD text editor for `usbkeys.cfg`. It reuses the existing
  text buffer and parser, validates without touching the active map, reports
  the first bad line on Save, and offers Save / Don't save / Continue editing
  on Escape or F12. A successful save takes effect after restart.
- **Version 1.2.7 fix**: corrected the editor's validation line slicing,
  which previously checked bytes from the following line; comments and
  assignments such as `U(Shift+=)=A(+)` now validate. Shift+Left/Right now
  move to line start/end, Shift+Up/Down page, the save prompt uses Up/Down,
  and an unchanged editor closes without a prompt.
- **Documentation cleanup**: README and the user guides now direct OSD-editable
  options to their menu rows instead of telling readers to edit `settings.cfg`
  or `usbkeys.cfg` by hand. This covers Static OSD, User directory, Continue on
  BRK, keyboard source, NumPad as cursor and keyboard-joystick bindings. The
  settings-file tables remain as reference for configuration-only entries.
  The User directory guidance now also matches the code default and release
  settings: media images start in `SD:/USERDATA`, with `USB:` as the selectable
  alternative.
- **Version 1.3.2 fix**: the compiled default user directory is now
  `SD:/USERDATA`, matching the settings file shipped with releases. A missing
  or reset settings file now starts with media on the SD card, also after
  cold-boot recovery.
- **Version 1.3.3 fix**: shortened the USB key-binding editor footer to fit the
  OSD width. It now reads `Arrows move  Shift+Up/Down page  Esc done`.
- **Version 1.3.4 change**: a `Joy_OnOff` toggle in keyboard-joystick mode now
  shows `Joystick mode On` or `Joystick mode Off` for one second in a centered
  dark popup with a yellow border and white text, 100 pixels above the bottom
  of the framebuffer. The notice reuses the existing keyboard-joystick change
  notification and 100 Hz timer, adds no buffer, and is suppressed if the OSD
  opens during its display time.
- **Version 1.3.5 feature**: added **Machine and memory → Monitor**, a native
  OSD 6502 console and assembler. It exposes CPU registers, memory examine and
  deposit through the current Atari map, disassembly, breakpoints, single-step
  and direct PC control. `D` and assembled bytes use the ordinary write map, so
  hardware writes have their real effect while ROM and read-only registers
  ignore the write. The source editor is a panel screen with automatic gutter
  line numbers that are not part of the source. Its MAC/65-compatible
  6502 assembler supports labels, expressions, data directives, macros,
  conditionals, local labels and plain-text `.INCLUDE`.
  The normal instruction loop has no Monitor check: stepping and breakpoints
  use a separate debug CPU loop compiled from a copy of the CPU routine and
  selected only while armed. The core change is in
  `patches/atari800-monitor-core.patch`, applied by `scripts/fetch-sources.ps1`
  along with the existing save-state patch. Monitor/assembler objects have no
  BSS, debugger state is 64 bytes, and the image has about 185 KiB of static
  headroom left. Build-time verification and host tests of the assembler
  (1,354 checks, including the disassembler) and debugger state pass. The first
  hardware OSD walkthrough followed and is recorded under 1.3.6.
- **Version 1.3.6 Monitor polish**, from the first hardware walkthrough:
  console output now wraps and is clipped to the OSD panel, fixing the help
  overflow; `* addr` sets PC and the Monitor pointer without executing, so
  `D` can follow immediately; a completed `I` step automatically disassembles
  the next instructions; `CLS` clears the console; and the source editor now
  supports Caps Lock, held Space/Backspace repeat and Enter auto-indent.
- **Version 1.3.7 debugger polish**: Esc now disarms through the same path as
  `Q`, fixing a trap-session exit that could leave the debug CPU selected. The
  per-slice `ATARI_DebugActive()` test was removed from `CPU_GO()`: on AArch64,
  arming replaces the first instruction of `CPU_GO()` with a branch to the
  debug loop and disarming restores it, with Circle cache maintenance. Ordinary
  emulation therefore runs the unchanged instruction loop.
- **Version 1.3.8 Monitor logging**: the runtime log now records deliberate
  Monitor actions: `Monitor: opened` on selection from Machine and memory,
  `Monitor: continue at PC 0x....` on `G`, and `Monitor: closed` on `Q`/`Esc`
  or F12. The trap Monitor's internal OSD open/close transitions and leaving a
  manually opened Monitor to execute are no longer logged as OSD sessions, so
  `I` and automatic breakpoint returns no longer produce log entries. The
  suppression does not change OSD logging for the ordinary menu.
- **Version 1.3.9 Monitor help alignment**: the `B n,` help row was one space
  short of the common description column. Every help row now starts its
  description at column 16.
- **Version 1.3.10 optional command spacing**: the space between a
  single-letter command and its argument is optional (`G5000` equals `G 5000`).
  The same applies to the `E`, `L`/`U`, `D`, `I`/`T`, `R`, `B`, `S` and `*`
  commands. `GO` is accepted as a synonym for `G`, including `GO5000`.
  Command-line splitting moved to `src/monitor/command_line.*` with a host test
  (`30 checks`).
- **Version 1.3.11 command spelling correction**: the `GO` alias added in
  1.3.10 was a mistake and was removed. The command is `G`/`g` only, so `g5000`
  and `G5000` work and equal `g 5000`. The command-line host test now has
  `27 checks`.
- **Version 1.3.12 longer default listings**: `E` now shows 128 bytes by
  default instead of 64 (the 256-byte cap is unchanged), and `L` disassembles
  16 instructions by default instead of 8 (the 64-instruction cap is
  unchanged).
- **Version 1.3.13 deposit syntax**: `D` now takes its own address:
  `D addr, value1 value2 ...`. The comma after the address is required, up to
  six bytes are accepted, and the Monitor pointer is left at the following
  address. `D` and the assembler still use the ordinary Atari write map.
- **Version 1.3.14 E listing**: `E` now shows eight rows of eight bytes
  (64 bytes) by default, and the default range wraps at `$FFFF` so it is
  always eight rows. `L` keeps its 16-instruction default.
- **Version 1.3.15 command history**: Up/Down in the Monitor console now
  recall the last 128 non-empty commands. The line being edited is kept as a
  draft until Down returns to it. History lives in a 16 KiB ring allocated on
  the heap at the first stored command, survives G and trap sessions, and adds
  no BSS. A host test covers recall, draft restore, the 128-entry limit and
  command truncation.
- **Version 1.3.16 assembler errors in the editor**: F5 now keeps the source
  editor open when assembly fails, moves the cursor to the first error line in
  the main source, and shows the error message on a reserved status row below
  the source. Assembly diagnostics still collect in the console output.
- **Version 1.3.17 machine labels**: removed Atari XE GS from the machine
  list and retired its enum and personality path; old `MACHINE=2` settings load
  as Atari XE. The OSD title now follows the selected machine, `BM800XL` for
  Atari XL and `BM130XE` for Atari XE, on the main, key-editor and File Manager
  headers. The boot-log first line remains the fixed `BM800XL` build identity.
- **Version 1.3.18 Windows keys**: the left and right Windows keys can now be
  named in `usbkeys.cfg` as `U(LWin)` and `U(RWin)`, with `U(Win)` matching
  either. They are assignable strokes (Atari functions, console keys, emulator
  actions and keyboard joystick bindings) but, like Alt, are not combination
  modifiers. They still have no default Atari action.
- **Version 1.3.19 Windows combinations**: `U(Win+F4)` and other `Win`
  combinations are now supported. The generic `Win` modifier matches either
  Windows key and combines with Shift and Ctrl; `LWin` and `RWin` remain
  standalone names and are rejected as combination modifiers.
- **Version 1.3.20 meta actions**: added `A(Meta_VolumeUp)`,
  `A(Meta_VolumeDown)`, `A(Meta_Monitor)`, `A(Meta_FileManager)` and
  `A(Meta_ViewLog)`, all unbound by default and usable in Shift/Ctrl/Win
  combinations. Volume changes step by 5%, clamp at 0–100%, apply live, save
  the setting only on a real change, and show the resulting level for one
  second in the popup shared with the Joystick mode notice. The screen actions
  open the ordinary OSD directly on the Monitor, File Manager or Runtime Log at
  the next frame boundary. Escape from a shortcut-opened screen closes the
  feature and the whole OSD, returning to emulation; screens opened from the
  menu keep Escape-to-parent, and the Monitor's `Q` command follows the
  shortcut rule.
- **Version 1.3.21 Monitor source files**: the ASM editor now loads and saves
  plain-text source files. `Ctrl+L` loads, `Ctrl+S` saves (asking for a name
  when unnamed), and `Ctrl+Shift+S` saves under another name. The reserved
  status row shows the file path or `(unsaved)` and a `*` when modified; the
  one-line prompt shows the directory in use. Loading is transactional,
  normalises CRLF and lone CR to LF, ignores a leading UTF-8 BOM and rejects
  NUL as binary. Save As confirms before overwriting another existing file, and
  loading a modified source asks whether to save or discard. The main source
  is capped at 256 KiB. Relative `.INCLUDE` paths now search the main source's
  directory first and the active user volume second, and the include reader
  uses the VFS calls directly. The path and prompt state live in the
  heap-allocated Monitor object, adding no BSS. The source editor's Enter
  auto-indent now counts only whitespace before the cursor, so pressing Enter
  inside an indentation no longer adds more spaces each time.
- **Version 1.3.22 crash Monitor**: `CRASH_ACTION=MONITOR` adds a fourth CPU
  crash action, shown as **Monitor** in the OSD's CPU crash row. An illegal/CIM
  opcode or a BRK diagnostic stop (`CONTINUE_ON_BRK=0`) now stops at the
  faulting instruction and opens the existing 6502 Monitor with
  `CPU fault at XXXX` / `BRK at XXXX`, with registers synchronised and the
  instruction disassembled. **G**/**I** resume at that instruction, and re-stop
  if the cause remains; **Q**/**Esc** opens the ordinary OSD while the CPU stays
  held at the fault, and closing that OSD or resetting releases the hold. The
  Monitor action leaves logs and media paths untouched and does not restart,
  unlike the other three crash actions. The check is made only at those two
  fault sites in both the ordinary and debug CPU loops, so normal emulation has
  no per-instruction check; the debugger's BSS grows from 76 to 84 bytes. Host
  tests cover the new gate and hold; the Pi 3 image builds cleanly at 1075.2 KiB
  with 167.7 KiB headroom.
- **Version 1.3.23 Atari800 7.3.3**: the vendored core moved from 7.3.1 to
  7.3.3. Upstream fixes now included are the `(zp,X)`/`(zp),Y` pointer
  high-byte wrap at `$FF`, XEGS 64 KB cartridge banks 8-15 no longer being
  writable at `$8000-$9FFF`, the turbo/VBL speed fix and clearer state-file
  open diagnostics. No project API changes were needed; both patches apply
  cleanly and the Monitor patch was regenerated for the new line offsets.
  `external/SOURCES.txt` pins the 7.3.3 archive and hash, and
  `src/core/config.h` identifies `7.3.3-baremetal`. The Pi 3 image builds
  cleanly at 1075.2 KiB with 167.7 KiB headroom; the host tests pass.
- **Version 1.3.24 Monitor source picker**: **Ctrl+L** in the ASM editor now
  opens a source-file picker in the editor panel. It starts in the current
  source directory (or the active user directory), lists `../`, subdirectories
  and files with sizes and a selected/visible count, and uses Up/Down to select,
  Shift+Up/Down to page, Enter to enter a directory or load a file, and Esc to
  cancel. Typing filters case-insensitively; a `/` or `:` switches the field to
  Path mode for typed `SD:`/`USB:`/`D:` paths, including entering directories.
  The unsaved-changes save/discard flow and Save As then Load open the picker.
  Failed loads stay in the picker with the reason; successful loads close it.
  Picker state lives in the existing heap-allocated Monitor object and reuses
  the storage listing, with no new BSS. The Pi 3 image builds at 1081.5 KiB
  with 161.4 KiB headroom; host tests pass.
- **Version 1.3.25 editor left-arrow wrap**: at the first character of a
  line, Left now moves to the last character of the previous line instead of
  staying put. An empty previous line has a single position, which it uses.
  Right-arrow movement is unchanged. The Pi 3 image remains 1081.5 KiB with
  161.4 KiB headroom.
- **Version 1.3.26 editor selection and clipboard**: the ASM editor now has
  keyboard selection with Shift+arrows, Ctrl+A, Ctrl+C, Ctrl+X and Ctrl+V.
  Ctrl+Up/Down page the source; the old Shift+Up/Down paging is replaced by
  selection. Selected text is highlighted in the theme colour while the cursor
  stays distinct. Typing, Enter, Tab or paste replaces a selection;
  Backspace/Delete removes it. Copy/cut/paste report their results in the file
  status row, paste replaces a selection, and a paste that would exceed the
  256 KiB source limit is refused before any change. The clipboard is a
  lazy heap allocation owned by the heap-allocated Monitor object, persists for
  the power session and is not an SD-card or PC clipboard. The Pi 3 image
  builds at 1085.7 KiB with 157.2 KiB headroom; host tests pass.
- **Version 1.3.27 editor clipboard fixes**: autorepeat now retains the
  Shift/Ctrl state, so holding Shift+arrow keeps extending the selection and
  holding Ctrl+Up/Down keeps paging. The USB menu-key classifier previously
  forwarded only Ctrl+S and Ctrl+L; it now also forwards Ctrl+A/C/X/V while
  Control is held, so the Monitor's select-all and clipboard shortcuts reach
  the editor. The Pi 3 image remains 1085.7 KiB with 157.2 KiB headroom; host
  tests pass.
- **Version 1.3.28 F5 auto-save**: a successful F5 assembly now saves the
  current source when it already has a file name and unsaved changes, before
  closing the editor. If that save fails, the editor stays open and shows the
  save error. A new source that has never been saved is not prompted for a name
  and closes exactly as before. The Pi 3 image remains 1085.7 KiB with 157.2 KiB
  headroom; host tests pass.
- **Version 1.3.29 480p/576p and compact OSD**: 720x480 (480p) and 720x576
  (576p) can be selected as the framebuffer mode on Pi 3/4, with fallback to
  the other modes when one is rejected. Pi 5/500 remain locked to 1080p.
  The resolution row cycles through 1080p, 720p, 1024x768, 576p and 480p.
  Because those 720-pixel framebuffers cannot hold the 900x480 base OSD, two
  new Atari-character variants are generated from the 8x8 source shapes:
  12x12 gives a 675x360 panel and 8x8 gives 450x240. They are used only when
  the framebuffer itself cannot hold the 16x16 panel, so 720p, 1024x768 and
  1080p keep their existing 16x16/24x24 OSD sizes. The compact OSD may occupy
  the side borders of the SD modes, allowing 12x12 on both 720x480 and
  720x576. Both compact tables are allocated lazily on the heap, with only a
  few bookkeeping words added to BSS. The Pi 3 image builds at 1085.9 KiB with
  157.0 KiB headroom; the host font selection/font preview probe passes. The
  SD modes and compact OSD have not yet been tested on hardware. The current
  square-pixel 4:3 picture fit is unchanged; how the display interprets the
  480p/576p HDMI aspect signalling still needs to be confirmed on hardware.
- **Version 1.3.30 native cropping**: the Screen menu now has a Cropping row
  immediately after Resolution, with Off, 8, 16, 20 and 24 lines. It removes
  the chosen number of rows from both the top and bottom of the native picture
  and is live. To preserve the source pixels' proportions both axes scale
  together, so the picture widens instead of stretching: the native aspect
  becomes 10:7, 20:13, 8:5 or 5:3, and the Aspect ratio row displays that
  effective ratio. The integer 2x/3x/4x modes keep the full 240 rows and
  ignore Cropping. The setting is saved as CROPPING=0/8/16/20/24. The OSD font is
  still selected from the uncropped picture, so Cropping does not resize the
  menu. At 720p and 1080p the crop fills the height; at 480p it gains partly,
  while 576p and 1024x768 are already width-limited and do not enlarge. The Pi
  3 image builds at 1088.4 KiB with 154.5 KiB headroom; host tests pass. This
  change has not been tested on hardware.
- **Version 1.3.31 Cropping row-alignment fix**: at 1080p the 8-line and
  16-line crops put the left edge of the picture at pixel 189 and 129
  respectively. Their RGB565 rows therefore began only two-byte aligned, and
  newlib's memcpy took its byte-at-a-time fallback after its fast-path
  eight-byte alignment check failed. The 24-line crop began eight-byte aligned
  but not sixteen-byte aligned; memcpy took its fast path, but every 16-byte
  store straddled. This accounted for the non-monotonic 1080p results reported
  on hardware: fill was 7.2 ms for Off, 30.5 ms for 8 lines, 32.9 ms for 16,
  7.5 ms for 20 and 12.6 ms for 24. The stretched \"emulation\" figure was the
  Atari800 core's audio-queue sleep inside Atari800_Frame(), charged to the
  emulation timer by the existing accounting. The native picture's left edge is
  now rounded to a multiple of eight pixels, making every framebuffer row
  sixteen-byte aligned. This can move the picture by at most four pixels but
  leaves its width, height and scale unchanged. At 720p the 8- and 16-line
  crops were similarly misaligned, and the 480p 8-line crop too. The Pi 3 image
  builds at 1088.4 KiB with 154.5 KiB headroom; host tests pass. Hardware
  remeasurement is still needed.
- **Version 1.3.32 symmetric 12x12 font sampling**: the 12x12 compact font is
  generated from the 8x8 source because 12 is the only non-integer (1.5x)
  scale. The old division doubled source columns and rows 0, 2, 4 and 6, which
  made symmetric glyphs lean to one side and gave uneven strokes. The new
  symmetric map, used on both axes, is 0 0 1 2 2 3 4 5 5 6 7 7. The smooth
  16x16 arrow glyphs use the evenly spaced symmetric 16-to-12 selection
  0 1 3 4 5 7 8 10 11 12 14 15. A host test confirms that H, O, X and the
  up-arrow are mirror-symmetric in the generated 12x12 data. The Pi 3 image
  builds at 1088.4 KiB with 154.4 KiB headroom; host tests pass. The visual
  result still needs hardware confirmation.
- **Version 1.3.33 improved vertical 12x12 sampling**: the horizontal map
  remains 0 0 1 2 2 3 4 5 5 6 7 7. On the vertical axis the earlier map
  doubled the outer rows 0 and 7, which gave lowercase shapes such as o and e
  a thicker top than bottom and left the glyphs compressed inside the cell.
  The vertical map is now 0 1 1 2 2 3 4 5 5 6 6 7: the inner rows 1, 2, 5 and 6
  are doubled and the outer rows stay single. It still reflects about the
  centre but balances the x-height strokes and uses more of the 12-pixel
  height. The smooth 16x16 arrow mapping is unchanged. The Pi 3 image builds
  at 1088.4 KiB with 154.4 KiB headroom; the font symmetry test and host tests
  pass. The visual result still needs hardware confirmation.
- **Version 1.4.1 12x12 OSD font mapping**: the compact 12x12 font work is
  released with the horizontal map 0 0 1 2 2 3 4 5 5 6 7 7 and the vertical
  map 0 1 1 2 2 3 4 5 5 6 6 7. The horizontal map keeps symmetric glyphs
  symmetric; the vertical map doubles the inner rows to balance lowercase
  strokes. The smooth 16x16 arrow glyphs keep the symmetric 16-to-12 mapping
  0 1 3 4 5 7 8 10 11 12 14 15. The font symmetry test and host tests pass;
  the hardware visual result is still awaited. The three platform profiles
  are rebuilt after this release commit.
- **Version 1.4.2 keyboard click fix**: BASIC key clicks were inaudible while
  game sound was loud and clear. GTIA, not POKEY, produces the key click: the
  XL/XE OS writes the GTIA CONSOL register at $D01F, and the core routes that
  write to the sound mixer. The routing was already compiled in and linked;
  the fault was that src/core/config.h omitted NONLINEAR_MIXING. Upstream's
  default and this project's own recommended core configuration both enable
  it. Without it mzpokeysnd uses its linear fallback, which doubles each
  POKEY channel level but leaves the GTIA speaker level at 8. A host harness
  driving the real mixer measured a one-pulse click at 1189 counts
  peak-to-peak with the old config and 5822 with nonlinear mixing, a factor
  of about 4.9 (+13.8 dB); the mixer's 120-unit maximum is unchanged. The
  setting is restored here; the same harness reports the 5822-count click.
  The nonlinear path stores its mixer change queue as doubles rather than
  bytes, so .bss grows somewhat: headroom is now about 137.8 KiB for
  kernel64, 119.0 KiB for kernel64-pi4 and 102.6 KiB for kernel64-pi5, still
  within Circle's 2 MiB region. Makefile.core now also depends on
  src/core/config.h, so a configuration change can no longer leave stale
  core objects behind. All three profiles rebuild warning-free and verify
  (1087.0, 1102.9 and 1114.6 KiB); the click still needs hardware
  confirmation.

---

## 5. Hard-won environment facts

These are properties of Circle and of this project that repeatedly caused silent
failures. They are listed because they are invisible until they bite.

1. **`CLogger` filters below its level before any target.**
   `if (Severity > m_nLogLevel) return;` is the first line of `Write()`. This
   kernel's logger runs at `LogWarning`, so **every `LogNotice` is discarded**.
   Three rounds of joystick instrumentation produced nothing for this reason.
   Diagnostic logs must be `LogWarning` or above.

2. **`CLogger::Initialize()` must be called after `CKernel::Initialize()`**, or the
   target is overwritten.

3. **Never write to FatFs from an interrupt.** It is not reentrant and performs
   disk I/O. Doing so stalls the USB report handler, and once produced
   `emmc: Error occured whilst waiting for transfer complete interrupt`. Record in
   the interrupt, print from the main loop.

4. **`CString::Compare` is not `strcmp`.** For an object with no buffer it returns
   `*pString == '\0'` — a *boolean*. Comparing an empty string therefore reports
   "equal" to everything. Test `GetLength() > 0` first.

5. **Circle passes `m_nDeviceNumber - 1` to gamepad handlers**, so the index is
   **0-based**. A guard of `>= 1` silently discards every call. This bug existed in
   both the probe and the emulator.

6. **`DecodeReport()` only runs when a status handler is registered**
   (`usbgamepad.cpp: ReportHandler`). Registering the handler is what makes the
   state live; polling `GetInitialState()` without it returns a frozen state.

7. **`CUSBGamePadDevice` is a `CUSBFunction`**, not the device. The real USB
   vendor/product IDs come from `GetDevice()->GetName(DeviceNameVendor)`; calling
   `GetName()` on the function itself returns uninitialised storage — it reported
   `ven1b9-b000` for three different pads.

8. **The driver is chosen by `CUSBDeviceFactory`, a static table with no hook.**
   Reproducing its table (device IDs → driver) is the only way to know which driver
   is in use. Anything not in the table falls through to
   `CUSBGamePadStandardDevice`, which assigns button bits in **HID descriptor
   order** — so for those pads the button names mean nothing and a per-device
   mapping is required.

9. **The framebuffer is not cacheable.** Any per-pixel drawing there is a
   performance trap (see section 4).

10. **A USB hub is not enumerated on the Zero 2 W.** Confirmed with Circle's own
    `sample/08-usbkeyboard`, unmodified. Connect peripherals directly.

11. **`UpdatePlugAndPlay()` has to be called, from task level, once per frame.**
    It is the only thing that drains the port-status events Circle's USB interrupt
    queues, and so the only thing that enumerates a device attached after
    start-up. It is also the only thing that runs the failed-enumeration retry.
    A driver whose `Configure()` fails — the Switch Pro's does, if its handshake
    with the pad fails — leaves the root port disabled, and without this call it
    stays disabled for the session. Calling it is cheap when nothing has
    happened; connecting a device can cost a few frames, which is the intended
    trade.

    This was missed for a long time because the call was not absent but
    *unreachable*: `CUSBAtariKeyboard::Update()` made it, and nothing ever called
    `Update()`. A dead method looks like a wired one until a device that needs it
    fails to appear, silently.

12. **`libatari800` treats BRK as the end of the program, not as an instruction.**
    In a `LIBATARI800` build with `HAVE_SETJMP`, the core's 6502 longjmps out of
    the frame on BRK unless `libatari800_continue_on_brk` is set (`cpu.c:909-929`),
    and the jump happens *after* the opcode fetch: the return address is never
    pushed, the I flag is not set, and the vector at `$FFFE` is not taken. A
    program that installs a BRK handler — a debugger is the usual one — is
    therefore broken by the default, silently apart from a frame error in the log.
    The flag is `CONTINUE_ON_BRK` in this project's settings file, default 1.
    With `CRASH_ACTION=MONITOR`, the illegal-CIM and diagnostic-BRK sites trap
    into the Monitor instead of longjmping; with the other actions the
    `longjmp`s remain. The separate invalid-ESC `longjmp` in `esc.c` is
    unchanged and still unconditional.

13. **The menu only ever sees the keys a keyboard driver classifies as menu
    keys.** `ConsumeMenuKeyEvent()` is the only route into
    `CAtariMenu::HandleKeyEvent()`, and each driver's mapping list is the
    filter: `MenuKeyForUsage()` for USB, `MenuKeyForPosition()` for GPIO. A case
    in the menu for a key that is not in those lists is dead code that looks
    live, which is how "Delete ejects the image" stayed broken and unnoticed.
    When adding a menu command, add the key to both drivers' lists or it will
    never arrive.

14. **The kernel image has a fixed 2 MB region, and `.bss` counts.** Circle's
    `MEM_KERNEL_END` is `MEM_KERNEL_START` (0x80000) plus `KERNEL_MAX_SIZE`
    (2 MB), and it places the kernel stack and the heap immediately after that
    boundary (`memorymap64.h`). A 640 KB static buffer added while reworking the
    OSD pushed `_end` to 0x2AB300 — 173 KB past the boundary — and the machine
    then did nothing at all: black screen, no boot log, nothing on the card to
    read, because the stack and then the heap were sitting inside the kernel's
    own data. The image file is not the kernel: `.bss` is not in it, so its size
    said 816 KB while the kernel was 2.2 MB. `build.ps1` and `verify.ps1` now read
    `_end` from the ELF and refuse an image that does not fit; large buffers
    belong on the heap. The 1.2.7 kernel64 image left about 282 KiB of static
    headroom and the 1.4.2 image leaves about 138 KiB — less than before, so check
    before adding another buffer.

15. **The Atari character set is indexed by internal codes, not ASCII, and its
    glyphs start blank.** At `$E000` the ROM holds space at `$00`, digits at
    `$10`-`$19`, `A`-`Z` at `$21`-`$3A` and lower case at `$61`-`$7A`: the OS
    subtracts `$20` from ATASCII below `$60` and leaves the rest alone. Reading
    the set with ASCII indices gives graphics, not letters. And the first row of
    nearly every glyph is empty, so "the first byte is zero" is not a way to test
    whether a ROM contains a character set — that check rejected a perfectly good
    ATARIXL.ROM twice before it was found.

16. **A disk image carries its own write-protect flag, and the file layer's
    modes are not C's.** The last byte of an ATR's 16-byte header marks the image
    write-protected, and the core honours it regardless of how the file was
    opened; the drive then reports bit 3 of its status, which SpartaDOS calls
    error 144. This project's `[ro]` menu entry is the decision that counts, so
    `ignore_header_writeprotect` is set once at start-up — a plain global in
    `sio.c` with no setter, declared `extern` in the port. Separately, `fopen` is
    `ATARI_VFS_Open` inside the core, and `"rb+"` must ask FatFs for `FA_WRITE`:
    without it the open succeeds, every write is refused, and `SIO_WriteSector`
    reports success anyway. Read-only is also fixed at open time, so changing it
    means re-opening the drive — an open image cannot be switched.

17. **A cold reset is not a power cycle, because two chips have no reset pin.**
    `Atari800_Coldstart()` resets PIA, ANTIC and the CPU, and the core's own
    comment says POKEY and GTIA are not reset: both keep their registers, and RAM
    is only marked cold — it keeps its contents. GTIA's console-key mask is the
    one that bites: software that writes `$D01F` can mask a key out, and a masked
    key reads back as pressed, so after a cold reset the OS boots as though Option
    were held, skips BASIC and ends in BOOT ERROR with an empty drive. Nothing
    short of building the machine again clears that, which is what the menu's
    *Power cycle* does. Rebuilding also means `Atari800_Exit()` without
    `ATARI_Exit()`, so the audio device stays open — and `PLATFORM_SoundSetup()`
    reuses an open device whose stream shape has not changed, because reopening
    the HDMI sink hangs this hardware.

18. **The SIO patch and the timed cassette path are mutually exclusive, and the
    choice is baked in at build time.** `ESC_enable_sio_patch` is on by default;
    with it on, `POKEY_Scanline()` skips `CASSETTE_AddScanLine()` and the patched
    SIO copies tape records straight out of the image — which refuses `fsk `
    blocks outright (`IMG_TAPE_ReadToMemory`, and `SkipToData` skips them whole).
    So a standard tape loads instantly and a **turbo tape cannot load at all**.
    Turning the patch off gives the timed path, which reads anything but runs at
    tape speed. The switch cannot be flipped in a running machine: the patches are
    written into the OS ROM image in memory, and `ESC_Remove()` only clears the
    dispatcher, leaving the ESC opcode behind. It must be set before
    `Atari800_InitialiseMachine()` — i.e. at a build, which is why changing it
    takes a power cycle. A tape is turbo when it has fsk *payload*: fsk blocks
    with no data blocks, or fsk blocks after the data has begun. A standard tape
    whose leader is an fsk block stays standard.

19. **The SIO patch breaks the built-in SELF TEST's ROM check, by design.** The
    patch is ESC opcodes written into the OS ROM image in memory via
    `MEMORY_dPutByte()` (`esc.c:101`), bypassing the CPU's write protection: at
    `$E459` (SIO entry), `$FD13` and `$FD60` (cassette open, XL OS) and — a
    telling one — `$C31D`, where two `EA` bytes replace the OS's boot-time
    checksum test, with the comment *"Disable setting NGFLAG on wrong OS
    checksum"*. The core suppresses the OS's own complaint because it caused it;
    it cannot suppress the self-test's separate verification, so the self-test
    reports a ROM error while the machine is otherwise perfectly healthy, and the
    RAM tests pass. Confirmed on a Zero 2 W: with a turbo `.cas` inserted and a
    power cycle (real-timing mode, `ESC_enable_sio_patch = FALSE`, unmodified
    ROM), the ROM test passes. This is upstream behaviour, not a port defect, and
    the documentation now says so rather than leaving a reader to conclude the
    emulator is broken.

20. **The core can sleep inside a frame, and it is charged to emulation.**
    `src/sound.c:405` — when the core's own staging buffer has no room for a frame's
    audio it loops on `Util_sleep (buffer_frames / freq)`, one whole hardware buffer
    per iteration, *inside* `Atari800_Frame()`.  Two iterations measured 21 ms of
    "emulation" against a true 2.3 ms.  Whether it is reached depends on the sink's
    queue depth at that instant, which depends on how long the previous frame's fill
    and sleep were — so it appears and clears with the rendering cost, and looks
    like a renderer fault.  Our sink never blocks and drops what it cannot take;
    `PLATFORM_SoundAvailable()` reporting only the real free space is what lets the
    core enter that loop.

21. **Circle's keyboard device has room for exactly one raw key handler.**  `m_pKeyStatusHandlerRaw`
    is a single pointer in `CUSBKeyboardDevice`, and registering again replaces rather than adds;
    there is no getter for the held keys either, so a second driver cannot poll instead.  Two drivers
    here need those reports -- the Atari keyboard, and the keyboard joystick -- so neither owns the
    device: `src/input/usb_key_reports.cpp` claims the handler and forwards every report to a list
    of listeners, and the report for a keyboard that has gone is an empty one so that nothing stays
    held.  Any future driver that wants key reports registers there, not on the device.

22. **Circle's USB device factory is a static table with no hook.** A device whose
    vendor/product ID is not in it is rejected before any project code sees it:
    "Function is not supported", once per interface, then "Device has no supported
    function". The generic HID fallback is only reached for HID-class interfaces,
    and an Xbox GIP controller's gamepad interface is vendor-specific. The 8BitDo
    Pro 2 Wired for Xbox (`2dc8-2000/2014/201e`) therefore needed one entry in
    `lib/usb/usbdevicefactory.cpp` routing it to the existing Xbox One driver,
    plus its IDs in the resolver's known list, plus the LED-on and auth-done
    init packets that Linux sends and Circle's driver omitted.  Those packets are
    sent only for the three 8BitDo IDs; a genuine Xbox controller is untouched.
    The driver also accepts the 8BitDo's 36-byte GIP reports (a 32-byte payload,
    with the standard gamepad fields in the first 18 bytes) only for those IDs;
    a genuine pad keeps the 18/48-byte rule.  The change is carried by
    `patches/circle-8bitdo-xbox.patch` so that `fetch-sources.ps1` reapplies it
    after a fresh fetch.

---

## 6. Known limitations

- **Settings are applied, and logged, only when they change.** `ApplySettings()` diffs the
  incoming settings against the ones the machine is configured for: one line per field that
  actually moved, nothing at all when nothing did.  The old behaviour re-applied every
  setting on every menu key press, which filled the log and restarted the emulated
  machine twice for a RAM or machine change.

  The duplicated `apply:` blocks that prompted this were **not** a fault in the key
  path: one menu action that changes several settings at once calls in more than once,
  which is correct, and it only looked wrong while every call printed the whole list.
  With the diff, the second call prints only the fields that the first had not already
  applied, and nothing at all when they are the same.
- **Audio latency is two buffers, and both were too big.**  The HDMI DMA chunk is
  a multiple of `IEC958_SUBFRAMES_PER_BLOCK` (384 words); at 1920 that is 43.5 ms per
  buffer and there are two of them, and the output queue was another 100 ms, so a key
  click arrived ~90-100 ms late against a real machine's nothing.  Now 384 words and a
  35 ms queue: ~26 ms typical.  The chunk cannot be any multiple of anything -- 480
  aborts the boot with an assertion.
- **Snapshots are named after the media they hold**, and `STATIC_OSD` is on by
  default: `Snap_<disk 1>_<cassette>_<cartridge>_<n>.sav`, every part optional, so a
  card of snapshots can be read without loading them.
- **A snapshot is a container, not just the core's state.**  Ahead of the core's blob it
  carries the host block: the machine settings and the mounted media with their flags.
  Loading applies that first -- a 320 kB snapshot has to go back into a 320 kB machine --
  then the machine, then checks each image still exists and empties and reports the ones
  that do not.  Snapshots written before this are refused rather than half-restored.
- **The volume is applied in the audio sink, not in POKEY.** Changing it used to
  re-initialise the mixer, which reset the serial timing the cassette is read
  through and broke a tape load until the Pi was power-cycled; the sink scales the
  samples instead, so the cost is nothing at 100% and about 5 us a frame below it.
- **Stereo needs a restart.** The channel count is a property of the open device,
  and reopening the HDMI sink hangs on this hardware. Reported honestly in the log.
- **An OSD redraw can still exceed the frame budget on a slow board.** The panel
  is 900x480 at 720p and 1350x720 at 1080p. The shared chrome and layout follow
  the active font. `acda692` fused the transparent panel's tint into
  `FillScreen`, avoiding a second read-modify-write pass. With `STATIC_OSD=1`
  or `PAUSE_ON_OSD=1`, an idle, stable menu now skips its timed redraw; it still
  redraws when it opens, when a key changes the screen, and while a transient
  message is counting down. With `STATIC_OSD=0` and a live picture, a redraw
  still repaints the picture. A long settings save or runtime-log write can
  leave the core's audio sync buffer full; the menu-close transition resets it,
  so closing may be followed by a short silence rather than a standing stutter.
- **The fill was the frame budget on a Zero 2 W, and is no longer.** Repainting
  960x720 used to cost 18 ms of a 20 ms frame, so a frame that drew could not
  finish in time and the adaptive fill skip had to leave every second picture
  alone — 49.2–49.8 fps at about 25 pictures a second. `e2773e4` moved the scaling
  loop from the destination to the source and made it five times faster, taking
  the fill to 4.8 ms; the skip is now a safety net rather than the normal state
  of the machine, and the stats line reports no skipped pictures at all.
  `STATIC_OSD=1` still applies while the menu is open, where the picture is not
  worth repainting at all.
- **The `stereo change deferred` message** is now accurate, but the underlying
  inability remains.
- **The Pi 5 and Pi 500 were verified later.**  Virtual-offset page flipping is
  not used there; it was found to flicker and eventually freeze the Pi 5
  display.  Pi 5 and Pi 500 instead compose into a separate buffer while the
  OSD is open and copy the finished frame. Their Circle firmware framebuffer
  cannot change the HDMI mode: `hdmi_group`/`hdmi_mode` in `config.txt` and
  `video=` in `cmdline.txt` have no effect. A 720p or 1024x768 buffer is
  therefore shown in the top-left of the native 1080p scanout. The emulator
  fixes the Pi 5 setting at 1920x1080 and the Resolution row does not cycle.
- **Ultimate 1MB and VBXE are not emulated.** The bundled Atari800 7.3.3
  supports generic 576/1088 KB XE memory banking, now exposed here, but it has
  no U1MB registers, flash slots, PBI BIOS or RTC, and no VBXE
  graphics/blitter implementation. The Atari800MacX fork's U1MB code and the
  MiSTer fork's VBXE branch are not drop-in code, and the MacX repository's
  GPL-2.0-only label needs a licensing review before any code is reused.
  Neither is currently scheduled.
- **ATX/VAPI support is read-only.** It uses Atari800's built-in VAPI timing
  path; writing or converting ATX images is not supported. Compatibility is
  limited to what that core implementation reproduces, not an Altirra-grade
  VAPI emulator. No ATX test image has yet been run on hardware.
- **The OSD font is the one piece of this repository that is not ours to
  license.** `src/osd/atari_font.cpp` holds the XL/XE character shapes, extracted
  from an OS image. The ROM images themselves are excluded from version control,
  but these 128 glyphs are compiled in, so publishing the repository publishes
  them. Everything else is clean: this project's code is MIT, Circle is GPLv3,
  Atari800 is GPLv2-or-later, FatFs is permissive, and the combination of the two
  GPLs is lawful because of the "or later" clause.

---

## 7. Testing on hardware

Everything below was verified on a **Pi 400** (720p, HDMI, monitor with speakers)
and a **Pi Zero 2 W** (720p, monitor without audio).

Verified: boot to BASIC; disk, cartridge and cassette mounting, and cassette
reading at both standard and turbo timing; cassette writing; disk write-back
from a read/write
mount; settings applied at startup and persisted; crash marker recovery; menu
navigation, including the power cycle; `STATIC_OSD=1`; sound, including on the
Zero 2 W; 49.8 fps PAL and
59.9 fps NTSC with nothing skipped; USB keyboard direct, and hot-plugged; USB
gamepads — both a generic pad and a Switch Pro — attached before power-on and
while running, with unplug, re-plug and swap; the two 9-pin joystick ports; USB
storage hot-plugging; snapshots — save, save as new, load,
and erase from the Erase snapshot screen; the Joysticks screen — opening it,
stepping the interface and the swap row, the footer messages, and the two-port
order surviving a power cycle; the keyboard interface — `Joy1_*` keys moving `STICK(0)` while the rest of the keyboard still types, and a mapped key no longer typing its character.

Verified later on a Pi 5 and Pi 500: boot, HDMI video and audio, USB keyboard
and gamepads, performance (about 3.7 ms per frame at 1080p), and OSD behavior
with `STATIC_OSD` and `PAUSE_ON_OSD` both on and off.

Verified since, on a Zero 2 W, a 3B, a 3B+, a 4 and a 400: every RAM
configuration available at that time -- 64 / 128 / 192 / 320 (RAMBO) /
320 (Compy Shop) kB -- and NTSC as well as PAL on the 4 / 400 class.  The
576 kB and 1088 kB modes were added later and have not yet been verified on
hardware.

The OSD margin clearing and the audio-debt reset were exercised with
`STATIC_OSD=1` and `=0` at 1080p and 720p: all four aspects keep black margins
after closing the menu, and the recipe that used to stutter -- an aspect or
scanline change, or a log write with the menu open -- no longer leaves the
machine stuttering.

The dark-palette scanline renderer was checked at 1080p in 4:3, 2x, 3x and 4x,
with `STATIC_OSD=1` and `=0`: the pattern is unchanged, scanlines-on fill at 4:3
is 7.8 ms against 7.4 ms off, and nothing is skipped.

BASIC's `STICK(n)` / `STRIG(n)` are the cheapest joystick test:
`15` = centred, `1` = no fire.

---

## 8. USB gamepads — where this stands

### The probe

`probe/gamepad/` is Circle's `sample/27-usbgamepad` with two additions:

- Circle's logger is teed to the screen **and** `GAMEPAD.LOG` on the SD card. The
  card is mounted and the tee installed *before* USB starts, so enumeration
  messages (IDs, product names, transfer errors) are captured.
- a report identical to the previous one is not logged, so only transitions appear.

Circle timestamps its own output; no timestamping is done by the probe.

Status lines from the USB interrupt are queued and written by `Run()`, because
the logger reaches FatFs and FatFs cannot be called from that context.  Before
this, `GAMEPAD.LOG` stopped at the first controller event while the screen kept
showing it.  The probe's resolver also knows the 8BitDo Pro 2 Xbox IDs, so it maps
their Circle button bits rather than falling back to the axes guess.

It also carries a **resolver**, `ResolveMapping(pId, pState)`, which returns a
`TMapping` of `TDirection` records saying *where* each Atari control comes from —
a button bit, an axis with a threshold and side, or a hat.

### Controllers measured

| Device | Directions from | Fire |
|---|---|---|
| `ven57e-2009` Nintendo Pro (Circle's Switch Pro driver) | button bits: UP `0x8000`, DOWN `0x20000`, LEFT `0x40000`, RIGHT `0x10000` | A `0x200`, B `0x100` |
| `ven79-11` generic | axes: left/right on index 3, up/down on index 4 (0 = left/up, 255 = right/down) | bits `0x2` and `0x4` |
| `ven79-6` Microntek | axes: left/right on index 0, up/down on index 1 | bits `0x2` and `0x4` |
| `ven40b-6533` Speedlink Competition Pro (MOSIC USB 2A4K GamePad) | axes: left/right on index 0, up/down on index 1; 0 = left/up, 255 = right/down | bits `0x1`, `0x2`, `0x4`, `0x8` |
| `ven79-181c` Speedlink Competition Pro Android (unverified) | assumed axes: left/right on index 0, up/down on index 1; SDL mapping says b0/b1/b3/b4 | bits `0x1`, `0x2`, `0x8`, `0x10` |

All four measured controllers verified in the probe, pressing every direction and fire.  The `ven79-181c` Android Competition Pro entry is a database-derived guess and has not been tested on this hardware.

One more controller is recognised by the same mechanism: the **8BitDo Pro 2
Wired for Xbox** (`ven2dc8-2000/2014/201e`).  It is a GIP/Xbox One device, and
Circle's factory needed one local table entry to route it to the existing Xbox
One driver; the resolver lists the IDs, so its D-pad and left stick steer and
A/B fire.  The driver also sends the LED/auth init packets and accepts the pad's
36-byte reports, both only for those IDs.  Verified in the emulator on a Pi 3:
the pad attaches as an Xbox One controller and its controls reach the Atari.
The pad's physical A arrives as Circle's B bit; both are fire, so the Atari sees
the same action.

On a generic pad the bit numbers are positions in the HID descriptor, not named
buttons, so `0x2` and `0x4` are the pad's second and third declared buttons —
they are spelled as bits, not button numbers, because a button number would
invite the assumption that it means something on the next controller.

Two things that were necessary and are easy to lose:

- a **specific device entry must precede the generic hat rule**, because the
  Microntek reports one hat it never uses for direction;
- the event line originally printed only the first four axes, and the pad under
  test carried up/down on the **fifth**, which made the direction look absent.

### The emulator adapter

`src/input/usb_joystick.cpp` carries the resolver: `TDirection`, `TMapping`,
`ResolveMapping()` and `IsActive()` are the probe's, with two additions to
`TMapping` — whether the left stick steers, and which further button bits mean
fire.

The map is resolved **once**, in `Attach()`, when a controller is first found,
keyed by `m_pDevice->GetDevice()->GetName (DeviceNameVendor)` and by the counts
in `GetInitialState()`. `GetDirections()` and `GetTrigger()` then only ask
`IsActive()`; the map is cleared when the controller is unplugged, so a different
pad plugged into the same slot is resolved again.

The known-ID list is **Circle's own factory table**, not the probe's five
entries. The probe's list had a typo — `ven45e-2f8`, which is not a Circle ID —
and it omitted the PS4, the later Xbox revisions, the wireless receiver and the
8BitDo pads, all of which Circle decodes into the same `TGamePadButton` bits.
Keeping the probe's list would have made those pads *worse* than before the port:
fire is then bit `0x2` of a descriptor, which is not Cross or A, and an Xbox pad
with no hat would have gone looking for its directions on whatever axes it
reports.

Four things changed with the port:

- **The hat was being read as an angle in degrees.** Circle reports the raw HID
  value: 0..7 clockwise from up, the odd values being diagonals, and an
  out-of-range value meaning centred (a standard pad reports its logical maximum,
  a DualShock 4 reports 8). The old `nAngle / 45` turned every one of 0..7 into
  0, so **every hat direction read as "up"** — a large part of the constant wrong
  `STICK` this work started from. A direction now carries a mask over the hat's
  values, so a diagonal pushes both directions.
- **The axes rule now requires five axes**, because it reads index 4. The probe
  tested for four and then used the fifth, which on a four-axis pad produced a
  map in which up and down could never activate.
- **Per-report logging is gone.** The handler copies the report and nothing else.
  The mapping is logged once, at `LogWarning` (this kernel's logger discards
  `LogNotice`), from the main loop. An unplugged controller is reported from
  `IsPresent()` for the same reason: the removed-handler runs in a context this
  driver does not choose, and writing to FatFs there is what stalls USB.
- **A recognised pad keeps its wider fire set and its left stick.** Both depend on
  the bit and axis numbers being the ones Circle's enum defines, which is true
  only for the pads matched by vendor/product ID. An unrecognised pad gets the two
  buttons that were measured, so an arbitrary descriptor bit cannot fire by
  accident.

**Verified on a Pi 400 and a Pi Zero 2 W** with the generic ven79-11 and the
Switch Pro ven57e-2009: `STICK(0)`/`STRIG(0)` read `15`/`1` at rest, all four
directions and the diagonals steer, fire works, and both pads attach, detach and
swap while the machine runs. Keyboard swapping was confirmed at the same time.

### Hot plug never worked, and the Switch Pro was never retried

The port was not the whole story. `CUSBHCIDevice::UpdatePlugAndPlay()` was called
from **nowhere**: `CUSBAtariKeyboard::Update()` contained the call, and that
method was never invoked by anything. Circle queues a port-status event in its
interrupt and enumerates a device only when the event is taken at task level, so
with no call:

- a controller plugged in after start-up was never seen at all — the adapters
  re-scan the name service every frame, but nothing ever registered a new
  device, so they found nothing to attach;
- a device whose configuration failed at power-on was never retried. The Switch
  Pro controller is exactly that case: its driver exchanges a handshake with the
  pad while configuring, and a single failure leaves the root port disabled for
  the whole session. That is why it works in the probe, which calls
  `UpdatePlugAndPlay()` in its loop, and did not work in the emulator, which did
  not call it anywhere.

`RunFrame()` now calls it once per frame, before anything reads the controllers,
and reports `USB device tree changed` when it did something. Keyboard scanning
moved out of that path: enumeration belongs to the kernel and must happen whether
the USB keyboard or the Pico keyboard adapter is selected.

### What the log says about a controller

A controller is named when it is attached and when it is removed, and nothing is
written while it is being used:

```
usbjoy: USB gamepad 1 attached (ven57e-2009): 21 buttons, 0 hats, 4 axes, map buttons (Circle driver)
usbjoy: USB gamepad 1 removed
```

This is what separates "the pad is not attached" from "it is attached and the
mapping is wrong": the attach line names the ID, what the pad reports and the rule
that was chosen. Until it existed, a controller that never enumerated produced no
log line whatsoever.

Per-press direction and fire lines — with the raw button mask, throttled to one
line per 100 ms — existed while the mapping was being brought up and were removed
once every pad had been measured. One line per press is a card write per press in
the frame loop, and the probe remains the tool for that kind of detail.

---

## 9. What to do next, in order

### Open items, in the order I would attack them

1. **The core can sleep inside a frame, and it is charged to emulation.**
   `external/atari800/src/sound.c:405`: when the core's staging buffer has no room
   for a frame's audio it loops on `Util_sleep (buffer_frames / freq)` inside
   `Atari800_Frame()`.  Two iterations measured 21 ms of "emulation" against a
   true 2.3 ms.  It appears and clears with the rendering cost, because that
   changes the sink's queue depth at the moment of the write.  A trial that made
   `PLATFORM_SoundAvailable()` always report at least one buffer removed the
   stall, but produced 703 skipped pictures in 1405 frames with a `frame` of only
   11.6 ms -- unexplained, and reverted.  The skip decision
   (`ATARI_LastFrameOverran()`) disagreeing with the budget figures is part of the
   same item.
2. **SD release artefacts.**  The external `SD-card-content` now has
   `RESOLUTION`, `SCANLINES`, `SCANLINE_FACTOR` and `ASPECT`, but its kernel
   images are the 1.1.8 builds.  Rebuild the release ZIP and image from the
   1.1.10 tree before publishing; the 1.1.10 Pi 3 image is in `build/kernel64`.
3. **Pi 5 / Pi 500 resolution.**  Both run the same `kernel_2712.img`, and
   the emulator locks both to 1920x1080.  Circle's Pi 5 framebuffer can create
   smaller buffers but cannot change the HDMI mode, so do not offer 720p or
   1024x768 there and do not restore the removed `config.txt` editor.
4. **Stereo needs a restart.**  The channel count belongs to the open device, and
   reopening the HDMI sink hangs on this hardware.  Understanding why would
   unlock live stereo and sample-rate changes.
5. **OSD font licensing.**  `src/osd/atari_font.cpp` holds glyph shapes extracted
   from an XL/XE OS image and compiled in; the ROMs are gitignored, these 128
   glyphs are not, so publishing the repository publishes them.  This is the one
   unresolved licensing exposure.

### Done, and decided against

#### USB gamepad resolver — done and verified (`aed2e43`; hot plug `7b8153a`)

1. Move `TDirection` / `TMapping` / `ResolveMapping()` / `IsActive()` from
   `probe/gamepad/kernel.cpp` into `src/input/usb_joystick.cpp`. They are
   self-contained and proven.
2. Resolve **once**, in `IsPresent()` when the device is first found, keyed by
   `m_pDevice->GetDevice()->GetName (DeviceNameVendor)`. Store the `TMapping` in
   the adapter.
3. Replace the fixed paths in `GetDirections()` and `GetTrigger()` with
   `IsActive (m_Map.Up, …)` etc.
4. Remove the per-report logging in `StatusHandler` — it writes to the SD card from
   the USB interrupt and produced the `emmc` transfer error.
5. Test with `STICK(0)`/`STRIG(0)` on all three controllers, including
   **hot plug** — attach and detach each pad while the machine runs — and the
   Switch Pro, which is the one that never appeared before.

All five are done. The resolver is `aed2e43`; hot plug and the Switch Pro needed
`7b8153a`, which drives `UpdatePlugAndPlay()` from the frame loop — see section 8.
Verified on hardware with the generic pad and the Switch Pro, plugged in both
before and during a session.

#### Housekeeping

- ~~Gate the `frame cost` logging behind a build flag.~~ Done the other way round
  in `64d93ba`: the separate measurement and its line were removed.  `8f79f42`
  later put the budget back into the `stats` line itself -- what a frame cost and
  how much of it was sleep -- because the two had been added together and the sum
  was misleading.
- The gamepad work is `aed2e43`, `7b8153a` and `92d4282`.

#### USB keyboard remapping — done and verified (`5498dc7`)

`SD:/ATARI/usbkeys.cfg` remaps the USB keyboard; [docs/usbkeys.md](usbkeys.md) is
the description and the contract. The unit of a mapping is the **function**, not
the key: the Atari's `*` key has three (`*`, `^` with Shift, cursor right with
Control), and each has its own binding, so moving one leaves the other two where
they are. A stroke may name Shift and Ctrl, so the three can be given to the
three strokes of a single USB key.

The implementation is `src/input/usb_keymap.cpp`, a fixed-size table of bindings
and of removed strokes, parsed once at start-up by the kernel (which owns the
system directory) and installed in `CUSBAtariKeyboard` before it registers any
report handler — so the interrupt handler only ever reads it. The driver resolves
each stroke in the order the document lays down: an exact binding, a plain-key
binding with the held modifiers added, a stroke rule 4 removed, then the
built-in mapping.

The parser and rule 4 were checked against the document's examples with a host
test (`build/keymap_test.cpp`, not committed) covering the letters swap, the
three functions of `*`, `A(None)`, combination selectors, comments containing
`#`, duplicate lines, and every rejection message. It was then run on hardware
with a crafted `usbkeys.cfg`, and behaved as specified.

#### Scanlines — the dim-row renderer (`e540f93`, superseded)

Atari800's scanline simulation darkens alternate display lines to suggest a
television.  Ours is a Display row (`Scanlines: off/on`) and a factor
(`85%`/`90%`/`95%`), live, with `SCANLINES` and `SCANLINE_FACTOR` in the settings
file.  Atari800's own implementation is in its SDL frontend only — neither the
core nor `libatari800` has any scanline code — so there was nothing to adopt.

The pattern repeats once per upscaled Atari line, not every second row: at 720p a
line is three destination rows, so the period is
`destHeight / 240` rows lit then the same number dark (5 at 1080p, 3 at 720p, 2 at
2x).  Every second row was tried first and read as a fine comb.

The first renderer was the **dim row**: the scaled row was copied, and a darkened
copy of it was built once per run for the dark blocks.  Cost measured on a 3B+ at
1080p: fill 14.4 ms against 7.3 ms off.  A dimmed **palette** — 256 entries once
per frame, dark rows written straight from the source columns — was tried twice
then and measured ~9.3 ms, but both attempts were withdrawn: one stalled for 21 ms
inside `Atari800_Frame()` -- since traced to the core's sound overflow loop, not
the renderer -- and the other's skip count did not match the budget.  The
dark-palette renderer below is a different shape: it keeps the row buffers and the
framebuffer write sequence, and changes only where the dim bytes come from.

#### Scanlines — dark palette (the commit that carries this)

The dim-row pass is gone.  A 256-entry dark palette is built once per frame, and
the scaler chooses per row run: the lit row only, the dark row only, or both.
Runs are mixed only at 1080p 4:3, where the 5-row period straddles the 4/5-row
runs; at 720p and the integer scales a run is all lit or all dark and only one row
is built.  The per-destination-row `memcpy` sequence is unchanged, so the
framebuffer write pattern -- and the audio/pacing interaction -- is the same as the
renderer it replaces.

Measured at 1080p 4:3: fill 7.4 ms off and 7.8 ms on, frame 10.1 ms, pace 9.7 ms,
nothing skipped; the dim-row renderer was 14.4 ms on.  The four aspects and both
`STATIC_OSD` settings were checked.

#### Decided against

- ~~**circle-stdlib migration**~~ — **decided against**, and not to be revisited
  without a concrete problem to solve. The `_sbrk` approach works, and a port of
  the whole standard library for its own sake would be a large change with no
  failure to justify it.

---

## 10. Working conventions

- **Never commit without the user's explicit approval.**
- **One change at a time**, tested on hardware before the next.
- **Documentation is updated before the commit and included in it.** The ledger,
  `using.md`, `troubleshooting.md` and `README.md` are edited in the same commit as
  the behaviour they describe.  A separate "record in the ledger" commit means the
  code commit was incomplete.
- **The build must be verified against the binary**, not the log: strings searched
  in the image caught an image that predated a fix.
- **Beware layout changes masking bugs.** A 336-byte change once flipped the
  symptoms of an unrelated fault.
- **Commit messages record root causes**, not change lists.
- `external/circle` stays unmodified except **the 8BitDo Pro 2 Wired for Xbox
  support**: one device-table entry in `lib/usb/usbdevicefactory.cpp`, the
  LED-on/auth-done GIP init packets in `lib/usb/usbgamepadxboxone.cpp`, and
  acceptance of its 36-byte GIP reports there.  All three are limited to the
  three 8BitDo IDs.  It also carries the small `CUSBKeyboardDevice::GetLastReport()`
  accessor used to replay a key held during USB enumeration.  It is carried by
  `patches/circle-8bitdo-xbox.patch` and reapplied by `fetch-sources.ps1`; any
  Circle update must keep it.
- `external/atari800` carries one permitted patch (`STATESAV_MAX_SIZE`).
- `config.txt` and the SD card layout live outside the repository, in
  `atari-sd-backup` (temporary) and on the card (authoritative).

---

## 11. Useful references inside the tree

| Path | Why |
|---|---|
| `external/circle/lib/usb/usbgamepad.cpp` | `ReportHandler`: decoding only when a handler is registered |
| `external/circle/lib/usb/usbdevicefactory.cpp` | the device→driver table |
| `external/circle/lib/sound/soundbasedevice.cpp` | `GetChunkInternal`, IEC958 framing |
| `external/atari800/src/libatari800/sound.c` | the reference platform sound layer |
| `external/circle/sample/27-usbgamepad` | the gamepad reference |
| `external/circle/sample/08-usbkeyboard` | the keyboard reference |
| `external/circle/sample/34-sounddevices` | tone test; identifies which HDMI port carries audio |
| `docs/troubleshooting.md` | what the boot stages and logs mean |

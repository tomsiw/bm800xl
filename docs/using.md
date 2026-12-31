# Using the emulator

## The OSD menu

Press **F12** on a USB keyboard, or **Shift+Help** on a real Atari keyboard
connected through the Pico adapter, to open the menu. Press it again, or press
Escape from the main screen, to close it.

An OSD left untouched for **five minutes** closes automatically, through the
same path as F12. Any key press, repeated navigation key, gamepad or joystick
input inside the OSD restarts the five-minute period. Redrawing the screen or
displaying a message does not. A running file copy, move or delete suspends
the timeout, and the five minutes start again when it finishes, so an
operation is never interrupted by the automatic close.

```
┌──────────────────────────────────────────────────────────────┐
│ BM800XL v1.3.31                                              │
├──────────────────────────────────────────────────────────────┤
│ Disk drives          2 of 4 loaded                           │
│ Cartridges           (none)                                  │
│ Cassettes            (none)                                  │
│ Joysticks            USB gamepads                            │
│ Machine and memory   Atari XL (600XL/800XL), 64 kB           │
│ Screen               PAL, 1280x720, 4:3                      │
│ Sound                80%                                     │
│ Save states          Save / load / erase                     │
│ Other options                                                │
│ Cold reset                                                   │
│ Warm reset           <F10>                                   │
│ Power cycle          <Shift+F10>                             │
│ Restart Pi                                                   │
│ Close menu           <F12> / <Esc>                           │
├──────────────────────────────────────────────────────────────┤
│ Atari XL  64 kB  PAL                                         │
│ Up/Down  Left/Right  Return  Esc  S-save  L-load             │
└──────────────────────────────────────────────────────────────┘
```

The highlighted characters in **D**isk drives, Car**t**ridges, **C**assettes
and **R**estart Pi are shown inversely and act as direct main-screen shortcuts.
The **S** and **L** in the footer do the same for save and load.

The version in the header is the release currently running. It is also written
to the boot log at start-up.

### Keys

| Key | Action |
|---|---|
| Up / Down | Move the selection |
| Left / Right | Change the selected setting, or toggle a disk's read-only flag |
| Return | Select the item |
| Space | Select in settings submenus; types a space in the browser filter; no action on the main screen |
| Escape | Up one directory in the browser; otherwise back a screen, and close from the main screen |
| Delete | On a media screen, eject the selected drive, cassette or cartridge; in the Erase snapshot browser, confirm the erase |

Holding **Up** or **Down** repeats after a short delay, so a long list can be
walked without pressing the key repeatedly. Return, Escape and Delete act once.

Every settings submenu opens with a **`..`** row first, already selected. Return,
Fire or Space on it goes back to the main menu; Down moves to the first real
setting. Escape still returns to the main menu directly. Returning from a
submenu restores the row that opened it, and nested submenus unwind one level at
a time.

While the main menu is open, **S** saves the current snapshot and **L** loads
the last snapshot. On success the OSD closes and the emulator continues. If
there is no current snapshot, L opens the normal Load-snapshot browser instead.

The main screen also has a few direct shortcuts, shown by an inverse character
in the row:

| Shortcut | Row |
|---|---|
| `D` / `d` | Disk drives |
| `T` / `t` | Cartridges |
| `C` / `c` | Cassettes |
| `R` / `r` | Restart Pi |

They are case-insensitive and work only on the main screen. They are an
additional way to activate the row; cursor-key and joystick navigation, Return
and Fire all continue to work unchanged. Other letters are ignored.

While the menu is open, the selected **joystick or gamepad** drives it too: its
directions act as the cursor keys and its fire button as Return. This works for
a USB gamepad and for a 9-pin joystick; the USB-keyboard joystick interface is
left out because those keys already produce menu keys. The first controller used
owns the menu session, and a direction or fire held while the menu opens is
ignored until it has been released once. Controller input is withheld from the
emulated machine while the menu is open.

The **Warm reset**, **Power cycle** and **Close menu** rows show the effective
shortcuts. The reset hints follow `usbkeys.cfg`: by default `<F10>`,
`<Shift+F10>` and `<F12> / <Esc>`; a remapped reset key updates the first two.
The reset key and Shift+reset work outside and inside the menu; inside they close
it and perform the action. F12 opens and closes the menu.

The picture keeps running behind the menu, dimmed, so you can see what you are
changing.

The menu is drawn in the Atari's own character set, generated from compiled-in
8x8 glyphs, so it looks the same whatever OS image is loaded. The same row
and column grid is kept at every resolution. The glyph size and all layout
dimensions scale together: 16x16 for 720p and 1024x768, 24x24 for 1080p, and
12x12 for 480p/576p when the framebuffer itself cannot hold the 16x16 panel.
The narrow 720-pixel modes may use the full raster for the compact OSD, and
8x8 is the fallback when even 12x12 will not fit the framebuffer.

While the menu is open the sound is silenced. Only the output is muted: the
emulated machine keeps running and keeps producing samples, so a tune or a
sound effect comes back in step when the menu closes rather than stuttering
back to life.

### What is in the menu

**Disk drives** — Load an image into each of the four drives, and into the
cassette and the cartridge. Selecting a drive opens a file browser. While a
drive with an image is selected, Left/Right toggles its read-only flag, shown as
`[ro]`. **Delete** ejects whatever is selected.

When a directory has more files than the browser can show at once, an up arrow
appears in the header and a down arrow in the footer while there are files
hidden above or below the visible rows.

Entries are sorted when the directory is read: directories first, then files,
each group alphabetically and case-insensitively.

The browser always shows a **`..`** row above the listing. The first real entry
is selected when the browser opens; Up from it selects `..`, and Down returns to
the first entry. Left and Right move the selection one page of files at a time.
Left on the first page selects `..`; Right on the last page selects the last
file. Holding either page key repeats after a short delay. Return/Fire on `..`
goes up one directory, or leaves the browser at its root. Escape does the same
thing.

**Cartridges** — Load a cartridge image (CAR or ROM).

**Joysticks** — Which interface feeds the two Atari joystick ports: **USB
gamepads**, the two **9-pin ports** on the GPIO header, or keys on the **USB
keyboard** (bound in `usbkeys.cfg` as `Joy1_Up` and so on). One at a time, never
more, because they would be competing for the same two ports. A real keyboard
connected through the Pico adapter is a USB keyboard and can be used as the
keyboard joystick source. The second row, **Swap ports**, exchanges the two:
gamepad 1 then drives joystick 2 and gamepad 2 drives joystick 1, or the same for
the two 9-pin ports. Swapping applies at once; changing the interface needs the
Pi switched off and on, because the controllers are created before the emulator
starts, and the menu says so when you change it.

**Machine and memory** — The machine type (Atari XL or Atari XE), the RAM
size, the **Monitor**, and a "restore defaults" item that resets the machine
settings without losing your mounted media. The main OSD header names the
selected machine: `BM800XL` for Atari XL and `BM130XE` for Atari XE.

**Monitor** opens the built-in 6502 console and assembler. It pauses the
machine while open, shows the CPU registers and command console, and provides
memory examine/deposit, disassembly, breakpoints, single-step, PC and register
editing, 128-command history, and a MAC/65-syntax source editor that loads and
saves plain-text source files and assembles directly into emulated memory. See
[The 6502 Monitor](monitor.md) for the commands, source syntax and write rules.

**Screen** — PAL or NTSC, the artifacting mode, the output resolution, cropping,
the aspect ratio, and the scanline effect with its strength
(the resolution row cycles through 1920x1080, 1280x720, 1024x768, 720x576 and
720x480). **480p** and **576p** are the 720x480 and 720x576 standard-definition
timings, with a 12x12 OSD. Changing the resolution stores the new value but
cannot take effect until the Raspberry Pi is switched off and on again, because
the framebuffer is created before the emulator is: the menu says so, and the
next time the board starts it comes up in the mode you chose.

On the Pi 5 the resolution is fixed at **1920x1080**. Circle's Pi 5 firmware
framebuffer cannot change the HDMI output mode, and a smaller framebuffer would
be shown only in the top-left corner of the display. The Resolution row
therefore ignores Left/Right and keeps 1920x1080.

That is a restart of the **Pi**, not of the emulated machine — the menu's *Power
cycle* item rebuilds the emulated Atari and leaves the framebuffer alone, so it
does not make a resolution change take effect. The tape-mode notice works the
other way round: it is satisfied by that same *Power cycle* item.

**Cropping** — **Off**, **8 lines**, **16 lines**, **20 lines** or **24 lines**
removed from both the top and bottom of the Atari field. Off keeps all 240
source rows; the others leave 224, 208, 200 and 192 rows, the last being the
standard 24-row Atari picture. The setting is live. It always scales both axes
together, preserving the source pixels' proportions, so the picture becomes
wider rather than taller: the native Aspect ratio value reads 4:3 with Cropping
Off, 10:7 with 8 lines, 20:13 with 16 lines, 8:5 with 20 lines and 5:3 with 24
lines. The integer 2x, 3x and 4x modes show the full field and ignore Cropping.
Cropping fills the height where spare width exists — at 720p and 1080p, and
partly at 480p — but does not enlarge the active picture at 576p or 1024x768,
where the 4:3 picture already uses the available width.

**Sound** — On or off, volume in 5% steps, stereo (two POKEYs), and the output
route: HDMI, the 3.5 mm audio jack, or both. Changing the output route takes
effect after a Pi restart. Hold Left or Right on **Volume** to repeat the 5%
steps; the live volume follows each step and the settings file is written when
the key is released.

**Save states** — Save, load or erase a machine snapshot. Warm reset, cold reset and
power cycle are separate items on the main screen.

**Other options** — Settings that have no other menu home:

| Row | Values | Effect |
|---|---|---|
| Static OSD | On / Off | Draw the menu over a frozen picture instead of repainting a dimmed live one |
| OSD theme | Blue / Red / Green / Black / Orange / Purple / Teal / Magenta / Random | Colour of the OSD bars, cursor and central panel |
| Continue on BRK | On / Off | 1 runs BRK as the machine does; 0 treats BRK as a diagnostic stop (the Monitor when CPU crash is Monitor, otherwise a reported frame error) |
| NumPad as cursor | On / Off | Keypad arrows act as cursor keys |
| Keyboard | USB keyboard / ATARI keyboard | Chooses the keyboard source; takes effect on the next start. **ATARI keyboard** is the real Atari keyboard through the Pico adapter, which still appears to the Pi as a USB keyboard. |
| Edit USB key bindings | — | Edit `usbkeys.cfg` inside the OSD; changes take effect after a restart |
| User directory | `SD:` (default) / `USB:` | Which volume the media browser starts from |
| CPU crash | Colours+Restart / Restart / Red halt / Monitor | What the emulator does after a CPU crash; the default is Colours+Restart. Monitor opens the 6502 Monitor at the faulting instruction. |
| Pause on OSD | On / Off | Stop the emulated machine while the menu is open; close the menu to resume |
| View runtime log | — | Read `runtimelog.txt` in the OSD, scrolling with Up/Down and Left/Right |
| File manager | — | Two-panel copy/move/delete browser for SD:/USERDATA and USB: |
| Check for updates | — | Install kernel files from a USB drive; asks for confirmation |

**Edit USB key bindings** opens the current `usbkeys.cfg` as editable text in
the normal OSD panel. Left/Right move the cursor, Up/Down move between logical
lines, Shift+Left and Shift+Right go to the start and end of the current line,
and Shift+Up/Shift+Down scroll one page. Return inserts a newline, and
Backspace/Delete remove characters. Escape or F12 opens the Save / Don't save /
Continue editing prompt when the text has changed; Up/Down selects a choice
and Return or Fire accepts it. Saving validates the complete file first and
reports the offending line on an error. The new mapping is loaded at the next
restart.

**Colours+Restart**, **Restart** and **Red halt** clear the saved disk,
cartridge and cassette paths, so a crashing image is not mounted again after a
reset. **Red halt** shows a red screen and halts; the media are already unset
when it does. **Monitor** is the diagnostic choice: it opens the 6502 Monitor
at the faulting instruction, leaves the logs unarchived and the media paths
intact, and does not restart. When **Continue on BRK** is off, it stops at BRK
the same way. From the Monitor, **G** or **I** resumes at the stopped
instruction, and **Q** or **Esc** opens the ordinary OSD with the machine held
at that instruction; see [The 6502 Monitor](monitor.md).

**Pause on OSD** is on by default. When on, opening the menu freezes the
emulated machine at a frame boundary and closing it resumes from the same point.
The OSD, browser, snapshots and media actions remain available while paused.
With **Static OSD** off, the frozen picture stays visible and tinted behind the
panel; each redraw repaints from the last frame, so tint does not accumulate.
Changing the machine type or RAM while paused rebuilds the machine immediately,
but it does not boot until the menu closes. Turning the option off while the
menu is open resumes the machine behind the menu.

**View runtime log** opens `SD:/ATARI/runtimelog.txt` in a read-only viewer.
Up/Down scroll one line at a time and Left/Right scroll horizontally; holding
any of them repeats. Escape returns to Other options. A `<` at the start of a
line means text is hidden to the left, and a `>` at the end means it continues
to the right. The log is a snapshot taken when the viewer opens, so newer lines
appear after leaving and reopening it. Only the newest 4096 lines are indexed,
and the viewer allocates its small line index only while it is open.

The **Keyboard** row needs a Pi restart; the others take effect immediately. The
**User directory** row selects the media volume, not an arbitrary path; the media
browser still remembers the last directory it was in.

OSD theme pairs, used for the light bars/cursor and dark panel/tint:

| Theme | Light | Dark |
|---|---|---|
| Blue | `#0060C0` | `#101828` |
| Red | `#C03030` | `#300808` |
| Green | `#208040` | `#082810` |
| Black | `#606060` | `#000000` |
| Orange | `#C06000` | `#301800` |
| Purple | `#7040C0` | `#1A1030` |
| Teal | `#008080` | `#002A2A` |
| Magenta | `#B03080` | `#300818` |
| Lagoon | `#087C80` | `#001820` |
| Sunset | `#B04828` | `#281008` |
| Meadow | `#286C30` | `#081C08` |
| Lilac | `#605098` | `#181430` |
| Cranberry | `#982C60` | `#280818` |
| Cocoa | `#985420` | `#201000` |
| Ocean | `#086490` | `#001420` |
| Olive | `#787000` | `#181400` |

**Random** is a mode, not another colour: each time the OSD opens it picks one
of the sixteen themes above. The choice is kept for that OSD session; returning
from a submenu does not re-randomise it, and the next opening picks again. No
new colours are generated.

### File manager

**Other options → File manager** opens a two-panel browser for copying, moving and
deleting files between `SD:/USERDATA` and the USB drive. The active panel follows
the cursor; **Ctrl+1** and **Ctrl+2** choose which panel is the source. Use
**Tab** to switch panels, **Enter** to open a directory, **Space** to select
entries, and **`*`** to invert the selection. The `..` row goes up one level.
The emulated machine is paused while the file manager is open, even when
**Pause on OSD** is off.

On the Pi 5/500, File Manager asks the storage layer to refresh the USB volume
when it opens. USB devices there become available after USB enumeration, so a
drive that was plugged in before or after start-up appears in the USB panel
when File Manager is opened after enumeration completes. If you plug a drive in
while File Manager is already open, leave and reopen File Manager (or reopen
the OSD) so both panels are listed again. This refresh is compiled only for
Pi 5; the other boards keep their existing USB path.

The normal footer is one line:

```text
Tab panel  F5 copy  Space select  H help  Esc up
```

**H** opens the complete shortcut list, including F6 move, F7 create directory,
F8 delete, C create image, rename, filter and viewer controls. Up/Down scroll
the list when it is taller than the screen. Enter or Escape closes Help and
returns to the screen it was opened from.

Copy and move operations can span the two panels and recurse through
directories. Existing destinations ask for confirmation. Multi-file operations
show a file-count progress bar, and **Escape** cancels the operation. When no
operation is running, Escape goes up one directory — including out of an ATR or
XFD — and closes the file manager only from a panel's root.

ATR and XFD disk images open as read-only virtual directories. The supported
filesystems are SpartaDOS/BW-DOS, MyDOS, and Atari DOS 2.0/2.5; MyDOS
subdirectories are not shown.
ATX/VAPI disk images are copy-protected whole-disk images, not DOS
filesystems, so the file manager shows them as ordinary files rather than
virtual directories.

#### Renaming

Press **R** on a file or directory to rename the item under the cursor. The
prompt starts with the current full name. Left/Right move the caret;
Backspace deletes before it, Delete deletes at it, and typed characters are
inserted at the caret. Enter accepts the new name; Escape cancels without
changing anything. An invalid name, an existing destination or a failed
rename leaves the prompt open with the error.

Hold Left, Right, Backspace or Delete to repeat that editing action after the
normal key-repeat delay.

Renaming applies only to normal FAT files and directories. Files inside an
ATR/XFD virtual directory are read-only and cannot be renamed, and `..` is not
an item. R renames the cursor item only, even when other entries are selected.
If the other panel is inside the directory being renamed, the rename is
refused while that panel is there.

#### Filtering

Press **F** to filter the active panel. Type a substring; matching is
case-insensitive and directories are included. Backspace removes the last
character. Up/Down and Left/Right still navigate the filtered list while you
type. Enter leaves filter input with the filter still applied; Escape clears
the filter and leaves input. While a filter is active the panel title shows
`[...]` at the beginning of the panel title, and pressing F again edits it.

Every change to the filter clears the active panel's multi-selection and puts
the cursor on the first matching entry (or on `..` when nothing matches).
The filter is per panel and is cleared when you enter or leave a directory,
change that panel's source, or close File manager. In normal browsing Escape
clears an active filter before it goes up a directory.

#### Viewing a file

Press **V** to open the file under the cursor in the read-only viewer. It works
for ordinary FAT files and for files inside ATR/XFD directories. Directories
cannot be viewed. Escape returns to File manager with its cursor, selections,
filter and panels unchanged.

The viewer has three modes:

- **1 — ATASCII**: `$9B` ends a line, `$7F` advances to the next tab stop, and
  printable high-bit characters are shown with the Atari font's inverse glyphs.
- **2 — ASCII**: LF, CR and CR+LF end a line (CR+LF counts once); tab expands to
  the next tab stop.
- **3 — Binary**: a hex dump with ATASCII glyphs on the left and the
  corresponding bytes in hex on the right. The number of bytes per row adapts
  to the panel width.

It opens in Binary mode; the chosen mode is remembered while File manager
stays open.

Long lines are always wrapped at the panel width. Other control bytes are
shown as placeholders rather than executed, so a text file cannot clear or
move the viewer. Binary mode uses `ATASCII` glyphs for printable and inverse
printable bytes and a placeholder for control bytes. Atari EOL (`$9B`) is not
a line break in ASCII mode, and LF/CR are not line breaks in ATASCII mode.

Up/Down scroll a row; Left/Right page. The title shows the current byte
offset in Binary mode and the current 1-based logical line number in ATASCII
and ASCII modes; soft-wrapped rows do not increment the line number, and CR+LF
counts as one break. Size is shown in both cases. Switching modes keeps the
nearest offset. The viewer reads in
small windows rather than loading a whole arbitrary file; files opened from an
ATR are decoded from its in-memory image. The viewer's one-line footer is
`1 ATASCII  2 ASCII  3 Binary  H help  Esc quit`; H opens the same Help overlay.

Press **C** in a real directory to create an empty image:

- **C** — cassette, written as `NAME.cas`;
- **D** — disk, written as `NAME.atr`.

The name prompt defaults to `blank`; typing replaces it. For a disk, choose
**1** (180 kB) or **2** (360 kB), then **U** (unformatted), **S**
(SpartaDOS-compatible) or **M** (MyDOS-compatible). Existing names are never
overwritten, and Escape cancels at any stage. Formatted disks are empty data
disks, not bootable DOS disks.

Press **F7** in a real directory to create a subdirectory. Type its name and
press Enter, or press Escape to cancel. The name must not already exist, and
directories cannot be created inside an ATR.

**USB storage warning:** the file manager writes directly to the FAT file
system. Slow or poor-quality USB drives can fail under sustained write load,
especially when copying or deleting hundreds of files or several directories.
Typical symptoms are a stopped operation with `USB storage error - operation
stopped`, and runtime-log lines such as:

```text
umsd: CSW transfer failed
umsd: TryWrite failed
```

The emulator tries to abort the operation and re-enumerate the USB device, but a
drive whose controller has stopped responding may need the Pi switched off and
on again. Use a good-quality drive, a powered hub if the Pi's USB supply is
marginal, and keep a backup of anything irreplaceable. Do not remove the drive
while an operation is running.

The progress bar needs a total file count, so a large directory tree is scanned
once before a copy or delete starts. That pre-scan can take noticeable time on a
slow USB drive.

### Updating the emulator from USB

The emulator can replace its own kernel image from a USB drive. This is the
supported way to move between releases without taking the SD card out.

**The USB drive must be inserted before the Raspberry Pi is switched on.** The
storage layer does not remount a drive that is removed and reinserted while the
emulator is running.

Prepare the drive:

1. Copy one or more of these files to the **root** of the USB drive:

   ```text
   kernel8.img
   kernel8-rpi4.img
   kernel_2712.img
   armstub8-rpi4.bin
   ```

2. Create a file called `update.emu` in the same root. Its content must be
   exactly:

   ```text
   Noal
   ```

   Surrounding spaces, tabs, CR and LF are ignored. The code identifies a
   package this build is allowed to install; a different or missing code is
   rejected.

3. Start the Pi with the drive already inserted. The updater always reads the
   **USB root**, regardless of whether the user directory is set to `USB:` or
   `SD:`.
4. Open **Other options** and select **Check for updates**.
5. The menu reports what it found. Press Return again to update, or Esc to
   cancel.
6. The menu shows `Updating, please wait...` and restarts as soon as the update
   completes.

The updater copies the files to temporary `.new` names on the SD card, verifies
each copy, and only then replaces the existing files. The source file's FAT
creation and modification dates are copied to the new file before it is renamed
into place. After a successful update, `update.emu` is deleted from the USB
drive. If the deletion fails, the marker is renamed to `update.done` instead; if
both fail, the update is still complete and the marker simply remains for the
next check.

There is deliberately **no check that the image matches the current Pi**, no
backup and no automatic rollback. A wrong or incompatible image can leave the
card unbootable; the original release ZIP then has to be copied back from a PC.
Kernel-only updates may also need matching firmware, `config.txt` or an armstub.
The compatibility code is the only release-level guard.

`SYSTEM_DIR` is deliberately not on this screen: it is a file-only setting and is
not used by the running storage setup.

`Aspect ratio` is worth its own note. The first option is the native picture and
its value is the effective ratio: **`4:3`** with Cropping Off (the full 336x240
field fitted as a television showed it), **`10:7`** with 8 lines cropped,
**`20:13`** with 16, **`8:5`** with 20, or **`5:3`** with 24. It scales both axes
together, so a cropped picture keeps the source pixels' proportions and widens
instead of stretching.
**`2x`** and **`3x`** scale the original resolution by an integer instead --
672x480 and 1008x720, every Atari pixel a square block of two or three -- so
the picture is pixel-exact but smaller, and sits in a border; they ignore
Cropping. `4x` -- 1344x960 -- is offered only when the display can hold it,
which in practice means 1080p. The integer modes are also cheaper to draw,
which is what makes `3x` a good choice at 1080p on a slow board: it is 1008x720
whatever the output resolution is.

`Scanlines` draws each Atari line as a lit band and a darker one, the way a
television's line structure looks. The pattern repeats once per visible Atari
line: without cropping it is three rows lit and three dim at 720p, five and five
at 1080p, and at `2x` two and two — not every second row, which at these
magnifications reads as a fine comb. `Scanline factor` sets how dark the dim
bands are: 85 %, 90 % or 95 % of full brightness, with 90 % the default. All
three cost the same, so the choice is the look alone.

The effect is cheap now: at 1080p with `4:3` the fill is 7.4 ms with scanlines off
and 7.8 ms with them on, so the effect costs under half a millisecond.  At `2x`
and at 720p it was already free.  It is off by default.

Changing it applies at once; a factor the framebuffer cannot hold is reduced
until it fits and the menu says which one it used.

### Changing something takes effect immediately

There is no "apply" step. Changing the volume, the video standard, the sound
switch or the artifacting applies at once; changing the RAM size or the machine
type rebuilds and resets the emulated machine, which is what those changes
inherently require; and toggling a disk's `[ro]` flag re-opens that drive so the
new mode reaches the machine.

One thing is the exception, and the menu says so when you change it:

- **Changing the sound output route** (HDMI, audio jack, or both) needs a Pi
  restart. **Switching sound back on** reopens the audio device; if that fails
  the menu reports it.

### On a slower board: Static OSD

The menu normally repaints the emulated picture behind it and sits on a
theme-tinted copy of it, so you can see the machine carrying on while the OSD is
open. Repainting a
960x720 picture with the menu on top does not fit in one 20 ms frame on a Pi Zero
2 W, and the machine misses its frame deadline — games that depend on 50 Hz timing
can crash.

**Static OSD** is on by default. With it, the menu is drawn over the frame that is
already on screen, on an opaque panel: the picture underneath stops updating while
the menu is open, and closing it repaints as usual. It is the **Static OSD** row in
**Other options**.

Turn **Static OSD** off to have the menu sit on a tinted, live picture instead — the
machine keeps moving behind it, which is pleasant on a Pi 4 and costly on a Zero 2 W,
where the redraw competes with the emulation for the frame.

Closing the menu resets the core's audio timing; a short silence on close is
normal, and it is what keeps a settings save or a log write from leaving the
sound stuttering afterwards.

The picture *outside* the menu is no longer the reason to need this: the fill was
made about four times faster in `e2773e4`, from 18 ms to 4.8 ms on a Zero 2 W, so
a game frame now fits at both PAL and NTSC. **Static OSD** still saves the
OSD's own redraw cost on a slow board, and it is the difference between a menu
that opens smoothly and one that does not.

### Settings are saved as you go

Every change is written to `SD:/ATARI/settings.cfg` immediately, so the emulator
comes back the way you left it even if the power is cut. The file is plain text
and is meant to be readable and editable; see [the settings file](#the-settings-file).

---

## Loading media

Media images live on the **SD card** by default, in `SD:/USERDATA`. Disk,
cartridge and cassette images are all loaded through the menu:

1. Open the menu with F12.
2. Choose **Disk drives**, then the drive you want.
3. The file browser opens, listing the files that match (ATR, XFD and ATX for disks,
   CAR and ROM for cartridges, CAS for cassettes).
4. Directories are shown with a trailing `/`; press Return to enter one, and
   Escape to go back up.
5. Press Return on a file to load it.

**Disk drives** also has a last row, **Load executable**, for `.XEX` files. The
program starts after the menu closes; mounted disks and cartridges are left as
they are.

### Finding a file quickly

The browser can filter its list as you type:

- Type letters, digits or punctuation; the footer shows `Filter: ...` and the
  list is reduced to names containing that text, case-insensitively.
- Backspace removes the last character.
- Escape clears the filter first; a second Escape behaves as before.
- Up/Down, Left/Right, Return and Fire work on the reduced list.
- Delete keeps its normal browser meaning; it never edits the filter.

The filter applies to directory names as well as files. If nothing matches, only
the `..` row remains, with no message below it. Entering or leaving a directory
clears the filter.

This works with a USB keyboard and with a real Atari keyboard through the Pico
adapter. A joystick can navigate the filtered list but cannot type into it.

The directory listing is heap-backed and is no longer capped at 192 entries. A
soft safety limit of 4096 entries or 512 KB of file names stops a pathological
directory from consuming the whole heap; if reached, the browser shows the
entries that fit. The filter searches that loaded listing.

### Choosing the media location

Media live in `SD:/USERDATA` by default. Open **F12 → Other options → User
directory** to check or change that: `SD:` keeps them on the card and `USB:`
switches to the USB drive. The setting is remembered across restarts.

The same choice is stored as `USER_DIR` in `settings.cfg`. The OSD row offers the
two normal choices; the underlying setting also accepts a subdirectory, which is
useful only when editing the file for an advanced layout:

| `USER_DIR` | Where media live | What the browser can reach |
|---|---|---|
| `SD:` or `SD:/USERDATA` | the SD card; `SD:` is the default | **`SD:/USERDATA` only** |
| `USB:` or `USB:/disks` | the USB drive | the whole USB drive |
| `SD:/USERDATA/GAMES` | the SD card | `SD:/USERDATA/GAMES` downward |

With `SD:`, the directory `SD:/USERDATA` is created if it is missing, the browser
opens inside it, and Escape from it leaves the browser rather than climbing into
the rest of the card — the settings file, snapshots and ROM images there are the
emulator's, not the collection. Choose `USB:` in the OSD row to return to the USB
drive. The setting is remembered across restarts, because the emulator writes
the directory it was browsing into the same key, and that directory is always
on the volume in use.

Switching volumes does not move any files, and the paths of the images that were
loaded last time are kept as they were. An image on the volume that is no longer
there cannot be mounted at start-up: the log says `Cannot mount <path> in drive
<n>`, and the machine comes up with that drive empty while the menu still shows
the path it was given. Load an image from the current volume to replace it.

### Which formats are supported

| Media | Formats | Read | Write |
|---|---|---|---|
| Disk | ATR, XFD | yes | **yes** |
| Copy-protected disk | ATX (VAPI) | yes | no |
| Executable | XEX | yes | — |
| Cartridge | CAR, ROM | yes | — |
| Cassette | CAS | yes | **yes** |

Compressed disk images (**DCM**, and **gzip-compressed** ATR or XFD) are **not**
supported. The same applies to **XEX.GZ** executables. Decompressing them needs
a temporary file, and the file layer deliberately does not claim the
temporary-file functions, because on bare metal there is nowhere for them to go.
Uncompress those images on a PC first.

### Writing back to images

Disk and cassette images can be written to:

- A disk image is opened read/write by default. Anything the emulated machine
  writes is written back to the file, so you can format a disk, save a program,
  and the changes persist on the USB drive.
- If a disk is meant to be preserved, set its read-only flag with Left/Right on
  its menu entry. It then appears as `[ro]`, and the drive is re-opened read-only
  **at once** — the machine sees the new mode without the disk being re-inserted.
- An ATX/VAPI image is always read-only. Inserting it sets the row to `[ro]`;
  trying to clear that flag leaves it set and shows `This disk is read-only`.
- The flag belongs to the drive, not to the image: ejecting a disk keeps it, so
  re-inserting the same image gives the same mode, and inserting a different one
  starts the way the drive was left. The row shows it either way.
- A cassette image is opened read/write by default, like a disk. Use Left/Right
  on its entry to protect it; the row then says `[ro]`, and the tape keeps its
  position when the protection changes.

After `CSAVE`, eject the cassette and insert it again before `CLOAD`. Saving
leaves the tape at its end; ejecting closes and flushes the image, and inserting
it again rewinds to the start. The **Rewind cassette** row in the Cassettes
screen can do the same without ejecting: it shows the current position and asks
for a target block, defaulting to 1. Type a number or accept the default with
Enter; Escape cancels.

For an ATR or XFD disk, that menu entry is the decision. An ATR image can carry
a write-protect flag of its own, in the last byte of its 16-byte header, and
many images in circulation have it set; it is ignored here, so a disk mounted
without `[ro]` is writable even if the image asks not to be. What is *not*
ignored is an ATX/VAPI image, which can only be read, or the file system: if
the image file is marked read-only, or the card is locked, the drive comes up
read-only instead. The row then shows `[ro]`; the log reports
`disk <n>: mounted <path> (read only)` and records why a read/write request
could not be honoured.

Writing to a real FAT file system from a bare-metal program is the part of this
emulator most likely to surprise you if something goes wrong. Keep a copy of
anything irreplaceable.

### Standard and turbo tapes

Cassette images come in two kinds, and they need different machinery inside the
emulated machine:

- a **standard** tape (600 baud, recorded by an Atari) is loaded through a patched
  OS routine that copies whole records at once, so it loads almost instantly;
- a **turbo** tape (any of the popular fast loaders) holds raw tape signal, which
  only real serial timing can read. That mode turns the patch off, so loading runs
  at tape speed — and disk input/output is slower too while the machine is built
  that way.

The type is read from the image itself when it is inserted, and the machine has to
be rebuilt to switch between the two, because that is when the OS image is patched.
So if you insert a tape that needs the other mode, the menu says:

```
Turbo tape - power cycle required
Standard tape - power cycle required
```

Leaving the menu — F12, Escape on the main screen, or any of *Cold reset*, *Warm
reset*, *Power cycle* and *Close menu* — performs that power cycle instead of the
action you picked, and the tape is still in the drive afterwards. *Restart Pi* is
exempt: the Pi boots the emulator again, which rebuilds the machine anyway. Be
aware of what that means:
**a power cycle clears the machine's memory**, so an unsaved program is lost at
that moment. That is the price of having the tape loadable at all; a cold reset
cannot do it, because the OS patches are installed when the machine is built.

A tape named in the settings file is classified before the machine starts, so the
first boot already has the right mode and no cycle is needed.

A standard tape in a machine built for turbo loading still works, just slowly;
ejecting a turbo tape keeps the machine in real-timing mode until the next power
cycle.

One consequence of the patched OS is worth knowing: **the built-in SELF TEST
reports a ROM error while the fast-load patch is active.** The patch works by
overwriting a few bytes of the OS ROM image in memory, which is precisely what the
self-test's ROM check is looking for. Real-timing mode — any turbo tape, power
cycle — presents an unmodified ROM, and the test passes. See
[SELF TEST reports a ROM error](troubleshooting.md#self-test-reports-a-rom-error).

---

## Snapshots

A snapshot captures the whole emulated machine: all of its RAM including the
extended memory banks, the chip state (ANTIC, GTIA, POKEY, PIA) and the CPU
registers. Loading one puts the machine back exactly where it was.

It also captures **what was mounted and how the machine was configured** -- the
disk images and their write protection, the cartridge, the cassette, the machine
type, the RAM size, the video standard and the sound settings. That is what makes
a snapshot a complete picture rather than just a memory dump: load one taken while
game A was in drive 1 and drive 1 has game A again, in the menu as well as in the
machine, even if game B was mounted in the meantime. A drive whose image has
since been deleted from the card is left empty and the log says so; the rest of
the snapshot still loads.

The machine settings are applied *before* the memory is restored, because a
snapshot taken on a machine with more RAM has to be put back into a machine of
that shape.

Snapshots written by older builds of the emulator cannot be loaded: they carry no
record of the media, so the machine would come back with the wrong disks in the
drives and no way to tell. They are refused with a message that says so.

**Save snapshot** overwrites the snapshot that is currently in use. If no snapshot
has been loaded, saved or created yet, it does what **Save as new snapshot**
does: it writes to the first unused name built from what is mounted and makes
that file the current one. **Save as new snapshot** always creates a fresh file
and makes it current. The current snapshot is remembered for the rest of this
run; after a restart, the first **Save snapshot** creates a new file again. The
parts of the generated name are, in this order, **the disk in drive 1, the
cassette and the cartridge**, each included only if that media is mounted, so
every part can be missing:

| Mounted | Name |
|---|---|
| disk `Bruce Lee.atr` | `Snap_Bruce_Lee_1.sav` |
| cassette `C.cas` only | `Snap_C_1.sav` |
| disk and cassette | `Snap_A_C_1.sav` |
| disk and cartridge | `Snap_A_K_1.sav` |
| all three | `Snap_A_C_K_1.sav` |
| nothing | `Snap_1.sav` |

Each media name contributes up to eight letters and digits, with spaces and
punctuation collapsed to one underscore and the extension dropped, and a number
is added so a second snapshot of the same game does not overwrite the first.

The menu has no text entry, so names are generated rather than typed. That is a
deliberate trade: typing would need a whole on-screen keyboard for something
done once per session, and a generated name is one the user can rename later on
a PC.

**Load snapshot** lists the same directory. Loading one makes it the current
snapshot, so a later **Save snapshot** overwrites it. A successful load closes
the whole OSD so the restored machine is visible immediately; a failed load
leaves the browser open with the error message. In the snapshot browser, Up from
the first entry selects `..`; Return/Fire on it goes up one directory and, from
`SD:/ATARI`, leaves the browser for the snapshot screen instead of showing the
SD card root. Escape does the same.

**Erase snapshot** is a screen of its own, and the only place a snapshot can be
removed: the load browser never deletes anything, so a file cannot be lost
from a screen you opened to load it. Pick *Erase snapshot*, highlight the
file, and press **Return** (or **Delete** — both mean "this one" here). The first
press asks (`Erase SNAPSHOT3.SAV? Press again to confirm`); the second removes
it. Anything else cancels, and the question disappears with the key that
cancelled it: moving the selection, going up a directory, choosing another file,
or letting the question time out. A press much later in the same place therefore
starts the question again rather than removing something you had forgotten
choosing. Erasing the current snapshot clears that pointer, so the next **Save
snapshot** creates a new file.

Erasing removes the file from the card, so it cannot be undone from the menu.
Snapshot names are `SNAPSHOTn.SAV` in the system directory (`SD:/ATARI`), which
is one thing to check on a PC if space runs short.

### Quick save and quick load

Quick Save and Quick Load can be bound with **F12 → Other options → Edit USB
key bindings**. There are no default bindings; for example:

```ini
U(F2) = A(Meta_QuickSave)
U(F3) = A(Meta_QuickLoad)
```

The mapping is read at start-up, so a restart is needed after saving. The keys
work only while the OSD is closed.

The quick target follows the current snapshot:

- if a named snapshot is current and still exists, Quick Save overwrites it and
  Quick Load loads it;
- otherwise both use the dedicated quick slot
  `SD:/ATARI/QuickSave.sav`.

Quick Save does not change which snapshot is current. If it used
`QuickSave.sav`, that file stays the fallback until a named snapshot is saved or
loaded in the OSD. Quick Load does not change the current snapshot either.

A quick action has no on-screen message while the OSD is closed; success and
failure are written to the runtime log. A quick load with no file to load logs a
failure and leaves the machine running.

What a snapshot does **not** include is the mounted media. Disk, cartridge and
cassette images are re-mounted from the settings when the emulator starts, so
after loading a snapshot the machine has the right memory and chip state, but if
you have swapped disks since the snapshot was taken, the snapshot's view of
"which disk is in drive 1" is not restored. Mount the same images before loading
a snapshot if it matters.

Snapshots are larger than you might expect — roughly 440 KB for a 320 kB
machine, 710 KB for 576 kB and 1.2 MB for 1088 kB, because the whole of the
emulated RAM is stored uncompressed. That is
why the emulator raises the core's snapshot buffer size; see
[Atari800 integration](atari800-integration.md#changes-to-upstream).

### Volume and screen shortcuts

The other meta actions also have no default bindings; bind them the same way:

```ini
U(Win+Up)   = A(Meta_VolumeUp)
U(Win+Down) = A(Meta_VolumeDown)
U(Win+M)    = A(Meta_Monitor)
U(Win+F)    = A(Meta_FileManager)
U(Win+L)    = A(Meta_ViewLog)
```

The volume keys move the Sound volume in 5% steps and show the new level for
about a second, including when the volume is already at 0% or 100%. The screen
keys open the Monitor, File manager or Runtime log directly. Escape (or `Q` in
the Monitor) from a screen opened that way closes the whole OSD and returns to
the machine; `F12` does the same.

---

## Resetting

Four ways, and they are not interchangeable:

| Action | Where | What it does |
|---|---|---|
| Warm reset | Menu → Warm reset | Presses the emulated Reset button. Programs keep their memory. |
| Cold reset | Menu → Cold reset | The CPU's RESET line: PIA, ANTIC and the CPU are reset and the OS cold-starts. RAM keeps its contents, and POKEY and GTIA keep their registers — on a real machine neither chip has a reset pin. |
| Power cycle | Menu → Power cycle | A new machine: RAM cleared, every chip at its power-up state, the ROMs loaded again, and the media mounted again from the settings. |
| Restart Pi | Menu → Restart Pi | Restarts the whole Raspberry Pi. The emulator's main loop returns `ShutdownReboot`, and Circle reboots the board; the emulator then starts again from the card. |
| Power-on | Power the Pi off and on | The emulator starts with the settings file, and re-mounts the media |

Cold reset is enough for most things. It is not enough when the software that was
running left a chip in a state the OS reads while booting. GTIA is the usual
culprit: a program that masks a console key out of it leaves the machine believing
that key is held, so a cold reset boots as though OPTION were down — BASIC is
skipped, and with nothing in the drive the boot ends in BOOT ERROR. Power cycle
clears that, because it builds the machine again rather than resetting it.

Inserting or removing a cartridge applies a cold start automatically, because that
is what a real Atari does when a cartridge is plugged in or taken out. The reset
is deferred until the OSD menu closes, so it happens once after the menu has
released the machine.

An ordinary warm reset — the Reset button on a real machine — is also available
as **F10** on a USB keyboard.

---

## Boot recovery

If a setting prevents normal start-up, power the Pi off, hold **Shift+Control**
on the USB keyboard, and power it on again. The emulator restores all settings
to their defaults, saves them, and restarts the Pi once. Release the keys after
the restart; a `bootreset.flag` marker prevents the reset from repeating.

## The settings file

`SD:/ATARI/settings.cfg` is created on first run and rewritten whenever you
change something in the OSD. It is plain text. Use the OSD for any setting that
appears there; this section documents the file for reference and for
configuration-only entries such as `SYSTEM_DIR` or custom media paths:

```ini
# Atari XL/XE emulator settings
# Written automatically whenever a setting is changed in the OSD menu.
# It is safe to edit by hand; unknown lines are ignored.

MACHINE=0
RAM_KB=64
VIDEO=0
ARTIFACT=0
SOUND=1
VOLUME=80
STEREO=0
AUDIO_OUTPUT=HDMI
RESOLUTION=0
CROPPING=0
ASPECT=4:3
KEYBOARD=0
NUMPAD_CURSOR=1
CONTINUE_ON_BRK=1
STATIC_OSD=1
PAUSE_ON_OSD=1
OSD_THEME=BLUE
JOY_INTERFACE=USB
JOY_SWAP=0
CRASH_ACTION=COLOURS_RESTART
DISK1_PATH=USB:/disks/BOUNTYBOB.ATR
DISK1_READONLY=0
DISK2_PATH=
DISK2_READONLY=0
CARTRIDGE=
CASSETTE=
CASSETTE_READONLY=1
USER_DIR=SD:/USERDATA
SYSTEM_DIR=SD:/ATARI
```

| Key | Values |
|---|---|
| `MACHINE` | 0 = XL, 1 = XE. An old value of 2 (XE GS) is loaded as XE. |
| `RAM_KB` | 64, 128, 192, 320 (RAMBO), 321 (Compy Shop), 576, 1088 |
| `VIDEO` | 0 = PAL, 1 = NTSC |
| `ARTIFACT` | 0 = off (default), 1 = NTSC old, 2 = NTSC new, 3 = PAL simple, 4 = PAL accurate |
| `SOUND` | 0 or 1 |
| `VOLUME` | 0 to 100 |
| `STEREO` | 0 or 1 — two POKEYs |
| `AUDIO_OUTPUT` | `HDMI`, `JACK` or `BOTH` — the same setting as the menu's Sound → Output; it takes effect the next time the Pi is switched off and on |
| `RESOLUTION` | 0 = 1280x720, 1 = 1920x1080, 2 = 1024x768, 3 = 720x480 (480p), 4 = 720x576 (576p) — the same setting as the menu's Screen → Resolution; it takes effect the next time the Pi is switched off and on. On a Pi 5 it is always 1 (1920x1080) |
| `CROPPING` | 0 = Off, 8, 16, 20 or 24 = remove that many rows from both the top and bottom; the same setting as Screen → Cropping, applied at once. Integer 2X/3X/4X modes ignore it |
| `ASPECT` | `4:3`, `2X`, `3X` or `4X` -- the same setting as the menu's Screen -> Aspect ratio, applied at once. `4:3` is the native mode: 4:3 with Cropping Off, 10:7 with 8 lines, 20:13 with 16, 8:5 with 20, 5:3 with 24. `4X` needs a display that can hold 1344x960, so in practice 1080p |
| `SCANLINES` | 0 or 1 — the scanline effect; the same setting as the menu's Screen → Scanlines, applied at once |
| `SCANLINE_FACTOR` | 85, 90 or 95 — brightness of the dim bands in per cent; the same setting as Screen → Scanline factor, applied at once |
| `KEYBOARD` | 0 = USB keyboard, 1 = ATARI keyboard through the Pico USB adapter; `usbkeys.cfg` applies only to mode 0 |
| `NUMPAD_CURSOR` | 0 or 1 — keypad arrows act as cursor keys |
| `CONTINUE_ON_BRK` | 0 or 1 — 1 (the default) runs BRK as the machine does; 0 treats BRK as a diagnostic stop (the Monitor when `CRASH_ACTION=MONITOR`, otherwise a reported frame error) |
| `STATIC_OSD` | 0 or 1 — 1 (the default) draws the menu over a frozen picture on an opaque panel; 0 repaints and tints the picture behind it, which costs noticeably more |
| `PAUSE_ON_OSD` | 0 or 1 — 1 (the default) stops the emulated machine while the menu is open and resumes it on close; 0 keeps it running behind the menu |
| `OSD_THEME` | `BLUE` (default), `RED`, `GREEN`, `BLACK`, `ORANGE`, `PURPLE`, `TEAL`, `MAGENTA`, `LAGOON`, `SUNSET`, `MEADOW`, `LILAC`, `CRANBERRY`, `COCOA`, `OCEAN`, `OLIVE` or `RANDOM` — colour of the OSD bars, cursor and panel; `RANDOM` chooses one of the sixteen fixed themes each time the OSD opens; the same setting as Other options → OSD theme |
| `JOY_INTERFACE` | `USB`, `GPIO` or `KEYBOARD` — which interface feeds the two joystick ports; the same setting as the menu's Joysticks → Interface, and it takes effect the next time the Pi is switched off and on |
| `JOY_SWAP` | 0 or 1 — 1 exchanges the two joystick ports, and takes effect immediately |
| `CRASH_ACTION` | `COLOURS_RESTART` (default), `RESTART`, `HALT` or `MONITOR` — what happens after a CPU crash; the same setting as Other options → CPU crash. `MONITOR` opens the 6502 Monitor at the faulting instruction |
| `DISK1_PATH` … `DISK4_PATH` | a path, or empty for "no disk in this drive" |
| `DISK1_READONLY` … `DISK4_READONLY` | 0 or 1 |
| `CARTRIDGE` | a path, or empty |
| `CASSETTE` | a path, or empty |
| `CASSETTE_READONLY` | 0 or 1 |
| `USER_DIR` | which volume media live on; the OSD row offers `SD:` (the default) or `USB:`. The browser also stores its last directory here |
| `SYSTEM_DIR` | where the emulator's own files are, e.g. `SD:/ATARI` |

A missing or damaged file is not fatal: the defaults are used, unknown lines are
ignored, and a value that cannot be parsed leaves the default in place. This
means you can leave comments in the file, and a half-written file still yields
everything that was intact.

One consequence of that rule is worth spelling out, because it affects anyone
upgrading: `USB_JOYSTICKS` and `GPIO_JOYSTICKS` — the two switches this version
replaced with `JOY_INTERFACE` — are **no longer read at all**. An older file still
carrying both, set to 1, therefore leaves the interface at its default, which is
**USB gamepads**. That is deliberate: honouring the old pair would put existing
users onto the GPIO interface, and the two 9-pin ports have never been the ones
being used.

### `CONTINUE_ON_BRK`

`CONTINUE_ON_BRK=1`, the default, is what the machine does: BRK pushes the return
address, sets the I flag and jumps through the vector at `$FFFE`. Programs that
use BRK deliberately depend on that — MAC/65's **DDT** is the classic example,
where BRK is how the debugger regains control at a breakpoint.

`CONTINUE_ON_BRK=0` is a diagnostic. The emulation core is a library that can be
built to treat BRK as "the program has ended". With a restart or halt crash
action, a frame that executes one is abandoned, and the log says:

```
Frame error: the emulated machine executed a BRK instruction
```

The same BRK is hit again on the next frame. With `CRASH_ACTION=MONITOR`,
the BRK instead stops the CPU at the instruction and opens the 6502 Monitor;
nothing is executed until you resume or change the setting. It is available
both in this file and as **Other options → Continue on BRK**.

Use it when a crashing program ends somewhere you cannot explain and you want
the first BRK reported.

Paths use a volume prefix: `SD:` for the SD card, `USB:` for the USB drive.

### Ranges worth knowing

- `RAM_KB=256` is **not** accepted, and is not offered in the menu. The
  Atari800 core has no 256 kB RAM configuration — its valid sizes are 64, 128,
  192, 320 RAMBO, 320 Compy Shop, 576 and 1088. The 576 and 1088 kB modes are
  the core's standard XE memory expansions; they are not Ultimate 1MB
  emulation.
- `VOLUME` is applied at once, but the POKEY mixer latches it when it is
  initialised, so the emulator re-runs the sound setup after a change. That is
  handled for you.

---

## Keyboard shortcuts at a glance

With a USB keyboard (Mode 1):

| USB key | Atari key |
|---|---|
| F5 | Help |
| F6 | Start |
| F7 | Select |
| F8 | Option |
| F9 | Break |
| F10 | Reset (warm); Shift+F10: power cycle |
| F12 | **OSD menu** |
| Arrows | Atari cursor keys |
| Left Ctrl | CONTROL |
| Left Shift | SHIFT |
| Caps Lock | CAPS |
| Num Lock | INVERSE |

Full tables, including every letter, digit and punctuation key, are in
[Keyboard: USB](keyboard-usb.md). Any of them can be moved to another USB key
with **F12 → Other options → Edit USB key bindings**.

On the **main OSD screen** only:

| Key | Action |
|---|---|
| `S` | save the current snapshot |
| `L` | load the last snapshot; if none, open the Load-snapshot browser |

A successful S or L closes the OSD. A failed save or load leaves it open with the
error message.

With a real Atari keyboard connected through the **Pico adapter**, the keyboard
appears as a USB keyboard: every key behaves as it does on the real machine, and
**Shift+Help** opens the menu. See
[connecting a real Atari keyboard](keyboard-atari.md).

---

## Joysticks

Controllers work with no setup at all: plug in a USB gamepad, or wire a real
9-pin joystick to the GPIO header, and it is read.

There are **two** controller inputs, because an XL/XE has two ports: `STICK(0)`
and `STICK(1)`. A gamepad's D-pad or left stick gives the four directions, and any
of its action buttons fires. Which interface is in use — two USB gamepads or the
two 9-pin ports — and whether the two ports are swapped, is chosen in the menu:
**F12 → Joysticks**.

A real Atari keyboard on the **Pico adapter** is a USB keyboard and does not
conflict with the GPIO joystick ports. USB gamepads work either way. See
[Joysticks](joystick.md#the-pin-budget) for the wiring tables.

---

## Performance

The emulator paces itself to the emulated machine's real frame rate: 49.86 Hz
for PAL, 59.92 Hz for NTSC.

> **The frame-rate readout in the menu is the target rate, not a measurement.**
> It shows 49.86 or 59.92 according to the selected video standard, and it
> cannot read low. The **measured** rate is in the runtime log instead:
> `SD:/ATARI/runtimelog.txt` carries a `stats` line every 30 seconds with
> the achieved frame rate and frame count, the number of pictures that were
> skipped because a frame did not fit (only when there were any), and the budget:
> `frame` is the work of an average frame — emulation, fill and the OSD — and
> `pace` is the sleep that keeps the emulator at its target rate. See
> [Getting diagnostic information](troubleshooting.md#getting-diagnostic-information).

A low `stats` figure means the emulation itself is being starved. A normal frame
rate with a `skipped` count means only the display is struggling: the emulated
machine keeps its 50 or 60 frames a second and the picture updates less often.
A large `pace` is healthy, not a problem: it is the time the frame had to spare.
`frame` above 20 ms (PAL) or 16.7 ms (NTSC) is the warning, and `pace` heading
towards zero says the same thing is starting.

If it struggles:

- Build the optimised profile for the board (`kernel64-pi4`
  for a Pi 4).
- Turn off the accurate PAL blending (`ARTIFACT=4`) and use simple blending
  (`3`) or none (`0`).
- Use NTSC rather than PAL for software that does not care; it is a slightly
  cheaper frame and many games were written for it.
- Keep the resolution at 1280x720 rather than 1920x1080. The picture is drawn in
  the framebuffer, so the cost is proportional to its area: 1080p is 2.25 times
  the pixels of 720p, and on a Pi Zero 2 W that difference is the whole frame
  budget — the picture fill alone goes from about 4.8 ms to about 10.8 ms, and
  the adaptive skip starts leaving every second picture undrawn.
  The Pi 5 is the exception: its resolution is fixed at 1920x1080 because the
  Circle firmware framebuffer cannot change the HDMI mode.
- On a slow board, leave **Static OSD** on (the default) in **Other options** so that opening the menu does not have to
  repaint the picture behind it.

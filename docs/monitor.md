# The 6502 Monitor

Open **F12 → Machine and memory → Monitor**. The Monitor is a text console and
assembler built into the OSD. It needs a USB keyboard, pauses the emulated
machine while it is on screen, and is not closed by the normal five-minute OSD
timeout.

The top line always shows `PC`, `A`, `X`, `Y`, `SP`, `P` and the flag bits. The
console below it accepts DDT-style commands; all addresses and values are
hexadecimal. The current address pointer starts at the stopped PC.

## Leaving and returning

- **G** resumes execution. With no breakpoint enabled, this is the ordinary
  emulation path. With breakpoints enabled, execution stops and the Monitor
  opens again when a breakpoint is reached.
- **I** executes one instruction (or the requested number) and reopens the
  Monitor at the next instruction boundary, where the next instructions are
  disassembled automatically. A breakpoint can also stop a multi-instruction
  step early.
- **Q** or **Esc** leaves the console. A manually opened Monitor returns to
  Machine and memory. A Monitor opened by a breakpoint disarms execution
  checking, lets the interrupted frame finish, and then reopens the ordinary
  OSD at the first frame boundary. A fault stop also opens the ordinary OSD,
  but holds the CPU at the fault while it is open; see below.

Breakpoints and the current source buffer stay in Monitor memory through **G**
and through stops. The source's file name and modified flag also survive the
round trip, but nothing is written to the SD card until the editor's Save
command is used. Breakpoints are not stored in `settings.cfg` or on the SD card.

The runtime log records the deliberate lifecycle actions: `Monitor: opened`
when the Monitor is selected, `Monitor: continue at PC 0x....` when **G**
resumes execution, and `Monitor: closed` when **Q**/**Esc** leaves it or F12
closes it. **I** steps and automatic breakpoint returns do not add entries, and
the trap Monitor's internal OSD open/close transitions are not logged as OSD
sessions.

After an ordinary **G** (with no enabled breakpoint), return to the Monitor with
**F12 → Machine and memory → Monitor**. The next execution stop returns
automatically; the source, symbols, breakpoints and pointer survive the round
trip.

## Crash and diagnostic stops

When **Other options → CPU crash** is **Monitor** (`CRASH_ACTION=MONITOR`), the
illegal 6502 crash opcodes (CIM) no longer abandon the frame. The CPU stops at
the faulting instruction and the Monitor opens with
`Stopped: CPU fault at XXXX`, its instruction disassembled. With **Continue on
BRK** off (`CONTINUE_ON_BRK=0`), a BRK stops the same way with
`Stopped: BRK at XXXX`. The runtime log records `Monitor: CPU fault at XXXX` or
`Monitor: BRK at XXXX`.

The PC is left at the faulting instruction, and the ordinary commands work:
examine or deposit memory, change registers or PC, assemble, set breakpoints,
then **G** to continue or **I** to step. If the cause is still present when
execution resumes, the Monitor stops again. Fixing it means patching the
instruction or its data, changing PC, or — for a diagnostic BRK — turning
Continue on BRK back on. BRK with Continue on BRK on is a normal instruction
and is not trapped.

**Q** or **Esc** from a fault stop opens the ordinary OSD and leaves the
machine stopped at the fault, so the same instruction does not immediately
reopen the Monitor. The logs are not archived and the media settings are not
cleared; those are behaviours of the other crash actions. Closing that OSD
lets the fault enter the Monitor again. A reset or power cycle replaces the
stopped machine and releases the hold.

Only the two sites that would otherwise abandon the frame are checked: the
illegal/CIM opcode and the diagnostic BRK. Normal instructions, including
normal BRK handling, run the ordinary loop with no per-instruction Monitor
check.

## Console commands

| Command | Action |
|---|---|
| `E [addr [end]]` | Examine memory. With no arguments or only `addr`, shows 64 bytes (eight rows of eight) starting at the current pointer or `addr`; the default range wraps at `$FFFF` to `$0000`. With `end`, shows that inclusive range, limited to 256 bytes per command; an explicit range must not cross the 16-bit boundary. |
| `L [addr [count]]` | Disassemble `count` instructions (default 16, maximum 64) starting at the pointer or `addr`. |
| `D addr, bytes...` | Deposit up to six hex bytes at `addr`, then set the pointer to the address after the last byte. The comma after `addr` is required. Values may be separated by spaces or commas; an odd final nibble is accepted as a low nibble, so `D 2000, 01AAB` writes `01 AA 0B` at `$2000`. |
| `G [addr]` | Go, optionally setting PC first. |
| `I [count]` | Execute `count` instructions (default one) and stop again. |
| `* addr` | Set PC without executing anything. The Monitor pointer also moves to `addr`, which becomes the default address for `E`, `L` and `S`. |
| `R [reg value]` | Show the registers, or set `PC`, `A`, `X`, `Y`, `S`/`SP` or `P`. |
| `B n,addr` | Set breakpoint slot 1–8 to `addr`. |
| `B n,` | Clear that breakpoint slot. |
| `B` | List the active breakpoints. |
| `S bytes...` | Search forward from the pointer for up to six bytes, using the same side-effect-free reads as `E`. |
| `A` (or `EDIT`) | Open the assembler source editor. |
| `ASM [origin]` | Assemble the current source. |
| `CLS` | Clear the console lines. The register line and prompt remain. |
| `H` or `?` | Show the command summary. |
| `Q` | Leave the Monitor. |

The space between a single-letter command and its argument is optional, so
`G5000` and `G 5000` are the same. This also applies to `E5000`, `L5000 4`,
`D5000, 01 02`, `I3`, `RPC 5000`, `B1,5000`, `S0102` and `*5000`. Multi-letter
commands keep their names; `ASM` still takes its origin after a space.

`G` at a breakpoint executes the instruction at the stopped PC once before
checking breakpoints again, so the same address does not trap forever. **I**
always executes at least the stopped instruction.

### Command history

The console keeps the last 128 non-empty commands. **Up** and **Down** recall
them; Shift+Up/Down still scrolls the output. Returning Down past the newest
entry restores the line that was being typed. Recalled lines can be edited
before Enter; the stored history entry itself is not changed unless the edited
line is executed again. History survives **G**, breakpoint stops and reopening
the Monitor for the power session, and is not saved to the SD card.

### Memory read and write rules

`E`, `L`, disassembly and `S` read the **current Atari memory map**. They use
the core's side-effect-free path: they see RAM, ROM, cartridge and banked
memory as currently mapped, and hardware register values without clearing IRQ
flags or otherwise disturbing a device.

`D` and bytes emitted by the assembler use the **normal Atari write map**:

- RAM is changed;
- ANTIC, GTIA, PIA, POKEY and cartridge control addresses receive the same write
  they would receive from the CPU;
- ROM, BASIC ROM and read-only register bits ignore the write;
- only the currently selected bank is visible.

There is no confirmation prompt, write guard, readback check or undo. A write
to a hardware register can make the machine misbehave or crash as soon as it
runs. To reach RAM hidden underneath a ROM, switch that ROM out using the
machine's normal banking first. The Monitor does not expose hidden physical
memory outside the current 16-bit map.

## Source editor and assembler

**A** opens the source editor inside the same OSD panel used by
`usbkeys.cfg`. Line numbers appear automatically in the left gutter. They are
generated from the line breaks and are **not stored in the source**: there are
no line numbers to type, and the numbers follow insertions and deletions.

The editor uses the arrow keys, Backspace and Delete. At the first character of
a line, Left wraps to the last character of the previous line. Space and
Backspace repeat while held. Caps Lock toggles letter case while a text field
is active, and pressing Enter repeats the leading indentation that is before
the cursor on the new line. Whitespace after the cursor moves with the rest of
the line and is not duplicated.

### Selection and clipboard

| Key | Action |
|---|---|
| Shift+Left/Right/Up/Down | Extend the selection |
| Ctrl+A | Select the whole source |
| Ctrl+C | Copy the selection |
| Ctrl+X | Cut the selection |
| Ctrl+V | Paste at the cursor, replacing a selection |
| Ctrl+Up / Ctrl+Down | Page the source up/down |
| Esc | Clear the selection; without one, leave the editor |

A selection runs between an anchor and the cursor. Ordinary movement cancels
it: Left/Right collapse to the start/end, while Up/Down collapse and then move.
Typing, Enter, Tab or paste replaces an active selection; Backspace/Delete
removes only the selection. Copy leaves the selection in place; Cut removes it
and marks the source modified. With no selection, Ctrl+C and Ctrl+X report
`Nothing selected.`; an empty clipboard reports `Clipboard is empty.` Paste
refuses to exceed the 256 KiB source limit and leaves the buffer unchanged when
it does. Held Shift+arrow selection and Ctrl+Up/Down paging repeat with their
modifiers intact.

The clipboard is internal to the Monitor, not the PC or emulated Atari
clipboard. It survives source loads, closing the editor and reopening the
Monitor; it is lost at host power-off. It is allocated on the heap only when
first used. Copied text keeps line breaks as LF, and generated line numbers are
never included. A selected line break is shown by highlighting the blank
end-of-line cell.

**F5** assembles. On success, a named source with unsaved changes is saved to
its file before the editor closes and returns to the console. If that save
fails, the editor stays open with the save error. A new source that has no file
name closes without prompting for one, as before. On assembly failure the
editor stays open, the cursor moves to the first error line in the main source,
and the error message appears on the status row below the source. All
diagnostics remain in the console output when the editor is left. **Esc**
returns without assembling. `ASM [origin]` does the same from the console. The
origin defaults to the current Monitor pointer; `*=`/`.ORG` in the source
changes it.

### Source files

The reserved row below the source is the file status row. Normally it shows the
current source file relative to the active user directory, or `(unsaved)`; a
leading `*` means the buffer has been edited since it was loaded or saved.
Prompts and file-operation results appear in the same row.

| Key | Action |
|---|---|
| `Ctrl+L` | Open the source-file picker |
| `Ctrl+S` | Save the current source; asks for a name if it has none |
| `Ctrl+Shift+S` | Save As |

The Monitor has one source buffer; loading replaces it. Included files remain
read-only.

**Ctrl+L** opens a source-file picker in place of the source code. The header
shows the current directory and the selected position. The list shows `../`
when a parent exists, subdirectories with a trailing `/`, and regular files
with their sizes. The listing comes from the same storage view used by the OSD
browser; the source buffer is untouched while browsing.

| Picker key | Action |
|---|---|
| Up / Down | Move the highlight, repeating while held |
| Shift+Up / Shift+Down | Page through the list |
| Enter | Enter the selected directory, or load the selected file |
| Typing | Filter files and directories by case-insensitive substring |
| Left / Right, Backspace, Delete | Edit the field |
| Esc | Close the picker and return to the editor |

The field is labelled `Find:`. Typing a `/` or `:` switches it to `Path:`; the
list becomes a hint and Enter resolves the typed path against the directory
currently shown. `SD:` and `USB:` paths are absolute, and `D:`/`D1:` retain
their active-user-volume meaning. A typed directory is entered; a typed file is
loaded. Entering a directory clears the field. An empty directory, a filter
with no matches, an unavailable volume and a truncated listing each show their
own message.

Relative names in the picker resolve against the directory currently shown; the
initial directory is that of the current source file, or the active user
directory (`SD:/USERDATA` by default, or `USB:`) when no file is associated.
Directories are not created by the Monitor, and extensions are neither required
nor appended. A new Save As suggests `SOURCE.ASM`; otherwise the current file
name is suggested, and the first typed character replaces that suggestion. Save
As keeps its text prompt.

- **Load** reads the whole file before replacing the buffer. A failed load
  leaves the current source, path, cursor and modified flag untouched, and
  leaves the picker open with the reason. A successful load closes the picker,
  sets the file name, moves the cursor to the top, clears the previous assembly
  diagnostic and clears the modified mark. A final line with no newline is
  accepted.
- **Save** on a named source overwrites it directly. If the source has no name,
  Ctrl+S opens the Save As prompt. Save As confirms before overwriting a
  different existing file; choosing `N` returns to the name prompt. A failed
  write leaves the source marked modified. **F5** saves a named, modified
  source after a successful assembly; an unnamed source is not prompted to
  save.
- **Unsaved changes:** Ctrl+L first shows `Unsaved changes: S save, D discard,
  Esc cancel`. `S` saves and then opens the picker; if the source is unnamed it
  asks for a name first. `D` proceeds to the picker, but the old buffer is only
  discarded if the replacement actually loads. Esc cancels without changing
  anything.
- **Esc** from the editor returns to the console without saving; if a selection
  is active, the first Esc clears it and the second returns. The source, its
  file name and its modified flag remain in memory for the power session,
  including across `G`, breakpoint stops and reopening the Monitor. They are
  lost at power-off unless saved.

Source files are plain text. On load, CRLF and lone CR line endings are converted
to LF, a leading UTF-8 BOM is ignored, and a file containing a NUL byte is
rejected as binary. Saving writes the editor buffer with LF endings, no BOM and
no added final newline. Line numbers remain generated and are never stored. The
main source buffer is limited to 256 KiB; larger files are refused and editing
stops at the same limit.

The runtime log records successful loads and saves with the resolved path and
byte count, and records failures. `.INCLUDE` still reads plain-text,
non-tokenized files. For a relative include it searches the directory of the
main source file first, then the active user volume (`D:filename` means the
user volume, and `SD:`/`USB:` paths are absolute). The assembler's include
callback does not know which included file asked, so a relative include inside
an included file uses the same base search rather than that included file's
directory.

The assembler targets the NMOS 6502 and accepts MAC/65 source syntax without
line numbers. It supports:

- all 151 official 6502 mnemonics and addressing modes, rejected 65C02-only
  forms, and automatic zero-page/absolute selection;
- labels (up to 127 significant characters), `?` local labels and `.LOCAL`;
- MAC/65 expressions with `[ ]` grouping, `$` hex, character constants, current
  PC `*`, unary `<` and `>`, comparisons and logical/bitwise operators;
- `*=`/`.ORG`, `=`, `.=`, `.BYTE`, `.SBYTE`, `.CBYTE`, `.DBYTE`, `.WORD`,
  `.DS`, `.FLOAT`, `.IF`/`.ELSE`/`.ENDIF`, `.MACRO`/`.ENDM` and its `%0`, `%n`,
  `%$n` parameters, `.INCLUDE`, `.END`, `.ERROR`, `.TITLE`, `.PAGE` and `.OPT`;
- multiple passes: forward labels, branches and macros resolve before any byte
  is written. A source error produces no writes. The final pass writes directly
  through the same `MEMORY_PutByte` path as `D`;
- `.OPT OBJ` and `.OPT NO OBJ`. Emission is on by default, so `.OPT OBJ` is
  supported but not required.

Listing-only directives such as `.OPT LIST`, `.OPT XREF`, `.TITLE` and `.PAGE`
are accepted without changing the console output. The following MAC/65
administrative features are **not** implemented: `.SET`, `.TAB` and tokenized
`.INCLUDE` files. Macro-local labels are not visible outside their expansion,
macro parameter numbers must be decimal, and `.DEF`/`.REF` are evaluated within
the current pass. Undocumented opcodes can still be emitted with `.BYTE`.

## Performance and memory

While the Monitor is on screen the machine is paused, so drawing the console
costs no emulated frame time. The console redraws only on input.

The ordinary CPU instruction loop has no per-instruction Monitor check;
`CPU_GO` dispatches only at the CIM and diagnostic-BRK fault sites described
above. Instruction stepping and breakpoints use a separately compiled debug CPU
loop. When execution debugging is armed, the debugger
replaces the first instruction of `CPU_GO` with a branch to that loop and
restores it when disarmed, so ordinary emulation and an ordinary **G** run the
original loop without an added test. The Monitor's source, symbols, console and
output lines are heap allocations created only when used. The source file name,
file prompt, source picker and message state live inside the same heap-allocated
Monitor object, adding no BSS. The picker uses the storage layer's existing
directory view rather than copying entry names. Loading uses one temporary heap
buffer of at most 256 KiB and frees it after a successful swap; saving writes
the editor buffer directly
and checks every write, flush and close. The assembler has no BSS buffers, and
the debugger's own state occupies 84 bytes of BSS. Command
history is a 16 KiB heap buffer allocated on the first stored command; it adds
no BSS. The clipboard is a heap buffer allocated on the first copy or cut and
grows as needed; it also adds no BSS.

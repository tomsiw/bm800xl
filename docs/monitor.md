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
  OSD at the first frame boundary.

Breakpoints and source stay in Monitor memory through **G** and through stops.
They are not stored in `settings.cfg` or on the SD card.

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

The editor uses the arrow keys, Shift+Up/Down to page, Backspace and Delete.
Space and Backspace repeat while held. Caps Lock toggles letter case while a
text field is active, and pressing Enter repeats the current line's leading
indentation on the new line.
**F5** assembles. On success the editor closes and returns to the console; on
failure it stays open, the cursor moves to the first error line in the main
source, and the error message appears on the status row below the source. All
diagnostics remain in the console output when the editor is left. **Esc**
returns without assembling. `ASM [origin]` does the same from the console. The
origin defaults to the current Monitor pointer; `*=`/`.ORG` in the source
changes it.

Source is plain ASCII text and stays in emulator memory for the current power
session. It is not automatically saved to the SD card. `.INCLUDE` reads
plain-text files from the active user volume (`SD:/USERDATA` by default, or
`USB:`); `D:filename` is treated as a file on that volume. Included files are
not tokenized MAC/65 files.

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

The normal CPU instruction loop has no Monitor check, and `CPU_GO` contains no
dispatch of its own. Instruction stepping and breakpoints use a separately
compiled debug CPU loop. When execution debugging is armed, the debugger
replaces the first instruction of `CPU_GO` with a branch to that loop and
restores it when disarmed, so ordinary emulation and an ordinary **G** run the
original loop without an added test. The Monitor's source, symbols, console and
output lines are heap allocations created only when used. The assembler has no
BSS buffers, and the debugger's own state occupies 76 bytes of BSS. Command
history is a 16 KiB heap buffer allocated on the first stored command; it adds
no BSS.

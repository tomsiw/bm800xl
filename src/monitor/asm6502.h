#ifndef MONITOR_ASM6502_H
#define MONITOR_ASM6502_H

/*
 * asm6502.h -- self-contained MAC/65-style 6502 assembler and disassembler.
 *
 * Freestanding C++17: no STL, no stdio, no exceptions/RTTI.  The only dynamic
 * storage is malloc/realloc/free owned by the opaque Impl object; the opcode
 * table below is the only sizeable read-only data.  Nothing is emitted until
 * the whole source has been validated, and the emit callback is called only
 * during the final (emission) pass.
 *
 * ---------------------------------------------------------------------------
 * Public API
 * ---------------------------------------------------------------------------
 *
 *   CAsm6502 asm;
 *   asm.SetEmitHandler(EmitFn, ctx);        // optional, called on final pass
 *   asm.SetDiagHandler(DiagFn, ctx);        // optional, line + short message
 *   asm.SetIncludeResolver(IncludeFn, ctx); // optional, for .INCLUDE
 *   asm.Reset();                            // clear symbols/macros/state
 *   bool ok = asm.Assemble(source, length, initialOrigin);
 *   unsigned value;
 *   bool found = asm.LookupSymbol("NAME", &value);
 *
 * Callbacks:
 *   EmitFn (void *ctx, unsigned addr, unsigned char byte)
 *       Called only while Assemble() is doing its final emission pass, only
 *       for bytes actually produced (NOT for .DS, NOT while .OPT NO OBJ is
 *       in effect).  addr is 0..65535.
 *   DiagFn (void *ctx, unsigned line, const char *msg)
 *       line is the 1-based row inside the source buffer that contains the
 *       offending line.  For lines pulled from a macro expansion it is the
 *       invocation line; for an included file it is the row inside that
 *       included file (messages from included files are prefixed with
 *       "filespec: ").  A line of 0 is used for run-wide errors (out of
 *       memory, non-convergence).  msg is always at most 91 characters.
 *       The callback can be called several times per failing assembly; at
 *       most 64 diagnostics are reported per pass.
 *   IncludeFn (const char *filespec, unsigned *length)
 *       Returns the address/length of the plain-text file to include, or
 *       null if it cannot be supplied.  The assembler does NOT copy or free
 *       this buffer: it must stay valid and unchanged until Assemble()
 *       returns (it may be called once per .INCLUDE per pass, so returning a
 *       cached buffer is recommended).  Nested includes are supported to a
 *       depth of 8 (better than MAC/65's one level) and recursive includes
 *       are rejected.  filespec has surrounding quotes and a leading '#'
 *       removed.
 *
 * Ownership / lifetimes:
 *   - Assemble() never modifies source and never copies the whole source.
 *     It reads it line by line; only the current line, macro bodies and
 *     symbol/macro tables are copied.  A null source with length 0 is empty.
 *   - Assemble() clears all symbols/macros first, so it can be called
 *     repeatedly.  Reset() does the same explicitly and keeps callbacks.
 *   - LookupSymbol() is case-insensitive and sees global labels/equates from
 *     the final pass (macro-local, ?local and scoped names are excluded).
 *     It returns false for unknown/internal symbols.  value may be null.
 *   - SymbolCount()/GetSymbolAt() enumerate the same globals in insertion
 *     order; names are owned by the assembler and remain valid until the
 *     next Reset()/Assemble()/destruction.
 *   - If construction fails (out of memory), Assemble() returns false and
 *     handler setters are harmless no-ops.
 *
 * Disassembler:
 *   unsigned Asm6502Disassemble(unsigned addr,
 *                               unsigned char (*read)(void *, unsigned),
 *                               void *ctx, char *buf, unsigned buflen);
 *   Returns the instruction length (1..3).  Output is uppercase, e.g.
 *   "LDA #$00", "LDA $1234,X", "LDA ($12),Y", "JMP ($1234)", "BNE $2010",
 *   "ASL A"; unknown opcodes print ".BYTE $xx" and return 1.  buf is always
 *   NUL-terminated when buflen > 0 and output is safely truncated if the
 *   buffer is too small.  read() is called only for the bytes the
 *   instruction actually has (addresses wrap at 16 bits).
 *
 * ---------------------------------------------------------------------------
 * Source language (MAC/65 compatible subset, standard NMOS 6502 only)
 * ---------------------------------------------------------------------------
 *   - No line numbers.  A line is:  [label at column 0] [opcode/directive
 *     [operand]] [; comment].  Tabs/spaces separate fields.  Comments start
 *     with ';' outside strings, or a line whose first non-blank character is
 *     '*' (unless that '*' is followed, possibly after spaces, by '=':
 *     "*=$2000", "* = $2000" and "LABEL *= *+4" are all origins).  Case is
 *     insignificant outside
 *     quoted strings and character constants.  A ':' after a column-0 label
 *     is accepted as an extension.  A column-0 token that is a known
 *     mnemonic or macro is treated as an instruction (so "LDA #0" works at
 *     column 0); use "NAME:" when a label collides with a mnemonic/macro.
 *   - Labels: first char letter, '@' or '?'; then letters, digits, '@', '?',
 *     '.', '_'; 127 significant characters max.  '?' labels are local to the
 *     current .LOCAL region (the initial region is 0).  Labels defined in a
 *     macro expansion are automatically local to that expansion; references
 *     resolve to the expansion's label first, then to a global symbol.
 *   - Instructions: all 151 official NMOS mnemonics and all official modes.
 *     Zero page is chosen automatically when the operand is 0..255 and that
 *     mode exists (so forward references also work via the multi-pass
 *     symbol tables, unlike MAC/65); otherwise absolute is used.  A leading
 *     '!' on a direct or indexed operand forces absolute mode, e.g.
 *     "LDA !$12" (an extension: MAC/65 has no force-absolute syntax).  A
 *     unary '<' still means "low byte", so "LDA <label" selects zero page
 *     when the low byte fits.  Accumulator mode accepts "ASL A" or "ASL".
 *     65C02-only mnemonics/modes are rejected.  Undocumented opcodes via
 *     .BYTE only.
 *   - Expressions: decimal, $hex, 'c' or 'c character constants, labels, '*'
 *     (current PC), [ ] grouping (round parentheses are addressing syntax
 *     only), unary - + < > .NOT .DEF .REF, binary * / + - & ! (OR) A or ^
 *     (EOR) and | (OR alias), comparisons = <> < > <= >=, .AND, .OR.
 *     Precedence high-to-low: [ ]; unary; .NOT; * /; + -; bitwise; compare;
 *     .AND; .OR (bitwise was omitted from the manual's precedence table;
 *     atasm places it here).  The manual's own bug (treating >x+y as
 *     >(x+y)) is not reproduced: unary < > bind tighter than +/-.
 *     Arithmetic is 16-bit wrapping.  '.DEF name' / '.REF name' are
 *     evaluated sequentially within the current pass (unlike MAC/65 they do
 *     not peek at the previous pass), which keeps the output deterministic.
 *   - Directives:
 *       *= expr, .ORG expr         set location counter (label gets old PC)
 *       label = expr               equate, defined once
 *       label .= expr              reassignable equate (SET)
 *       .BYTE [+mod,] item,...     bytes; items are expr or "string";
 *                                  expressions must be byte-sized (0..255 or
 *                                  sign-extended $FFxx .. $FFFF) before mod;
 *                                  +mod adds modulo 256 to every byte
 *       .SBYTE ...                 like .BYTE but string chars become Atari
 *                                  screen codes (a-z stay, 0x20..0x5F lose
 *                                  $20, control chars gain $40); numeric
 *                                  expression items are not converted
 *       .CBYTE ...                 like .BYTE but the top bit of the last
 *                                  byte of each string item is inverted
 *       .DBYTE expr,...            words, high byte first
 *       .WORD expr,...             words, low byte first
 *       .DS expr                   advance PC without emitting/writing
 *       .FLOAT c,...               Atari 6-byte BCD float (exp + 5 mantissa
 *                                  bytes), decimal literals only (E notation
 *                                  accepted); zero -> six zero bytes
 *       .IF expr / .ELSE / .ENDIF  conditional assembly (nesting <= 64)
 *       .MACRO name / .ENDM        macros; %0 = arg count, %n = numeric
 *                                  value of arg n (evaluated at call), %$n =
 *                                  string arg n.  Arguments are comma
 *                                  separated and can nest [], () and quotes.
 *                                  Macro definitions cannot nest.  %(expr)
 *                                  and %$(expr) parameter numbers are not
 *                                  supported.
 *       .LOCAL                     start a new ?local-label region
 *       .INCLUDE #file | "file"    via IncludeFn (see ownership above)
 *       .END                       stop assembly immediately (also in
 *                                  includes/macros)
 *       .ERROR ["text" | text]     force an assembly error with that text
 *       .OPT [NO] OBJ | LIST | ERR | EJECT | MLIST | CLIST | NUM | XREF
 *                                  (OBJ/NO OBJ control emission, default ON;
 *                                  all others are accepted and ignored)
 *       .TITLE / .PAGE             accepted and ignored
 *     .FLOAT, .SBYTE and .CBYTE are additional Atari/MAC/65 directives.
 *   - Multi-pass: up to 32 validation/hash passes build the symbol tables
 *     until the global symbol set and a hash of the would-be output are
 *     stable, then one silent validation pass checks all diagnostics, then
 *     the emission pass calls the emit callback directly.  Any source error
 *     found in validation means zero emit callbacks.  '.OPT NO OBJ' regions
 *     still advance PC and define labels but produce no callbacks.
 *
 * Known gaps versus full MAC/65: no .SET/.TAB/.DC/.REPT/.INCBIN/.IFDEF,
 * no parenthesised parameter numbers, no macro labels visible outside their
 * expansion, no line-numbered/tokenized source, no .FLOAT expressions, and
 * bitwise-operator precedence is inferred (see above).  Error messages are
 * English and short enough for an OSD status line.
 */

class CAsm6502 {
public:
    typedef void (*EmitFn)(void *ctx, unsigned addr, unsigned char byte);
    typedef void (*DiagFn)(void *ctx, unsigned line, const char *msg);
    typedef const char *(*IncludeFn)(void *ctx, const char *filespec, unsigned *length);

    CAsm6502();
    ~CAsm6502();
    CAsm6502(const CAsm6502 &) = delete;
    CAsm6502 &operator=(const CAsm6502 &) = delete;

    void SetEmitHandler(EmitFn fn, void *ctx);
    void SetDiagHandler(DiagFn fn, void *ctx);
    void SetIncludeResolver(IncludeFn fn, void *ctx);

    /* Clear symbols, macros and assembly state; callbacks are kept. */
    void Reset();

    /* Assemble source (not modified) from initialOrigin.  Returns true only
       when the source had no errors and every would-be byte was emitted. */
    bool Assemble(const char *source, unsigned length, unsigned initialOrigin);

    /* Look up a global symbol from the last pass. */
    bool LookupSymbol(const char *name, unsigned *value) const;

    /* Enumerate global symbols from the last pass (insertion order). */
    unsigned SymbolCount() const;
    bool GetSymbolAt(unsigned index, const char **name, unsigned *value) const;

private:
    struct Impl;
    Impl *impl_;
};

/* Disassemble one instruction at addr.  Returns its length (1..3). */
unsigned Asm6502Disassemble(unsigned addr,
                            unsigned char (*read)(void *ctx, unsigned addr),
                            void *ctx, char *buf, unsigned buflen);

#endif /* MONITOR_ASM6502_H */

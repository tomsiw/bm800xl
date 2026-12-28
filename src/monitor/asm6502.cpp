/*
 * asm6502.cpp -- MAC/65-style 6502 assembler + disassembler.
 * See asm6502.h for the public API and the supported language.
 */
#include "asm6502.h"

#include <stdlib.h>
#include <string.h>
#include <stdint.h>

namespace {

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

const unsigned kMaxName = 127;
const unsigned kMaxMsg = 91;
const unsigned kMaxFrames = 64;
const unsigned kMaxCond = 64;
const unsigned kMaxMacroDepth = 16;
const unsigned kMaxIncludeDepth = 8;
const unsigned kMaxPasses = 32;
const unsigned kMaxReportedErrors = 64;
const unsigned kMaxArgs = 63;
const unsigned kKeyCap = 192;

/* ------------------------------------------------------------------------- */
/* Small text helpers                                                        */
/* ------------------------------------------------------------------------- */

inline bool IsSpaceCh(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

inline bool IsDigitCh(char c)
{
    return c >= '0' && c <= '9';
}

inline bool IsAlphaCh(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

inline char UpperCh(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

inline bool IsLabelStart(char c)
{
    return IsAlphaCh(c) || c == '@' || c == '?';
}

inline bool IsLabelChar(char c)
{
    return IsAlphaCh(c) || IsDigitCh(c) || c == '@' || c == '?' || c == '.' || c == '_';
}

inline bool IsWordChar(char c)
{
    return IsAlphaCh(c) || IsDigitCh(c) || c == '_';
}

inline bool IsIdentChar(char c)
{
    return IsLabelChar(c);
}

bool EqCI(const char *a, unsigned alen, const char *b)
{
    unsigned i = 0;
    for (; i < alen; ++i) {
        if (b[i] == 0)
            return false;
        if (UpperCh(a[i]) != UpperCh(b[i]))
            return false;
    }
    return b[i] == 0;
}

bool EqCIN(const char *a, const char *b, unsigned len)
{
    for (unsigned i = 0; i < len; ++i) {
        if (a[i] == 0 || b[i] == 0)
            return a[i] == b[i];
        if (UpperCh(a[i]) != UpperCh(b[i]))
            return false;
    }
    return true;
}

void CopyUpper(char *dst, const char *src, unsigned len, unsigned cap)
{
    if (cap == 0)
        return;
    unsigned n = len;
    if (n > cap - 1)
        n = cap - 1;
    for (unsigned i = 0; i < n; ++i)
        dst[i] = UpperCh(src[i]);
    dst[n] = 0;
}

const char *SkipSpaces(const char *p)
{
    while (IsSpaceCh(*p))
        ++p;
    return p;
}

char *SkipSpacesMut(char *p)
{
    while (IsSpaceCh(*p))
        ++p;
    return p;
}

/* A bounded message builder.  Diagrams are truncated later to kMaxMsg. */
struct Msg {
    char b[128];
    unsigned len;

    Msg() : len(0) { b[0] = 0; }
    void AddChar(char c)
    {
        if (len + 1 < sizeof(b)) {
            b[len++] = c;
            b[len] = 0;
        }
    }
    void Add(const char *s)
    {
        while (s && *s)
            AddChar(*s++);
    }
    void AddNum(unsigned v)
    {
        char t[12];
        unsigned n = 0;
        if (v == 0) {
            AddChar('0');
            return;
        }
        while (v > 0 && n < sizeof(t)) {
            t[n++] = (char)('0' + (v % 10));
            v /= 10;
        }
        while (n > 0)
            AddChar(t[--n]);
    }
    void AddHex1(unsigned v)
    {
        static const char hex[] = "0123456789ABCDEF";
        AddChar(hex[v & 15]);
    }
    void AddHex2(unsigned v)
    {
        AddHex1(v >> 4);
        AddHex1(v);
    }
    void AddHex4(unsigned v)
    {
        AddHex2(v >> 8);
        AddHex2(v);
    }
};

/* True if p starts with the keyword (case-insensitive) and the keyword is not
   immediately followed by a label character.  p is advanced on success. */
bool ConsumeWord(const char *&p, const char *word)
{
    unsigned n = 0;
    while (word[n])
        ++n;
    if (!EqCIN(p, word, n))
        return false;
    if (IsIdentChar(p[n]))
        return false;
    p += n;
    return true;
}

/* ------------------------------------------------------------------------- */
/* The one canonical NMOS 6502 opcode table (shared by both directions)      */
/* ------------------------------------------------------------------------- */

enum Mode {
    MODE_IMP = 0,
    MODE_ACC,
    MODE_IMM,
    MODE_ZP,
    MODE_ZPX,
    MODE_ZPY,
    MODE_ABS,
    MODE_ABSX,
    MODE_ABSY,
    MODE_IND,
    MODE_INDX,
    MODE_INDY,
    MODE_REL
};

struct OpInfo {
    const char *mnem;
    unsigned char mode;
};

/* Indexed by opcode byte, 256 entries in ascending opcode order.  A null
   mnemonic means the byte is not an official NMOS instruction. */
const OpInfo kOpTable[256] = {
    /* 00 */ {"BRK", MODE_IMP}, {"ORA", MODE_INDX}, {0, 0}, {0, 0},
    /* 04 */ {0, 0}, {"ORA", MODE_ZP}, {"ASL", MODE_ZP}, {0, 0},
    /* 08 */ {"PHP", MODE_IMP}, {"ORA", MODE_IMM}, {"ASL", MODE_ACC}, {0, 0},
    /* 0C */ {0, 0}, {"ORA", MODE_ABS}, {"ASL", MODE_ABS}, {0, 0},
    /* 10 */ {"BPL", MODE_REL}, {"ORA", MODE_INDY}, {0, 0}, {0, 0},
    /* 14 */ {0, 0}, {"ORA", MODE_ZPX}, {"ASL", MODE_ZPX}, {0, 0},
    /* 18 */ {"CLC", MODE_IMP}, {"ORA", MODE_ABSY}, {0, 0}, {0, 0},
    /* 1C */ {0, 0}, {"ORA", MODE_ABSX}, {"ASL", MODE_ABSX}, {0, 0},
    /* 20 */ {"JSR", MODE_ABS}, {"AND", MODE_INDX}, {0, 0}, {0, 0},
    /* 24 */ {"BIT", MODE_ZP}, {"AND", MODE_ZP}, {"ROL", MODE_ZP}, {0, 0},
    /* 28 */ {"PLP", MODE_IMP}, {"AND", MODE_IMM}, {"ROL", MODE_ACC}, {0, 0},
    /* 2C */ {"BIT", MODE_ABS}, {"AND", MODE_ABS}, {"ROL", MODE_ABS}, {0, 0},
    /* 30 */ {"BMI", MODE_REL}, {"AND", MODE_INDY}, {0, 0}, {0, 0},
    /* 34 */ {0, 0}, {"AND", MODE_ZPX}, {"ROL", MODE_ZPX}, {0, 0},
    /* 38 */ {"SEC", MODE_IMP}, {"AND", MODE_ABSY}, {0, 0}, {0, 0},
    /* 3C */ {0, 0}, {"AND", MODE_ABSX}, {"ROL", MODE_ABSX}, {0, 0},
    /* 40 */ {"RTI", MODE_IMP}, {"EOR", MODE_INDX}, {0, 0}, {0, 0},
    /* 44 */ {0, 0}, {"EOR", MODE_ZP}, {"LSR", MODE_ZP}, {0, 0},
    /* 48 */ {"PHA", MODE_IMP}, {"EOR", MODE_IMM}, {"LSR", MODE_ACC}, {0, 0},
    /* 4C */ {"JMP", MODE_ABS}, {"EOR", MODE_ABS}, {"LSR", MODE_ABS}, {0, 0},
    /* 50 */ {"BVC", MODE_REL}, {"EOR", MODE_INDY}, {0, 0}, {0, 0},
    /* 54 */ {0, 0}, {"EOR", MODE_ZPX}, {"LSR", MODE_ZPX}, {0, 0},
    /* 58 */ {"CLI", MODE_IMP}, {"EOR", MODE_ABSY}, {0, 0}, {0, 0},
    /* 5C */ {0, 0}, {"EOR", MODE_ABSX}, {"LSR", MODE_ABSX}, {0, 0},
    /* 60 */ {"RTS", MODE_IMP}, {"ADC", MODE_INDX}, {0, 0}, {0, 0},
    /* 64 */ {0, 0}, {"ADC", MODE_ZP}, {"ROR", MODE_ZP}, {0, 0},
    /* 68 */ {"PLA", MODE_IMP}, {"ADC", MODE_IMM}, {"ROR", MODE_ACC}, {0, 0},
    /* 6C */ {"JMP", MODE_IND}, {"ADC", MODE_ABS}, {"ROR", MODE_ABS}, {0, 0},
    /* 70 */ {"BVS", MODE_REL}, {"ADC", MODE_INDY}, {0, 0}, {0, 0},
    /* 74 */ {0, 0}, {"ADC", MODE_ZPX}, {"ROR", MODE_ZPX}, {0, 0},
    /* 78 */ {"SEI", MODE_IMP}, {"ADC", MODE_ABSY}, {0, 0}, {0, 0},
    /* 7C */ {0, 0}, {"ADC", MODE_ABSX}, {"ROR", MODE_ABSX}, {0, 0},
    /* 80 */ {0, 0}, {"STA", MODE_INDX}, {0, 0}, {0, 0},
    /* 84 */ {"STY", MODE_ZP}, {"STA", MODE_ZP}, {"STX", MODE_ZP}, {0, 0},
    /* 88 */ {"DEY", MODE_IMP}, {0, 0}, {"TXA", MODE_IMP}, {0, 0},
    /* 8C */ {"STY", MODE_ABS}, {"STA", MODE_ABS}, {"STX", MODE_ABS}, {0, 0},
    /* 90 */ {"BCC", MODE_REL}, {"STA", MODE_INDY}, {0, 0}, {0, 0},
    /* 94 */ {"STY", MODE_ZPX}, {"STA", MODE_ZPX}, {"STX", MODE_ZPY}, {0, 0},
    /* 98 */ {"TYA", MODE_IMP}, {"STA", MODE_ABSY}, {"TXS", MODE_IMP}, {0, 0},
    /* 9C */ {0, 0}, {"STA", MODE_ABSX}, {0, 0}, {0, 0},
    /* A0 */ {"LDY", MODE_IMM}, {"LDA", MODE_INDX}, {"LDX", MODE_IMM}, {0, 0},
    /* A4 */ {"LDY", MODE_ZP}, {"LDA", MODE_ZP}, {"LDX", MODE_ZP}, {0, 0},
    /* A8 */ {"TAY", MODE_IMP}, {"LDA", MODE_IMM}, {"TAX", MODE_IMP}, {0, 0},
    /* AC */ {"LDY", MODE_ABS}, {"LDA", MODE_ABS}, {"LDX", MODE_ABS}, {0, 0},
    /* B0 */ {"BCS", MODE_REL}, {"LDA", MODE_INDY}, {0, 0}, {0, 0},
    /* B4 */ {"LDY", MODE_ZPX}, {"LDA", MODE_ZPX}, {"LDX", MODE_ZPY}, {0, 0},
    /* B8 */ {"CLV", MODE_IMP}, {"LDA", MODE_ABSY}, {"TSX", MODE_IMP}, {0, 0},
    /* BC */ {"LDY", MODE_ABSX}, {"LDA", MODE_ABSX}, {"LDX", MODE_ABSY}, {0, 0},
    /* C0 */ {"CPY", MODE_IMM}, {"CMP", MODE_INDX}, {0, 0}, {0, 0},
    /* C4 */ {"CPY", MODE_ZP}, {"CMP", MODE_ZP}, {"DEC", MODE_ZP}, {0, 0},
    /* C8 */ {"INY", MODE_IMP}, {"CMP", MODE_IMM}, {"DEX", MODE_IMP}, {0, 0},
    /* CC */ {"CPY", MODE_ABS}, {"CMP", MODE_ABS}, {"DEC", MODE_ABS}, {0, 0},
    /* D0 */ {"BNE", MODE_REL}, {"CMP", MODE_INDY}, {0, 0}, {0, 0},
    /* D4 */ {0, 0}, {"CMP", MODE_ZPX}, {"DEC", MODE_ZPX}, {0, 0},
    /* D8 */ {"CLD", MODE_IMP}, {"CMP", MODE_ABSY}, {0, 0}, {0, 0},
    /* DC */ {0, 0}, {"CMP", MODE_ABSX}, {"DEC", MODE_ABSX}, {0, 0},
    /* E0 */ {"CPX", MODE_IMM}, {"SBC", MODE_INDX}, {0, 0}, {0, 0},
    /* E4 */ {"CPX", MODE_ZP}, {"SBC", MODE_ZP}, {"INC", MODE_ZP}, {0, 0},
    /* E8 */ {"INX", MODE_IMP}, {"SBC", MODE_IMM}, {"NOP", MODE_IMP}, {0, 0},
    /* EC */ {"CPX", MODE_ABS}, {"SBC", MODE_ABS}, {"INC", MODE_ABS}, {0, 0},
    /* F0 */ {"BEQ", MODE_REL}, {"SBC", MODE_INDY}, {0, 0}, {0, 0},
    /* F4 */ {0, 0}, {"SBC", MODE_ZPX}, {"INC", MODE_ZPX}, {0, 0},
    /* F8 */ {"SED", MODE_IMP}, {"SBC", MODE_ABSY}, {0, 0}, {0, 0},
    /* FC */ {0, 0}, {"SBC", MODE_ABSX}, {"INC", MODE_ABSX}, {0, 0}
};

bool Is65C02Mnemonic(const char *s, unsigned len)
{
    static const char *const names[] = {
        "BRA", "PHX", "PHY", "PLX", "PLY", "STZ", "TRB", "TSB", "DEA", "INA",
        "WAI", "STP", "BBR0", "BBR1", "BBR2", "BBR3", "BBR4", "BBR5", "BBR6", "BBR7",
        "BBS0", "BBS1", "BBS2", "BBS3", "BBS4", "BBS5", "BBS6", "BBS7",
        "RMB0", "RMB1", "RMB2", "RMB3", "RMB4", "RMB5", "RMB6", "RMB7",
        "SMB0", "SMB1", "SMB2", "SMB3", "SMB4", "SMB5", "SMB6", "SMB7"
    };
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (EqCI(s, len, names[i]))
            return true;
    }
    return false;
}

/* ------------------------------------------------------------------------- */
/* Dynamic symbol and macro tables                                           */
/* ------------------------------------------------------------------------- */

enum SymKind {
    KIND_LABEL = 1,
    KIND_EQUATE = 2,
    KIND_SET = 3
};

struct Symbol {
    char *name;
    unsigned nameLen;
    unsigned short value;
    unsigned char defined;
    unsigned char referenced;
    unsigned char kind;
};

struct SymbolTable {
    Symbol *items;
    unsigned count;
    unsigned cap;
    unsigned *slots; /* index + 1, or 0 for empty */
    unsigned slotCap;
};

unsigned HashName(const char *s, unsigned len)
{
    unsigned h = 2166136261u;
    for (unsigned i = 0; i < len; ++i) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return h;
}

int SymFind(const SymbolTable &t, const char *name, unsigned len)
{
    if (t.slotCap == 0)
        return -1;
    unsigned mask = t.slotCap - 1;
    unsigned pos = HashName(name, len) & mask;
    for (unsigned probe = 0; probe < t.slotCap; ++probe) {
        unsigned slot = t.slots[pos];
        if (slot == 0)
            return -1;
        Symbol &sym = t.items[slot - 1];
        if (sym.nameLen == len && memcmp(sym.name, name, len) == 0)
            return (int)(slot - 1);
        pos = (pos + 1) & mask;
    }
    return -1;
}

bool SymRehash(SymbolTable &t, unsigned newCap)
{
    unsigned *ns = (unsigned *)malloc(newCap * sizeof(unsigned));
    if (!ns)
        return false;
    memset(ns, 0, newCap * sizeof(unsigned));
    unsigned mask = newCap - 1;
    for (unsigned i = 0; i < t.count; ++i) {
        unsigned pos = HashName(t.items[i].name, t.items[i].nameLen) & mask;
        while (ns[pos] != 0)
            pos = (pos + 1) & mask;
        ns[pos] = i + 1;
    }
    free(t.slots);
    t.slots = ns;
    t.slotCap = newCap;
    return true;
}

bool SymGetOrAdd(SymbolTable &t, const char *name, unsigned len, unsigned &idxOut)
{
    int found = SymFind(t, name, len);
    if (found >= 0) {
        idxOut = (unsigned)found;
        return true;
    }
    if (t.count == t.cap) {
        unsigned newCap = t.cap ? t.cap * 2 : 16;
        if (newCap <= t.cap)
            return false;
        Symbol *ni = (Symbol *)realloc(t.items, newCap * sizeof(Symbol));
        if (!ni)
            return false;
        t.items = ni;
        t.cap = newCap;
    }
    if (t.slotCap == 0 || (t.count + 1) * 10 >= t.slotCap * 7) {
        unsigned newCap = t.slotCap ? t.slotCap * 2 : 32;
        if (newCap <= t.slotCap)
            return false;
        if (!SymRehash(t, newCap))
            return false;
    }
    char *copy = (char *)malloc(len + 1);
    if (!copy)
        return false;
    memcpy(copy, name, len);
    copy[len] = 0;
    unsigned idx = t.count++;
    Symbol &sym = t.items[idx];
    sym.name = copy;
    sym.nameLen = len;
    sym.value = 0;
    sym.defined = 0;
    sym.referenced = 0;
    sym.kind = 0;
    unsigned mask = t.slotCap - 1;
    unsigned pos = HashName(copy, len) & mask;
    while (t.slots[pos] != 0)
        pos = (pos + 1) & mask;
    t.slots[pos] = idx + 1;
    idxOut = idx;
    return true;
}

void SymClear(SymbolTable &t)
{
    for (unsigned i = 0; i < t.count; ++i)
        free(t.items[i].name);
    t.count = 0;
    if (t.slots && t.slotCap)
        memset(t.slots, 0, t.slotCap * sizeof(unsigned));
}

void SymFree(SymbolTable &t)
{
    SymClear(t);
    free(t.items);
    free(t.slots);
    t.items = 0;
    t.slots = 0;
    t.cap = 0;
    t.slotCap = 0;
}

bool SymTablesEqual(const SymbolTable &a, const SymbolTable &b)
{
    unsigned ca = 0, cb = 0;
    for (unsigned i = 0; i < a.count; ++i)
        if (a.items[i].defined)
            ++ca;
    for (unsigned i = 0; i < b.count; ++i)
        if (b.items[i].defined)
            ++cb;
    if (ca != cb)
        return false;
    for (unsigned i = 0; i < a.count; ++i) {
        const Symbol &s = a.items[i];
        if (!s.defined)
            continue;
        int j = SymFind(b, s.name, s.nameLen);
        if (j < 0 || !b.items[j].defined || b.items[j].value != s.value)
            return false;
    }
    return true;
}

struct Macro {
    char *name;
    char **lines;
    unsigned lineCount;
    unsigned lineCap;
};

struct MacroTable {
    Macro *items;
    unsigned count;
    unsigned cap;
};

int MacroFind(const MacroTable &t, const char *name, unsigned len)
{
    for (unsigned i = 0; i < t.count; ++i) {
        if (strlen(t.items[i].name) == len && EqCIN(t.items[i].name, name, len))
            return (int)i;
    }
    return -1;
}

void MacroFreeBody(Macro &m)
{
    for (unsigned i = 0; i < m.lineCount; ++i)
        free(m.lines[i]);
    free(m.lines);
    m.lines = 0;
    m.lineCount = 0;
    m.lineCap = 0;
}

void MacroClearAll(MacroTable &t)
{
    for (unsigned i = 0; i < t.count; ++i) {
        MacroFreeBody(t.items[i]);
        free(t.items[i].name);
    }
    t.count = 0;
}

void MacroFreeAll(MacroTable &t)
{
    MacroClearAll(t);
    free(t.items);
    t.items = 0;
    t.cap = 0;
}

bool MacroAppendLine(Macro &m, const char *text)
{
    if (m.lineCount == m.lineCap) {
        unsigned newCap = m.lineCap ? m.lineCap * 2 : 8;
        if (newCap <= m.lineCap)
            return false;
        char **nl = (char **)realloc(m.lines, newCap * sizeof(char *));
        if (!nl)
            return false;
        m.lines = nl;
        m.lineCap = newCap;
    }
    unsigned len = (unsigned)strlen(text);
    char *copy = (char *)malloc(len + 1);
    if (!copy)
        return false;
    memcpy(copy, text, len + 1);
    m.lines[m.lineCount++] = copy;
    return true;
}

/* ------------------------------------------------------------------------- */
/* Line / frame helper types                                                 */
/* ------------------------------------------------------------------------- */

enum PassMode {
    PM_SILENT = 0,
    PM_VALIDATE = 1,
    PM_EMIT = 2
};

enum PField {
    PF_NONE = 0,
    PF_INSTR,
    PF_DIR,
    PF_EQU,
    PF_SETEQ,
    PF_ORIGIN
};

struct ParsedLine {
    char label[128];
    unsigned labelLen; /* actual length; may exceed 127 (error) */
    bool hasLabel;
    char op[128];
    unsigned opLen;
    unsigned field;
    const char *operand;
    bool empty;
};

enum FrameKind {
    FRAME_TOP = 0,
    FRAME_INCLUDE,
    FRAME_MACRO
};

struct ParamCache {
    unsigned char state; /* 0 = not evaluated, 1 = ok, 2 = failed */
    unsigned short value;
};

struct Frame {
    unsigned char kind;
    const char *base;
    unsigned len;
    unsigned pos;
    unsigned lineNo;
    char *spec;          /* owned file name for FRAME_INCLUDE */
    unsigned macroIndex;
    unsigned bodyIndex;
    unsigned invocationLine;
    unsigned scopeId;
    unsigned callerScope;
    unsigned callerRegion;
    unsigned pcAtCall;
    const char *originSpec; /* borrowed (null or an include frame's spec) */
    char **args;         /* owned for FRAME_MACRO */
    ParamCache *cache;
    unsigned argCount;
    unsigned incDepth;
};

struct Cond {
    unsigned char parentActive;
    unsigned char active;
    unsigned char taken;
    unsigned char elseSeen;
};

struct EvalCtx {
    unsigned scopeId;
    unsigned regionId;
    unsigned pc;
};

/* Remove a ';' comment, respecting double-quoted strings and single-quote
   character constants.  Mutates the line in place. */
void StripComment(char *line)
{
    bool inStr = false;
    for (char *p = line; *p; ++p) {
        if (inStr) {
            if (*p == '"')
                inStr = false;
            continue;
        }
        if (*p == '"') {
            inStr = true;
            continue;
        }
        if (*p == '\'') {
            ++p;
            if (!*p)
                break;
            if (p[1] == '\'')
                ++p; /* optional closing quote of a char constant */
            continue;
        }
        if (*p == ';') {
            *p = 0;
            return;
        }
    }
}

/* Does this raw line consist of ".ENDM" in the opcode field?  No diagnostic,
   no mutation; used while collecting or skipping macro definitions. */
bool IsEndmLine(const char *line)
{
    const char *p = SkipSpaces(line);
    if (*p == 0 || *p == ';')
        return false;
    if (*p == '*') {
        const char *q = SkipSpaces(p + 1);
        if (*q != '=')
            return false; /* '*' comment */
    }
    if (IsLabelStart(*p)) {
        while (IsLabelChar(*p))
            ++p;
        if (*p == ':')
            ++p;
        p = SkipSpaces(p);
    }
    if (!EqCIN(p, ".ENDM", 5))
        return false;
    return !IsLabelChar(p[5]);
}

} /* anonymous namespace */

/* ------------------------------------------------------------------------- */
/* Impl                                                                      */
/* ------------------------------------------------------------------------- */

struct CAsm6502::Impl {
    EmitFn emitFn;
    void *emitCtx;
    DiagFn diagFn;
    void *diagCtx;
    IncludeFn includeFn;
    void *includeCtx;

    char *lineBuf;
    unsigned lineCap;
    char *itemBuf;
    unsigned itemCap;

    SymbolTable tables[2];
    unsigned curIdx;
    unsigned prevIdx;

    MacroTable macros;

    Frame frames[kMaxFrames];
    unsigned frameCount;

    Cond conds[kMaxCond];
    unsigned condCount;

    unsigned pc;
    unsigned localRegion;
    unsigned nextScope;
    bool objEnabled;
    bool stop;
    bool fatalOom;
    bool diagEnabled;
    bool havePrev;
    unsigned passMode;
    unsigned passErrors;
    unsigned reportedErrors;
    unsigned long long outHash;
    unsigned long long prevHash;
    unsigned long long stableHash;
    bool evalOk;
    unsigned exprDepth;
    int defMacro;
    bool skipMacro;
    unsigned curLine;
    const char *curSpec;

    /* lifecycle */
    void Init();
    void FreeEverything();
    void ResetAll();
    void BeginPass(unsigned mode, unsigned origin);
    void AdvancePass();

    /* buffers */
    bool EnsureLine(unsigned need);
    bool EnsureItem(unsigned need);

    /* diagnostics */
    void ReportAt(unsigned line, const char *spec, const Msg &m);
    void Report(const Msg &m);
    void ReportGlobal(const char *text);
    void ReportOom();

    /* reader frames */
    void ClearFrames();
    void PopFrame();
    const char *CurrentOriginSpec() const;
    unsigned CurrentScope() const;
    bool HasMacroFrame() const;
    EvalCtx CurrentCtx() const;
    bool NextLine();
    bool PushInclude(const char *spec, const char *data, unsigned len);
    bool PushMacro(unsigned macroIndex, const char *operand);
    void BeginMacroDef(const char *operand);
    bool SubstituteLine(Frame &f, const char *raw);
    bool GetParamValue(Frame &f, unsigned n, unsigned short &value);

    /* pass / line handling */
    void RunPass(const char *source, unsigned length);
    void ProcessLine();
    void SplitLine(ParsedLine &pl);
    void HandleActive(const ParsedLine &pl);
    void DefinePcLabel(const ParsedLine &pl);
    bool IsKnownOpOrMacro(const char *s, unsigned len) const;

    /* symbols */
    void BuildLocalKey(char *out, unsigned cap, const char *name, unsigned region) const;
    void BuildScopedKey(char *out, unsigned cap, const char *name, unsigned scope) const;
    void BuildDefKey(char *out, unsigned cap, const char *name, const EvalCtx &ctx) const;
    bool LookupInTables(const char *key, unsigned short &value) const;
    bool ResolveRef(const char *name, const EvalCtx &ctx, unsigned short &value);
    bool DefineSymbol(const char *name, const EvalCtx &ctx, unsigned kind, unsigned short value, bool allowSet);
    bool IsDefinedNow(const char *name, const EvalCtx &ctx) const;
    bool IsReferencedNow(const char *name, const EvalCtx &ctx) const;
    const char *TargetKey(char *scratch, const char *name, const EvalCtx &ctx, bool &localOnly) const;

    /* expression parser */
    u16 ParseOr(const char *&p, const EvalCtx &ctx);
    u16 ParseAnd(const char *&p, const EvalCtx &ctx);
    u16 ParseCmp(const char *&p, const EvalCtx &ctx);
    u16 ParseBitwise(const char *&p, const EvalCtx &ctx);
    u16 ParseAdd(const char *&p, const EvalCtx &ctx);
    u16 ParseMul(const char *&p, const EvalCtx &ctx);
    u16 ParseUnaryNot(const char *&p, const EvalCtx &ctx);
    u16 ParseUnary(const char *&p, const EvalCtx &ctx);
    u16 ParsePrimary(const char *&p, const EvalCtx &ctx);
    bool Evaluate(const char *text, const EvalCtx &ctx, unsigned short &value, const char **endOut);
    void EvalError(const char *text);
    void EvalErrorSym(const char *prefix, const char *name, unsigned len);

    /* emission and hashing */
    void EmitByteOut(unsigned char b);
    void MixOut(unsigned addr, unsigned char b);
    void MixSkip(unsigned addr, unsigned len);
    void MixOrigin(unsigned addr);
    void MixObj();

    /* instructions */
    bool HasMode(const char *mnem, unsigned mode) const;
    int FindOpcode(const char *mnem, unsigned mode) const;
    void AssembleInstruction(const char *mnem, const char *operand);
    void EmitInsn(int opcode, unsigned mode, unsigned operandValue, int branchOffset);

    /* directives */
    bool ExtractItem(const char *&p, bool &more);
    bool EvaluateItem(const char *text, unsigned short &value);
    void DoByte(const char *operand, int flavor);
    void DoWord(const char *operand, bool bigEndian);
    void DoFloat(const char *operand);
    void DoOpt(const char *operand);
    void DoInclude(const char *operand);
    void DoError(const char *operand);
    void DoOrg(const char *operand);
};

/* ========================================================================= */
/* Lifecycle and buffers                                                     */
/* ========================================================================= */

void CAsm6502::Impl::Init()
{
    emitFn = 0;
    emitCtx = 0;
    diagFn = 0;
    diagCtx = 0;
    includeFn = 0;
    includeCtx = 0;
    lineBuf = 0;
    lineCap = 0;
    itemBuf = 0;
    itemCap = 0;
    memset(tables, 0, sizeof(tables));
    curIdx = 0;
    prevIdx = 1;
    memset(&macros, 0, sizeof(macros));
    frameCount = 0;
    condCount = 0;
    pc = 0;
    localRegion = 0;
    nextScope = 1;
    objEnabled = true;
    stop = false;
    fatalOom = false;
    diagEnabled = false;
    havePrev = false;
    passMode = PM_SILENT;
    passErrors = 0;
    reportedErrors = 0;
    outHash = 1469598103934665603ULL;
    prevHash = 0;
    stableHash = 0;
    evalOk = true;
    exprDepth = 0;
    defMacro = -1;
    skipMacro = false;
    curLine = 0;
    curSpec = 0;
}

void CAsm6502::Impl::FreeEverything()
{
    ClearFrames();
    SymFree(tables[0]);
    SymFree(tables[1]);
    MacroFreeAll(macros);
    free(lineBuf);
    free(itemBuf);
    lineBuf = 0;
    itemBuf = 0;
    lineCap = 0;
    itemCap = 0;
}

void CAsm6502::Impl::ResetAll()
{
    ClearFrames();
    SymClear(tables[0]);
    SymClear(tables[1]);
    MacroClearAll(macros);
    condCount = 0;
    curIdx = 0;
    prevIdx = 1;
    pc = 0;
    localRegion = 0;
    nextScope = 1;
    objEnabled = true;
    stop = false;
    fatalOom = false;
    diagEnabled = false;
    havePrev = false;
    passMode = PM_SILENT;
    passErrors = 0;
    reportedErrors = 0;
    outHash = 1469598103934665603ULL;
    prevHash = 0;
    stableHash = 0;
    evalOk = true;
    exprDepth = 0;
    defMacro = -1;
    skipMacro = false;
    curLine = 0;
    curSpec = 0;
}

bool CAsm6502::Impl::EnsureLine(unsigned need)
{
    if (need <= lineCap)
        return true;
    unsigned newCap = lineCap ? lineCap : 128;
    while (newCap < need) {
        if (newCap > 0x7fffffffu / 2) {
            newCap = need;
            break;
        }
        newCap *= 2;
    }
    char *nl = (char *)realloc(lineBuf, newCap);
    if (!nl) {
        fatalOom = true;
        return false;
    }
    lineBuf = nl;
    lineCap = newCap;
    return true;
}

bool CAsm6502::Impl::EnsureItem(unsigned need)
{
    if (need <= itemCap)
        return true;
    unsigned newCap = itemCap ? itemCap : 128;
    while (newCap < need) {
        if (newCap > 0x7fffffffu / 2) {
            newCap = need;
            break;
        }
        newCap *= 2;
    }
    char *ni = (char *)realloc(itemBuf, newCap);
    if (!ni) {
        fatalOom = true;
        return false;
    }
    itemBuf = ni;
    itemCap = newCap;
    return true;
}

void CAsm6502::Impl::BeginPass(unsigned mode, unsigned origin)
{
    SymClear(tables[curIdx]);
    MacroClearAll(macros);
    ClearFrames();
    condCount = 0;
    pc = origin & 0xFFFFu;
    localRegion = 0;
    nextScope = 1;
    objEnabled = true;
    stop = false;
    diagEnabled = (mode != PM_SILENT);
    passMode = mode;
    passErrors = 0;
    reportedErrors = 0;
    outHash = 1469598103934665603ULL;
    evalOk = true;
    exprDepth = 0;
    defMacro = -1;
    skipMacro = false;
    curLine = 0;
    curSpec = 0;
}

void CAsm6502::Impl::AdvancePass()
{
    SymClear(tables[prevIdx]);
    unsigned tmp = curIdx;
    curIdx = prevIdx;
    prevIdx = tmp;
}

/* ========================================================================= */
/* Diagnostics                                                               */
/* ========================================================================= */

void CAsm6502::Impl::ReportAt(unsigned line, const char *spec, const Msg &m)
{
    ++passErrors;
    if (!diagEnabled || !diagFn)
        return;
    if (reportedErrors >= kMaxReportedErrors)
        return;
    ++reportedErrors;

    char out[128];
    unsigned olen = 0;
    if (spec && *spec) {
        /* Keep a short file prefix; the message itself has priority. */
        unsigned slen = 0;
        while (spec[slen] && slen < 32)
            ++slen;
        for (unsigned i = 0; i < slen && olen < 40; ++i)
            out[olen++] = spec[i];
        if (olen < 40) {
            out[olen++] = ':';
            out[olen++] = ' ';
        }
    }
    unsigned mlen = m.len;
    if (olen + mlen > kMaxMsg)
        mlen = (olen < kMaxMsg) ? (kMaxMsg - olen) : 0;
    for (unsigned i = 0; i < mlen; ++i)
        out[olen++] = m.b[i];
    out[olen] = 0;
    diagFn(diagCtx, line, out);
}

void CAsm6502::Impl::Report(const Msg &m)
{
    ReportAt(curLine, curSpec, m);
}

void CAsm6502::Impl::ReportGlobal(const char *text)
{
    Msg m;
    m.Add(text);
    ReportAt(0, 0, m);
}

void CAsm6502::Impl::ReportOom()
{
    diagEnabled = true;
    reportedErrors = 0;
    passErrors = 0;
    Msg m;
    m.Add("out of memory");
    ReportAt(curLine ? curLine : 0, curSpec, m);
}

/* ========================================================================= */
/* Reader frames                                                             */
/* ========================================================================= */

void CAsm6502::Impl::PopFrame()
{
    if (frameCount == 0)
        return;
    Frame &f = frames[--frameCount];
    if (f.kind == FRAME_INCLUDE) {
        free(f.spec);
    } else if (f.kind == FRAME_MACRO) {
        for (unsigned i = 0; i < f.argCount; ++i)
            free(f.args[i]);
        free(f.args);
        free(f.cache);
    }
    memset(&f, 0, sizeof(f));
}

void CAsm6502::Impl::ClearFrames()
{
    while (frameCount > 0)
        PopFrame();
}

const char *CAsm6502::Impl::CurrentOriginSpec() const
{
    if (frameCount == 0)
        return 0;
    const Frame &f = frames[frameCount - 1];
    if (f.kind == FRAME_INCLUDE)
        return f.spec;
    if (f.kind == FRAME_MACRO)
        return f.originSpec;
    return 0;
}

unsigned CAsm6502::Impl::CurrentScope() const
{
    if (frameCount == 0)
        return 0;
    const Frame &f = frames[frameCount - 1];
    return f.kind == FRAME_MACRO ? f.scopeId : 0;
}

bool CAsm6502::Impl::HasMacroFrame() const
{
    for (unsigned i = 0; i < frameCount; ++i)
        if (frames[i].kind == FRAME_MACRO)
            return true;
    return false;
}

EvalCtx CAsm6502::Impl::CurrentCtx() const
{
    EvalCtx ctx;
    ctx.scopeId = CurrentScope();
    ctx.regionId = localRegion;
    ctx.pc = pc;
    return ctx;
}

bool CAsm6502::Impl::NextLine()
{
    while (frameCount > 0) {
        Frame &f = frames[frameCount - 1];
        if (f.kind == FRAME_MACRO) {
            if (f.macroIndex >= macros.count) {
                PopFrame();
                continue;
            }
            Macro &m = macros.items[f.macroIndex];
            if (f.bodyIndex >= m.lineCount) {
                PopFrame();
                continue;
            }
            const char *raw = m.lines[f.bodyIndex++];
            curLine = f.invocationLine;
            curSpec = f.originSpec;
            if (!SubstituteLine(f, raw))
                return false;
            return true;
        }

        if (f.pos >= f.len) {
            PopFrame();
            continue;
        }
        curLine = ++f.lineNo;
        curSpec = (f.kind == FRAME_INCLUDE) ? f.spec : 0;
        unsigned start = f.pos;
        unsigned end = start;
        while (end < f.len && f.base[end] != '\n')
            ++end;
        unsigned textLen = end - start;
        if (textLen > 0 && f.base[end - 1] == '\r')
            --textLen;
        if (!EnsureLine(textLen + 1))
            return false;
        if (textLen)
            memcpy(lineBuf, f.base + start, textLen);
        lineBuf[textLen] = 0;
        f.pos = (end < f.len) ? end + 1 : end;
        return true;
    }
    return false;
}

bool CAsm6502::Impl::PushInclude(const char *spec, const char *data, unsigned len)
{
    unsigned incCount = 0;
    for (unsigned i = 0; i < frameCount; ++i) {
        if (frames[i].kind == FRAME_INCLUDE) {
            ++incCount;
            if (EqCIN(frames[i].spec, spec, (unsigned)strlen(spec)) &&
                strlen(frames[i].spec) == strlen(spec)) {
                Msg m;
                m.Add("recursive include: ");
                m.Add(spec);
                Report(m);
                return false;
            }
        }
    }
    if (incCount >= kMaxIncludeDepth) {
        Msg m;
        m.Add("include nesting too deep");
        Report(m);
        return false;
    }
    if (frameCount >= kMaxFrames) {
        Msg m;
        m.Add("include/macro nesting too deep");
        Report(m);
        return false;
    }
    unsigned slen = (unsigned)strlen(spec);
    char *copy = (char *)malloc(slen + 1);
    if (!copy) {
        fatalOom = true;
        return false;
    }
    memcpy(copy, spec, slen + 1);
    Frame &f = frames[frameCount++];
    memset(&f, 0, sizeof(f));
    f.kind = FRAME_INCLUDE;
    f.base = data;
    f.len = len;
    f.pos = 0;
    f.lineNo = 0;
    f.spec = copy;
    f.incDepth = incCount + 1;
    return true;
}

bool CAsm6502::Impl::PushMacro(unsigned macroIndex, const char *operand)
{
    if (HasMacroFrame()) {
        unsigned depth = 0;
        for (unsigned i = 0; i < frameCount; ++i)
            if (frames[i].kind == FRAME_MACRO)
                ++depth;
        if (depth >= kMaxMacroDepth) {
            Msg m;
            m.Add("macro nesting too deep");
            Report(m);
            return false;
        }
    }
    if (frameCount >= kMaxFrames) {
        Msg m;
        m.Add("include/macro nesting too deep");
        Report(m);
        return false;
    }

    /* Split the operand into comma-separated arguments, respecting quotes,
       square brackets and parentheses. */
    unsigned argc = 0;
    const char *p = SkipSpaces(operand);
    if (*p != 0) {
        for (;;) {
            ++argc;
            bool inStr = false;
            unsigned depth = 0;
            while (*p) {
                char c = *p;
                if (inStr) {
                    if (c == '"')
                        inStr = false;
                    ++p;
                    continue;
                }
                if (c == '"') {
                    inStr = true;
                    ++p;
                    continue;
                }
                if (c == '\'') {
                    ++p;
                    if (*p)
                        ++p;
                    if (*p == '\'')
                        ++p;
                    continue;
                }
                if (c == '[' || c == '(')
                    ++depth;
                else if ((c == ']' || c == ')') && depth > 0)
                    --depth;
                else if (c == ',' && depth == 0)
                    break;
                ++p;
            }
            if (*p == ',') {
                ++p;
                continue;
            }
            break;
        }
    }

    if (argc > kMaxArgs) {
        Msg m;
        m.Add("too many macro parameters");
        Report(m);
        return false;
    }

    char **args = 0;
    ParamCache *cache = 0;
    if (argc > 0) {
        args = (char **)malloc(argc * sizeof(char *));
        cache = (ParamCache *)malloc(argc * sizeof(ParamCache));
        if (!args || !cache) {
            free(args);
            free(cache);
            fatalOom = true;
            return false;
        }
        memset(args, 0, argc * sizeof(char *));
        memset(cache, 0, argc * sizeof(ParamCache));
    }

    /* Second scan: copy each trimmed argument. */
    p = SkipSpaces(operand);
    for (unsigned i = 0; i < argc; ++i) {
        const char *start = p;
        bool inStr = false;
        unsigned depth = 0;
        while (*p) {
            char c = *p;
            if (inStr) {
                if (c == '"')
                    inStr = false;
                ++p;
                continue;
            }
            if (c == '"') {
                inStr = true;
                ++p;
                continue;
            }
            if (c == '\'') {
                ++p;
                if (*p)
                    ++p;
                if (*p == '\'')
                    ++p;
                continue;
            }
            if (c == '[' || c == '(')
                ++depth;
            else if ((c == ']' || c == ')') && depth > 0)
                --depth;
            else if (c == ',' && depth == 0)
                break;
            ++p;
        }
        const char *end = p;
        while (end > start && IsSpaceCh(end[-1]))
            --end;
        start = SkipSpaces(start);
        unsigned alen = (end > start) ? (unsigned)(end - start) : 0;
        char *copy = (char *)malloc(alen + 1);
        if (!copy) {
            for (unsigned j = 0; j < i; ++j)
                free(args[j]);
            free(args);
            free(cache);
            fatalOom = true;
            return false;
        }
        if (alen)
            memcpy(copy, start, alen);
        copy[alen] = 0;
        args[i] = copy;
        if (*p == ',') {
            ++p;
            p = SkipSpaces(p);
        }
    }

    unsigned sid = nextScope++;
    Frame &f = frames[frameCount++];
    memset(&f, 0, sizeof(f));
    f.kind = FRAME_MACRO;
    f.macroIndex = macroIndex;
    f.bodyIndex = 0;
    f.invocationLine = curLine;
    f.scopeId = sid;
    f.callerScope = CurrentScope();
    f.callerRegion = localRegion;
    f.pcAtCall = pc;
    f.originSpec = CurrentOriginSpec();
    f.args = args;
    f.cache = cache;
    f.argCount = argc;
    return true;
}

void CAsm6502::Impl::BeginMacroDef(const char *operand)
{
    const char *p = SkipSpaces(operand);
    const char *start = p;
    if (!IsLabelStart(*p)) {
        Msg m;
        m.Add(".MACRO requires a name");
        Report(m);
        skipMacro = true; /* consume through the matching .ENDM */
        return;
    }
    while (IsLabelChar(*p))
        ++p;
    unsigned len = (unsigned)(p - start);
    const char *q = SkipSpaces(p);
    if (*q != 0) {
        Msg m;
        m.Add("unexpected text after macro name");
        Report(m);
    }
    if (len > kMaxName) {
        Msg m;
        m.Add("macro name too long");
        Report(m);
        skipMacro = true;
        return;
    }
    int idx = MacroFind(macros, start, len);
    if (idx < 0) {
        if (macros.count == macros.cap) {
            unsigned newCap = macros.cap ? macros.cap * 2 : 8;
            if (newCap <= macros.cap) {
                fatalOom = true;
                return;
            }
            Macro *ni = (Macro *)realloc(macros.items, newCap * sizeof(Macro));
            if (!ni) {
                fatalOom = true;
                return;
            }
            macros.items = ni;
            macros.cap = newCap;
        }
        char *name = (char *)malloc(len + 1);
        if (!name) {
            fatalOom = true;
            return;
        }
        CopyUpper(name, start, len, len + 1);
        idx = (int)macros.count++;
        memset(&macros.items[idx], 0, sizeof(Macro));
        macros.items[idx].name = name;
    } else {
        MacroFreeBody(macros.items[idx]);
    }
    defMacro = idx;
}

/* ========================================================================= */
/* Symbol helpers                                                            */
/* ========================================================================= */

void CAsm6502::Impl::BuildLocalKey(char *out, unsigned cap, const char *name, unsigned region) const
{
    Msg m;
    m.Add("?");
    m.AddNum(region);
    m.Add(":");
    m.Add(name);
    unsigned n = m.len;
    if (n > cap - 1)
        n = cap - 1;
    memcpy(out, m.b, n);
    out[n] = 0;
}

void CAsm6502::Impl::BuildScopedKey(char *out, unsigned cap, const char *name, unsigned scope) const
{
    Msg m;
    m.Add("#");
    m.AddNum(scope);
    m.Add(":");
    m.Add(name);
    unsigned n = m.len;
    if (n > cap - 1)
        n = cap - 1;
    memcpy(out, m.b, n);
    out[n] = 0;
}

void CAsm6502::Impl::BuildDefKey(char *out, unsigned cap, const char *name, const EvalCtx &ctx) const
{
    if (name[0] == '?') {
        BuildLocalKey(out, cap, name, ctx.regionId);
    } else if (ctx.scopeId != 0) {
        BuildScopedKey(out, cap, name, ctx.scopeId);
    } else {
        unsigned n = (unsigned)strlen(name);
        if (n > cap - 1)
            n = cap - 1;
        memcpy(out, name, n);
        out[n] = 0;
    }
}

bool CAsm6502::Impl::LookupInTables(const char *key, unsigned short &value) const
{
    unsigned len = (unsigned)strlen(key);
    int i = SymFind(tables[curIdx], key, len);
    if (i >= 0 && tables[curIdx].items[i].defined) {
        value = tables[curIdx].items[i].value;
        return true;
    }
    i = SymFind(tables[prevIdx], key, len);
    if (i >= 0 && tables[prevIdx].items[i].defined) {
        value = tables[prevIdx].items[i].value;
        return true;
    }
    return false;
}

const char *CAsm6502::Impl::TargetKey(char *scratch, const char *name, const EvalCtx &ctx,
                                     bool &localOnly) const
{
    localOnly = false;
    if (name[0] == '?') {
        BuildLocalKey(scratch, kKeyCap, name, ctx.regionId);
        localOnly = true;
        return scratch;
    }
    if (ctx.scopeId != 0) {
        char scoped[kKeyCap];
        BuildScopedKey(scoped, kKeyCap, name, ctx.scopeId);
        unsigned len = (unsigned)strlen(scoped);
        int i = SymFind(tables[curIdx], scoped, len);
        bool exists = (i >= 0 && tables[curIdx].items[i].defined);
        if (!exists) {
            i = SymFind(tables[prevIdx], scoped, len);
            exists = (i >= 0 && tables[prevIdx].items[i].defined);
        }
        if (exists) {
            memcpy(scratch, scoped, len + 1);
            return scratch;
        }
    }
    unsigned n = (unsigned)strlen(name);
    if (n > kKeyCap - 1)
        n = kKeyCap - 1;
    memcpy(scratch, name, n);
    scratch[n] = 0;
    return scratch;
}

bool CAsm6502::Impl::ResolveRef(const char *name, const EvalCtx &ctx, unsigned short &value)
{
    char scratch[kKeyCap];
    bool localOnly = false;
    const char *key = TargetKey(scratch, name, ctx, localOnly);
    unsigned len = (unsigned)strlen(key);

    unsigned idx = 0;
    if (!SymGetOrAdd(tables[curIdx], key, len, idx)) {
        fatalOom = true;
        return false;
    }
    Symbol &s = tables[curIdx].items[idx];
    s.referenced = 1;
    if (s.defined) {
        value = s.value;
        return true;
    }
    int pi = SymFind(tables[prevIdx], key, len);
    if (pi >= 0 && tables[prevIdx].items[pi].defined) {
        value = tables[prevIdx].items[pi].value;
        return true;
    }
    EvalErrorSym("undefined symbol: ", name, (unsigned)strlen(name));
    return false;
}

bool CAsm6502::Impl::DefineSymbol(const char *name, const EvalCtx &ctx, unsigned kind,
                                 unsigned short value, bool allowSet)
{
    char key[kKeyCap];
    BuildDefKey(key, kKeyCap, name, ctx);
    unsigned len = (unsigned)strlen(key);
    unsigned idx = 0;
    if (!SymGetOrAdd(tables[curIdx], key, len, idx)) {
        fatalOom = true;
        return false;
    }
    Symbol &s = tables[curIdx].items[idx];
    if (s.defined) {
        if (allowSet && s.kind == KIND_SET) {
            s.value = value;
            return true;
        }
        Msg m;
        m.Add("symbol already defined: ");
        m.Add(name);
        Report(m);
        return false;
    }
    s.value = value;
    s.defined = 1;
    s.kind = (unsigned char)kind;
    return true;
}

bool CAsm6502::Impl::IsDefinedNow(const char *name, const EvalCtx &ctx) const
{
    char scratch[kKeyCap];
    bool localOnly = false;
    const char *key = TargetKey(scratch, name, ctx, localOnly);
    int i = SymFind(tables[curIdx], key, (unsigned)strlen(key));
    return i >= 0 && tables[curIdx].items[i].defined != 0;
}

bool CAsm6502::Impl::IsReferencedNow(const char *name, const EvalCtx &ctx) const
{
    char scratch[kKeyCap];
    bool localOnly = false;
    const char *key = TargetKey(scratch, name, ctx, localOnly);
    int i = SymFind(tables[curIdx], key, (unsigned)strlen(key));
    return i >= 0 && tables[curIdx].items[i].referenced != 0;
}

/* ========================================================================= */
/* Expression parser                                                         */
/* ========================================================================= */

void CAsm6502::Impl::EvalError(const char *text)
{
    evalOk = false;
    Msg m;
    m.Add(text);
    Report(m);
}

void CAsm6502::Impl::EvalErrorSym(const char *prefix, const char *name, unsigned len)
{
    evalOk = false;
    Msg m;
    m.Add(prefix);
    for (unsigned i = 0; i < len && i < 80; ++i)
        m.AddChar(name[i]);
    Report(m);
}

u16 CAsm6502::Impl::ParseOr(const char *&p, const EvalCtx &ctx)
{
    u16 v = ParseAnd(p, ctx);
    for (;;) {
        const char *q = SkipSpaces(p);
        if (!ConsumeWord(q, ".OR"))
            break;
        p = q;
        u16 r = ParseAnd(p, ctx);
        v = (v != 0 || r != 0) ? (u16)1 : (u16)0;
    }
    return v;
}

u16 CAsm6502::Impl::ParseAnd(const char *&p, const EvalCtx &ctx)
{
    u16 v = ParseCmp(p, ctx);
    for (;;) {
        const char *q = SkipSpaces(p);
        if (!ConsumeWord(q, ".AND"))
            break;
        p = q;
        u16 r = ParseCmp(p, ctx);
        v = (v != 0 && r != 0) ? (u16)1 : (u16)0;
    }
    return v;
}

u16 CAsm6502::Impl::ParseCmp(const char *&p, const EvalCtx &ctx)
{
    u16 v = ParseBitwise(p, ctx);
    for (;;) {
        const char *q = SkipSpaces(p);
        int op = -1;
        if (q[0] == '=') {
            op = 0;
            q += 1;
        } else if (q[0] == '<' && q[1] == '>') {
            op = 1;
            q += 2;
        } else if (q[0] == '<' && q[1] == '=') {
            op = 2;
            q += 2;
        } else if (q[0] == '<') {
            op = 3;
            q += 1;
        } else if (q[0] == '>' && q[1] == '=') {
            op = 4;
            q += 2;
        } else if (q[0] == '>') {
            op = 5;
            q += 1;
        } else {
            break;
        }
        p = q;
        u16 r = ParseBitwise(p, ctx);
        switch (op) {
        case 0: v = (v == r) ? (u16)1 : (u16)0; break;
        case 1: v = (v != r) ? (u16)1 : (u16)0; break;
        case 2: v = (v <= r) ? (u16)1 : (u16)0; break;
        case 3: v = (v < r) ? (u16)1 : (u16)0; break;
        case 4: v = (v >= r) ? (u16)1 : (u16)0; break;
        default: v = (v > r) ? (u16)1 : (u16)0; break;
        }
    }
    return v;
}

u16 CAsm6502::Impl::ParseBitwise(const char *&p, const EvalCtx &ctx)
{
    u16 v = ParseAdd(p, ctx);
    for (;;) {
        const char *q = SkipSpaces(p);
        char c = *q;
        int op = -1;
        if (c == '&') {
            op = 0;
            ++q;
        } else if (c == '!' || c == '|') {
            op = 1;
            ++q;
        } else if (c == '^') {
            op = 2;
            ++q;
        } else if ((c == 'A' || c == 'a') && !IsIdentChar(q[1])) {
            op = 2;
            ++q;
        } else {
            break;
        }
        p = q;
        u16 r = ParseAdd(p, ctx);
        if (op == 0)
            v = (u16)(v & r);
        else if (op == 1)
            v = (u16)(v | r);
        else
            v = (u16)(v ^ r);
    }
    return v;
}

u16 CAsm6502::Impl::ParseAdd(const char *&p, const EvalCtx &ctx)
{
    u16 v = ParseMul(p, ctx);
    for (;;) {
        const char *q = SkipSpaces(p);
        char c = *q;
        if (c != '+' && c != '-')
            break;
        ++q;
        p = q;
        u16 r = ParseMul(p, ctx);
        v = (c == '+') ? (u16)(v + r) : (u16)(v - r);
    }
    return v;
}

u16 CAsm6502::Impl::ParseMul(const char *&p, const EvalCtx &ctx)
{
    u16 v = ParseUnaryNot(p, ctx);
    for (;;) {
        const char *q = SkipSpaces(p);
        char c = *q;
        if (c != '*' && c != '/')
            break;
        ++q;
        p = q;
        u16 r = ParseUnaryNot(p, ctx);
        if (c == '*') {
            v = (u16)(v * r);
        } else {
            if (r == 0) {
                EvalError("division by zero");
                v = 0;
            } else {
                v = (u16)(v / r);
            }
        }
    }
    return v;
}

u16 CAsm6502::Impl::ParseUnaryNot(const char *&p, const EvalCtx &ctx)
{
    const char *q = SkipSpaces(p);
    if (ConsumeWord(q, ".NOT")) {
        p = q;
        u16 a = ParseUnaryNot(p, ctx);
        return a == 0 ? (u16)1 : (u16)0;
    }
    return ParseUnary(p, ctx);
}

u16 CAsm6502::Impl::ParseUnary(const char *&p, const EvalCtx &ctx)
{
    p = SkipSpaces(p);
    if (exprDepth >= 64) {
        EvalError("expression too deeply nested");
        return 0;
    }
    ++exprDepth;
    u16 v = 0;
    const char *q = p;
    char c = *q;
    if (c == '<') {
        p = q + 1;
        v = (u16)(ParseUnary(p, ctx) & 0xFF);
    } else if (c == '>') {
        p = q + 1;
        v = (u16)((ParseUnary(p, ctx) >> 8) & 0xFF);
    } else if (c == '-') {
        p = q + 1;
        v = (u16)(0 - ParseUnary(p, ctx));
    } else if (c == '+') {
        p = q + 1;
        v = ParseUnary(p, ctx);
    } else if (ConsumeWord(q, ".DEF") || ConsumeWord(q, ".REF")) {
        bool wantDef = EqCIN(q - 4, ".DEF", 4);
        p = q;
        p = SkipSpaces(p);
        if (!IsLabelStart(*p)) {
            EvalError(wantDef ? ".DEF requires a label" : ".REF requires a label");
        } else {
            char name[128];
            const char *s = p;
            while (IsIdentChar(*p))
                ++p;
            unsigned n = (unsigned)(p - s);
            if (n > kMaxName) {
                EvalError("label too long");
            } else {
                CopyUpper(name, s, n, sizeof(name));
                bool b = wantDef ? IsDefinedNow(name, ctx) : IsReferencedNow(name, ctx);
                v = b ? (u16)1 : (u16)0;
            }
        }
    } else {
        v = ParsePrimary(p, ctx);
    }
    --exprDepth;
    return v;
}

u16 CAsm6502::Impl::ParsePrimary(const char *&p, const EvalCtx &ctx)
{
    p = SkipSpaces(p);
    char c = *p;
    if (c == '[') {
        ++p;
        u16 v = ParseOr(p, ctx);
        p = SkipSpaces(p);
        if (*p == ']')
            ++p;
        else
            EvalError("missing ]");
        return v;
    }
    if (c == '(') {
        EvalError("use [ ] for expression grouping");
        return 0;
    }
    if (c == '$') {
        ++p;
        u16 v = 0;
        unsigned digits = 0;
        for (;;) {
            char h = *p;
            unsigned d;
            if (h >= '0' && h <= '9')
                d = (unsigned)(h - '0');
            else if (h >= 'A' && h <= 'F')
                d = (unsigned)(h - 'A' + 10);
            else if (h >= 'a' && h <= 'f')
                d = (unsigned)(h - 'a' + 10);
            else
                break;
            v = (u16)((v << 4) | d);
            ++p;
            ++digits;
        }
        if (digits == 0)
            EvalError("bad hexadecimal constant");
        return v;
    }
    if (IsDigitCh(c)) {
        u16 v = 0;
        while (IsDigitCh(*p)) {
            v = (u16)(v * 10 + (unsigned)(*p - '0'));
            ++p;
        }
        return v;
    }
    if (c == '\'') {
        ++p;
        if (*p == 0) {
            EvalError("bad character constant");
            return 0;
        }
        unsigned char ch = (unsigned char)*p++;
        if (*p == '\'')
            ++p;
        return (u16)ch;
    }
    if (c == '*') {
        ++p;
        return (u16)(ctx.pc & 0xFFFF);
    }
    if (IsLabelStart(c)) {
        char name[128];
        const char *s = p;
        while (IsIdentChar(*p))
            ++p;
        unsigned n = (unsigned)(p - s);
        if (n > kMaxName) {
            EvalError("label too long");
            return 0;
        }
        CopyUpper(name, s, n, sizeof(name));
        u16 v = 0;
        if (!ResolveRef(name, ctx, v))
            return 0;
        return v;
    }
    if (c == 0) {
        EvalError("expression expected");
        return 0;
    }
    Msg m;
    m.Add("unexpected character '");
    m.AddChar(c);
    m.Add("' in expression");
    Report(m);
    evalOk = false;
    ++p;
    return 0;
}

bool CAsm6502::Impl::Evaluate(const char *text, const EvalCtx &ctx, unsigned short &value,
                             const char **endOut)
{
    evalOk = true;
    exprDepth = 0;
    const char *p = text;
    u16 v = ParseOr(p, ctx);
    p = SkipSpaces(p);
    if (*p != 0)
        EvalError("unexpected text after expression");
    if (endOut)
        *endOut = p;
    value = v;
    return evalOk;
}

/* ========================================================================= */
/* Macro parameter substitution                                              */
/* ========================================================================= */

bool CAsm6502::Impl::GetParamValue(Frame &f, unsigned n, unsigned short &value)
{
    if (n < 1 || n > f.argCount) {
        Msg m;
        m.Add("missing macro parameter");
        Report(m);
        return false;
    }
    ParamCache &c = f.cache[n - 1];
    if (c.state == 1) {
        value = c.value;
        return true;
    }
    if (c.state == 2)
        return false;
    EvalCtx ctx;
    ctx.scopeId = f.callerScope;
    ctx.regionId = f.callerRegion;
    ctx.pc = f.pcAtCall;
    u16 v = 0;
    if (!Evaluate(f.args[n - 1], ctx, v, 0)) {
        c.state = 2;
        c.value = 0;
        return false;
    }
    c.state = 1;
    c.value = v;
    value = v;
    return true;
}

bool CAsm6502::Impl::SubstituteLine(Frame &f, const char *raw)
{
    if (!EnsureLine(1))
        return false;
    unsigned outLen = 0;
    lineBuf[0] = 0;

    auto Put = [&](char c) -> bool {
        if (!EnsureLine(outLen + 2))
            return false;
        lineBuf[outLen++] = c;
        lineBuf[outLen] = 0;
        return true;
    };
    auto PutStr = [&](const char *s, unsigned n) -> bool {
        for (unsigned i = 0; i < n; ++i)
            if (!Put(s[i]))
                return false;
        return true;
    };
    auto PutValue = [&](unsigned short v) -> bool {
        static const char hex[] = "0123456789ABCDEF";
        if (!Put('$'))
            return false;
        if (!Put(hex[(v >> 12) & 15]) || !Put(hex[(v >> 8) & 15]) ||
            !Put(hex[(v >> 4) & 15]) || !Put(hex[v & 15]))
            return false;
        return true;
    };
    auto ParamError = [&](const char *text) {
        Msg m;
        m.Add(text);
        Report(m);
    };

    const char *p = raw;
    bool inStr = false;
    while (*p) {
        char c = *p;
        if (c == ';') {
            unsigned n = (unsigned)strlen(p);
            if (!PutStr(p, n))
                return false;
            break;
        }
        if (c == '"') {
            inStr = !inStr;
            if (!Put(c))
                return false;
            ++p;
            continue;
        }
        if (!inStr && c == '\'') {
            /* Copy a character constant verbatim: quote, char, optional close. */
            if (!Put(*p++))
                return false;
            if (*p && !Put(*p++))
                return false;
            if (*p == '\'') {
                if (!Put(*p++))
                    return false;
            }
            continue;
        }
        if (c == '%') {
            const char *q = p + 1;
            if (*q == '$') {
                ++q;
                const char *ds = q;
                unsigned n = 0;
                while (IsDigitCh(*q)) {
                    if (n < 100000)
                        n = n * 10 + (unsigned)(*q - '0');
                    ++q;
                }
                if (q == ds) {
                    ParamError("bad macro parameter");
                    if (!Put('%'))
                        return false;
                    ++p;
                    continue;
                }
                if (n < 1 || n > f.argCount) {
                    ParamError("missing macro parameter");
                } else {
                    const char *arg = f.args[n - 1];
                    unsigned alen = (unsigned)strlen(arg);
                    bool quoted = alen >= 2 && arg[0] == '"' && arg[alen - 1] == '"';
                    if (inStr) {
                        const char *s = arg + (quoted ? 1 : 0);
                        unsigned l = quoted ? alen - 2 : alen;
                        if (!PutStr(s, l))
                            return false;
                    } else if (quoted) {
                        if (!PutStr(arg, alen))
                            return false;
                    } else {
                        if (!Put('"') || !PutStr(arg, alen) || !Put('"'))
                            return false;
                    }
                }
                p = q;
                continue;
            }
            if (IsDigitCh(*q)) {
                const char *ds = q;
                unsigned n = 0;
                while (IsDigitCh(*q)) {
                    if (n < 100000)
                        n = n * 10 + (unsigned)(*q - '0');
                    ++q;
                }
                (void)ds;
                if (n == 0) {
                    if (!PutValue((unsigned short)f.argCount))
                        return false;
                } else if (n > f.argCount) {
                    ParamError("missing macro parameter");
                    if (!PutValue(0))
                        return false;
                } else {
                    unsigned short v = 0;
                    if (!GetParamValue(f, n, v)) {
                        if (!PutValue(0))
                            return false;
                    } else if (!PutValue(v)) {
                        return false;
                    }
                }
                p = q;
                continue;
            }
            if (*q == '(') {
                ParamError("parenthesized macro parameter not supported");
            }
            if (!Put('%'))
                return false;
            ++p;
            continue;
        }
        if (!Put(c))
            return false;
        ++p;
    }
    if (!EnsureLine(outLen + 1))
        return false;
    lineBuf[outLen] = 0;
    return true;
}

/* ========================================================================= */
/* Line splitting and the pass driver                                        */
/* ========================================================================= */

static char *TrimOperandPtr(char *p)
{
    p = SkipSpacesMut(p);
    char *e = p + strlen(p);
    while (e > p && IsSpaceCh(e[-1]))
        *--e = 0;
    return p;
}

bool CAsm6502::Impl::IsKnownOpOrMacro(const char *s, unsigned len) const
{
    for (unsigned i = 0; i < 256; ++i) {
        if (kOpTable[i].mnem && EqCI(s, len, kOpTable[i].mnem))
            return true;
    }
    if (Is65C02Mnemonic(s, len))
        return true;
    return MacroFind(macros, s, len) >= 0;
}

void CAsm6502::Impl::SplitLine(ParsedLine &pl)
{
    pl.label[0] = 0;
    pl.labelLen = 0;
    pl.hasLabel = false;
    pl.op[0] = 0;
    pl.opLen = 0;
    pl.field = PF_NONE;
    pl.operand = lineBuf;
    pl.empty = true;

    char *line = lineBuf;
    char *s = SkipSpacesMut(line);
    if (*s == 0)
        return;
    if (*s == ';') {
        *s = 0;
        return;
    }
    if (*s == '*') {
        char *q = s + 1;
        while (IsSpaceCh(*q))
            ++q;
        if (*q != '=') {
            *s = 0; /* whole-line '*' comment */
            return;
        }
    }
    StripComment(line);
    s = SkipSpacesMut(line);
    if (*s == 0)
        return;
    pl.empty = false;
    bool indented = (s != line);
    char *p = s;
    char *tok = 0;
    unsigned tokLen = 0;

    if (!indented && IsLabelStart(*p)) {
        tok = p;
        while (IsLabelChar(*p))
            ++p;
        tokLen = (unsigned)(p - tok);
        bool isLabel = true;
        char *fieldStart = 0;
        if (*p == ':') {
            ++p;
            fieldStart = p;
        } else if (tokLen >= 2 && tok[tokLen - 1] == '.' && *p == '=') {
            --tokLen;
            fieldStart = p - 1;
        } else if (*p == '=') {
            fieldStart = p;
        } else {
            char *q = p;
            while (IsSpaceCh(*q))
                ++q;
            if (*q == '=' || (q[0] == '.' && q[1] == '=')) {
                fieldStart = q;
            } else if (IsKnownOpOrMacro(tok, tokLen)) {
                isLabel = false;
                fieldStart = tok;
            } else {
                fieldStart = p;
            }
        }
        if (isLabel) {
            pl.hasLabel = true;
            pl.labelLen = tokLen;
            CopyUpper(pl.label, tok, tokLen, sizeof(pl.label));
            p = fieldStart;
        } else {
            p = tok;
        }
    }

    if (pl.hasLabel) {
        p = SkipSpacesMut(p);
        if (*p == 0)
            return;
    }

    if (*p == '=') {
        pl.field = PF_EQU;
        pl.operand = TrimOperandPtr(p + 1);
        return;
    }
    if (p[0] == '.' && p[1] == '=') {
        pl.field = PF_SETEQ;
        pl.operand = TrimOperandPtr(p + 2);
        return;
    }
    if (*p == '*') {
        char *q = p + 1;
        while (IsSpaceCh(*q))
            ++q;
        if (*q == '=') {
            pl.field = PF_ORIGIN;
            pl.operand = TrimOperandPtr(q + 1);
            return;
        }
        pl.field = PF_INSTR;
        pl.opLen = 1;
        pl.op[0] = '*';
        pl.op[1] = 0;
        pl.operand = TrimOperandPtr(p + 1);
        return;
    }
    if (*p == '.') {
        char *t = p;
        while (*p && (IsAlphaCh(*p) || IsDigitCh(*p) || *p == '.'))
            ++p;
        unsigned len = (unsigned)(p - t);
        pl.field = PF_DIR;
        pl.opLen = len;
        CopyUpper(pl.op, t, len, sizeof(pl.op));
        pl.operand = TrimOperandPtr(p);
        return;
    }
    if (IsLabelChar(*p)) {
        char *t = p;
        while (IsLabelChar(*p))
            ++p;
        unsigned len = (unsigned)(p - t);
        pl.field = PF_INSTR;
        pl.opLen = len;
        CopyUpper(pl.op, t, len, sizeof(pl.op));
        pl.operand = TrimOperandPtr(p);
        return;
    }
    pl.field = PF_INSTR;
    pl.opLen = 1;
    pl.op[0] = *p;
    pl.op[1] = 0;
    pl.operand = TrimOperandPtr(p + 1);
}

void CAsm6502::Impl::DefinePcLabel(const ParsedLine &pl)
{
    if (!pl.hasLabel)
        return;
    if (pl.labelLen > kMaxName) {
        Msg m;
        m.Add("label too long (max 127): ");
        m.Add(pl.label);
        Report(m);
        return;
    }
    EvalCtx ctx = CurrentCtx();
    DefineSymbol(pl.label, ctx, KIND_LABEL, (unsigned short)(pc & 0xFFFF), false);
}

void CAsm6502::Impl::ProcessLine()
{
    if (fatalOom)
        return;

    if (defMacro >= 0) {
        if (IsEndmLine(lineBuf)) {
            defMacro = -1;
            return;
        }
        if (defMacro >= (int)macros.count || macros.items[defMacro].name == 0) {
            defMacro = -1;
            skipMacro = true;
            return;
        }
        if (!MacroAppendLine(macros.items[defMacro], lineBuf))
            fatalOom = true;
        return;
    }
    if (skipMacro) {
        if (IsEndmLine(lineBuf))
            skipMacro = false;
        return;
    }

    ParsedLine pl;
    SplitLine(pl);
    if (pl.empty)
        return;
    bool active = (condCount == 0) || conds[condCount - 1].active != 0;

    if (pl.field == PF_DIR && strcmp(pl.op, ".IF") == 0) {
        if (active) {
            if (pl.hasLabel)
                DefinePcLabel(pl);
            EvalCtx ctx = CurrentCtx();
            u16 v = 0;
            bool ok = Evaluate(pl.operand, ctx, v, 0);
            bool c = ok && v != 0;
            if (condCount >= kMaxCond) {
                Msg m;
                m.Add(".IF nesting too deep");
                Report(m);
            } else {
                Cond &cd = conds[condCount++];
                cd.parentActive = 1;
                cd.active = c ? 1 : 0;
                cd.taken = c ? 1 : 0;
                cd.elseSeen = 0;
            }
        } else {
            if (condCount >= kMaxCond) {
                Msg m;
                m.Add(".IF nesting too deep");
                Report(m);
            } else {
                Cond &cd = conds[condCount++];
                cd.parentActive = 0;
                cd.active = 0;
                cd.taken = 1;
                cd.elseSeen = 0;
            }
        }
        return;
    }
    if (pl.field == PF_DIR && strcmp(pl.op, ".ELSE") == 0) {
        if (condCount == 0) {
            Msg m;
            m.Add(".ELSE without .IF");
            Report(m);
            return;
        }
        if (active && pl.hasLabel)
            DefinePcLabel(pl);
        Cond &cd = conds[condCount - 1];
        if (cd.elseSeen) {
            Msg m;
            m.Add("duplicate .ELSE");
            Report(m);
        }
        cd.elseSeen = 1;
        bool na = (cd.parentActive != 0) && (cd.taken == 0);
        cd.active = na ? 1 : 0;
        cd.taken = 1;
        return;
    }
    if (pl.field == PF_DIR && strcmp(pl.op, ".ENDIF") == 0) {
        if (condCount == 0) {
            Msg m;
            m.Add(".ENDIF without .IF");
            Report(m);
            return;
        }
        if (active && pl.hasLabel)
            DefinePcLabel(pl);
        --condCount;
        return;
    }

    if (!active) {
        if (pl.field == PF_DIR && strcmp(pl.op, ".MACRO") == 0)
            skipMacro = true;
        return;
    }

    if (pl.field == PF_DIR && strcmp(pl.op, ".MACRO") == 0) {
        if (pl.hasLabel)
            DefinePcLabel(pl);
        if (HasMacroFrame()) {
            Msg m;
            m.Add("macro definitions are not allowed inside macro expansions");
            Report(m);
            skipMacro = true;
            return;
        }
        BeginMacroDef(pl.operand);
        return;
    }
    if (pl.field == PF_DIR && strcmp(pl.op, ".ENDM") == 0) {
        Msg m;
        m.Add(".ENDM without .MACRO");
        Report(m);
        return;
    }
    HandleActive(pl);
}

void CAsm6502::Impl::HandleActive(const ParsedLine &pl)
{
    EvalCtx ctx = CurrentCtx();

    if (pl.field == PF_EQU || pl.field == PF_SETEQ) {
        if (!pl.hasLabel) {
            Msg m;
            m.Add("equate requires a label");
            Report(m);
            return;
        }
        if (pl.labelLen > kMaxName) {
            Msg m;
            m.Add("label too long (max 127): ");
            m.Add(pl.label);
            Report(m);
            return;
        }
        u16 v = 0;
        if (*pl.operand == 0) {
            Msg m;
            m.Add("missing expression");
            Report(m);
        } else {
            if (!Evaluate(pl.operand, ctx, v, 0))
                v = 0;
        }
        bool set = (pl.field == PF_SETEQ);
        DefineSymbol(pl.label, ctx, set ? KIND_SET : KIND_EQUATE, v, set);
        return;
    }

    if (pl.hasLabel)
        DefinePcLabel(pl);

    if (pl.field == PF_NONE)
        return;
    if (pl.field == PF_ORIGIN) {
        DoOrg(pl.operand);
        return;
    }
    if (pl.field == PF_DIR) {
        const char *d = pl.op;
        if (strcmp(d, ".BYTE") == 0) {
            DoByte(pl.operand, 0);
        } else if (strcmp(d, ".SBYTE") == 0) {
            DoByte(pl.operand, 1);
        } else if (strcmp(d, ".CBYTE") == 0) {
            DoByte(pl.operand, 2);
        } else if (strcmp(d, ".WORD") == 0) {
            DoWord(pl.operand, false);
        } else if (strcmp(d, ".DBYTE") == 0) {
            DoWord(pl.operand, true);
        } else if (strcmp(d, ".DS") == 0) {
            if (*pl.operand == 0) {
                Msg m;
                m.Add("missing expression");
                Report(m);
            } else {
                u16 v = 0;
                if (Evaluate(pl.operand, ctx, v, 0)) {
                    unsigned old = pc;
                    MixSkip(old, v);
                    pc = (pc + v) & 0xFFFFu;
                }
            }
        } else if (strcmp(d, ".FLOAT") == 0) {
            DoFloat(pl.operand);
        } else if (strcmp(d, ".OPT") == 0) {
            DoOpt(pl.operand);
        } else if (strcmp(d, ".INCLUDE") == 0) {
            DoInclude(pl.operand);
        } else if (strcmp(d, ".END") == 0) {
            stop = true;
        } else if (strcmp(d, ".ERROR") == 0) {
            DoError(pl.operand);
        } else if (strcmp(d, ".LOCAL") == 0) {
            ++localRegion;
        } else if (strcmp(d, ".ORG") == 0) {
            DoOrg(pl.operand);
        } else if (strcmp(d, ".TITLE") == 0 || strcmp(d, ".PAGE") == 0) {
            /* accepted and ignored */
        } else if (strcmp(d, ".IF") == 0 || strcmp(d, ".ELSE") == 0 ||
                   strcmp(d, ".ENDIF") == 0 || strcmp(d, ".MACRO") == 0 ||
                   strcmp(d, ".ENDM") == 0) {
            /* handled by ProcessLine */
        } else {
            Msg m;
            m.Add("unknown directive: ");
            m.Add(d);
            Report(m);
        }
        return;
    }
    if (pl.field == PF_INSTR) {
        bool official = false;
        for (unsigned mode = 0; mode <= MODE_REL; ++mode) {
            if (HasMode(pl.op, mode)) {
                official = true;
                break;
            }
        }
        if (official) {
            AssembleInstruction(pl.op, pl.operand);
            return;
        }
        int mi = MacroFind(macros, pl.op, pl.opLen);
        if (mi >= 0) {
            PushMacro((unsigned)mi, pl.operand);
            return;
        }
        if (Is65C02Mnemonic(pl.op, pl.opLen)) {
            Msg m;
            m.Add("65C02 instruction not supported: ");
            m.Add(pl.op);
            Report(m);
            return;
        }
        Msg m;
        m.Add("unknown instruction: ");
        m.Add(pl.op);
        Report(m);
    }
}

void CAsm6502::Impl::RunPass(const char *source, unsigned length)
{
    if (frameCount >= kMaxFrames)
        return;
    Frame &top = frames[frameCount++];
    memset(&top, 0, sizeof(top));
    top.kind = FRAME_TOP;
    top.base = source;
    top.len = length;
    top.pos = 0;
    top.lineNo = 0;

    while (!stop && !fatalOom) {
        if (!NextLine())
            break;
        ProcessLine();
    }

    if (!fatalOom && !stop) {
        if (defMacro >= 0) {
            Msg m;
            m.Add("missing .ENDM");
            ReportAt(0, 0, m);
            defMacro = -1;
        } else if (skipMacro) {
            Msg m;
            m.Add("missing .ENDM");
            ReportAt(0, 0, m);
            skipMacro = false;
        }
        if (condCount > 0) {
            Msg m;
            m.Add("missing .ENDIF");
            ReportAt(0, 0, m);
            condCount = 0;
        }
    }

    ClearFrames();
    curSpec = 0;
    condCount = 0;
    defMacro = -1;
    skipMacro = false;
}

/* ========================================================================= */
/* Emission and hashing                                                      */
/* ========================================================================= */

static inline void HashMix(unsigned long long &h, unsigned v)
{
    h ^= (unsigned long long)(v & 0xFFu);
    h *= 1099511628211ULL;
}

void CAsm6502::Impl::MixOut(unsigned addr, unsigned char b)
{
    HashMix(outHash, addr & 0xFFu);
    HashMix(outHash, (addr >> 8) & 0xFFu);
    HashMix(outHash, b);
}

void CAsm6502::Impl::MixSkip(unsigned addr, unsigned len)
{
    HashMix(outHash, 0x5Au);
    HashMix(outHash, addr & 0xFFu);
    HashMix(outHash, (addr >> 8) & 0xFFu);
    HashMix(outHash, len & 0xFFu);
    HashMix(outHash, (len >> 8) & 0xFFu);
}

void CAsm6502::Impl::MixOrigin(unsigned addr)
{
    HashMix(outHash, 0x5Bu);
    HashMix(outHash, addr & 0xFFu);
    HashMix(outHash, (addr >> 8) & 0xFFu);
}

void CAsm6502::Impl::MixObj()
{
    HashMix(outHash, 0x5Cu);
    HashMix(outHash, objEnabled ? 1u : 0u);
    HashMix(outHash, pc & 0xFFu);
    HashMix(outHash, (pc >> 8) & 0xFFu);
}

void CAsm6502::Impl::EmitByteOut(unsigned char b)
{
    if (objEnabled) {
        if (passMode == PM_EMIT) {
            if (emitFn)
                emitFn(emitCtx, pc & 0xFFFFu, b);
        } else {
            MixOut(pc & 0xFFFFu, b);
        }
    }
    pc = (pc + 1) & 0xFFFFu;
}

/* ========================================================================= */
/* Instructions                                                              */
/* ========================================================================= */

bool CAsm6502::Impl::HasMode(const char *mnem, unsigned mode) const
{
    return FindOpcode(mnem, mode) >= 0;
}

int CAsm6502::Impl::FindOpcode(const char *mnem, unsigned mode) const
{
    for (unsigned i = 0; i < 256; ++i) {
        if (kOpTable[i].mnem && kOpTable[i].mode == mode && strcmp(kOpTable[i].mnem, mnem) == 0)
            return (int)i;
    }
    return -1;
}

void CAsm6502::Impl::EmitInsn(int opcode, unsigned mode, unsigned operandValue, int branchOffset)
{
    if (opcode < 0)
        return;
    EmitByteOut((unsigned char)opcode);
    switch (mode) {
    case MODE_IMP:
    case MODE_ACC:
        break;
    case MODE_IMM:
    case MODE_ZP:
    case MODE_ZPX:
    case MODE_ZPY:
    case MODE_INDX:
    case MODE_INDY:
        EmitByteOut((unsigned char)(operandValue & 0xFFu));
        break;
    case MODE_REL:
        EmitByteOut((unsigned char)(branchOffset & 0xFF));
        break;
    default: /* ABS, ABSX, ABSY, IND */
        EmitByteOut((unsigned char)(operandValue & 0xFFu));
        EmitByteOut((unsigned char)((operandValue >> 8) & 0xFFu));
        break;
    }
}

void CAsm6502::Impl::AssembleInstruction(const char *mnem, const char *operand)
{
    EvalCtx ctx = CurrentCtx();
    const char *p = SkipSpaces(operand);

    if (*p == '#') {
        if (!HasMode(mnem, MODE_IMM)) {
            Msg m;
            m.Add("immediate mode not supported for ");
            m.Add(mnem);
            Report(m);
            return;
        }
        u16 v = 0;
        if (!Evaluate(p + 1, ctx, v, 0))
            return;
        if (!(v <= 0xFFu || v >= 0xFF00u)) {
            Msg m;
            m.Add("immediate value out of range");
            Report(m);
            return;
        }
        EmitInsn(FindOpcode(mnem, MODE_IMM), MODE_IMM, v, 0);
        return;
    }

    if (*p == 0) {
        int opc = FindOpcode(mnem, MODE_IMP);
        if (opc >= 0) {
            EmitInsn(opc, MODE_IMP, 0, 0);
            return;
        }
        opc = FindOpcode(mnem, MODE_ACC);
        if (opc >= 0) {
            EmitInsn(opc, MODE_ACC, 0, 0);
            return;
        }
        Msg m;
        m.Add("operand required for ");
        m.Add(mnem);
        Report(m);
        return;
    }

    if ((p[0] == 'A' || p[0] == 'a') && p[1] == 0) {
        int opc = FindOpcode(mnem, MODE_ACC);
        if (opc >= 0) {
            EmitInsn(opc, MODE_ACC, 0, 0);
            return;
        }
        /* otherwise 'A' is an ordinary symbol in the expression below */
    }

    if (HasMode(mnem, MODE_REL)) {
        u16 target = 0;
        if (!Evaluate(p, ctx, target, 0))
            return;
        int diff = (int)target - (int)((pc + 2) & 0xFFFFu);
        if (diff < -128 || diff > 127) {
            Msg m;
            m.Add("branch target out of range");
            Report(m);
            return;
        }
        EmitInsn(FindOpcode(mnem, MODE_REL), MODE_REL, 0, diff);
        return;
    }

    bool forceAbs = false;
    if (*p == '!') {
        forceAbs = true;
        ++p;
        p = SkipSpaces(p);
        if (*p == 0) {
            Msg m;
            m.Add("operand expected after !");
            Report(m);
            return;
        }
    }

    if (*p == '(') {
        /* Find the closing parenthesis, skipping char constants and [ ]. */
        const char *close = 0;
        const char *q = p + 1;
        unsigned bdepth = 0;
        while (*q) {
            if (*q == '\'') {
                ++q;
                if (*q)
                    ++q;
                if (*q == '\'')
                    ++q;
                continue;
            }
            if (*q == '[')
                ++bdepth;
            else if (*q == ']' && bdepth > 0)
                --bdepth;
            else if (*q == ')' && bdepth == 0) {
                close = q;
                break;
            }
            ++q;
        }
        if (!close) {
            Msg m;
            m.Add("missing )");
            Report(m);
            return;
        }
        unsigned innerLen = (unsigned)(close - (p + 1));
        if (!EnsureItem(innerLen + 1))
            return;
        if (innerLen)
            memcpy(itemBuf, p + 1, innerLen);
        itemBuf[innerLen] = 0;
        const char *rest = SkipSpaces(close + 1);
        int form = 0; /* 0 = (expr), 1 = (expr,X), 2 = (expr),Y */
        bool restIndY = false;
        if (*rest == 0) {
            restIndY = false;
        } else if (*rest == ',') {
            const char *r = SkipSpaces(rest + 1);
            if ((r[0] == 'Y' || r[0] == 'y') && r[1] == 0)
                restIndY = true;
            else {
                Msg m;
                m.Add("invalid index register after )");
                Report(m);
                return;
            }
        } else {
            Msg m;
            m.Add("unexpected text after )");
            Report(m);
            return;
        }

        /* "(expr,X)" has the index inside the parentheses. */
        const char *innerComma = 0;
        {
            const char *r = itemBuf;
            unsigned bd = 0;
            bool inStr = false;
            while (*r) {
                char c = *r;
                if (inStr) {
                    if (c == '"')
                        inStr = false;
                    ++r;
                    continue;
                }
                if (c == '"') {
                    inStr = true;
                    ++r;
                    continue;
                }
                if (c == '\'') {
                    ++r;
                    if (*r)
                        ++r;
                    if (*r == '\'')
                        ++r;
                    continue;
                }
                if (c == '[')
                    ++bd;
                else if (c == ']' && bd > 0)
                    --bd;
                else if (c == ',' && bd == 0) {
                    innerComma = r;
                    break;
                }
                ++r;
            }
        }
        if (innerComma) {
            const char *r = SkipSpaces(innerComma + 1);
            if ((r[0] == 'X' || r[0] == 'x') && r[1] == 0) {
                /* (expr,X) */
            } else if ((r[0] == 'Y' || r[0] == 'y') && r[1] == 0) {
                Msg m;
                m.Add("addressing mode not supported for ");
                m.Add(mnem);
                Report(m);
                return;
            } else {
                Msg m;
                m.Add("invalid index register (use ,X or ,Y)");
                Report(m);
                return;
            }
            if (restIndY) {
                Msg m;
                m.Add("unexpected text after )");
                Report(m);
                return;
            }
            unsigned elen = (unsigned)(innerComma - itemBuf);
            while (elen > 0 && IsSpaceCh(itemBuf[elen - 1]))
                --elen;
            itemBuf[elen] = 0;
            form = 1;
        } else {
            form = restIndY ? 2 : 0;
        }

        if (forceAbs) {
            Msg m;
            m.Add("! cannot be used with indirect mode");
            Report(m);
            return;
        }

        if (form == 2) {
            if (!HasMode(mnem, MODE_INDY)) {
                Msg m;
                m.Add("addressing mode not supported for ");
                m.Add(mnem);
                Report(m);
                return;
            }
            u16 v = 0;
            if (!Evaluate(itemBuf, ctx, v, 0))
                return;
            if (v > 0xFFu) {
                Msg m;
                m.Add("zero page address out of range");
                Report(m);
                return;
            }
            EmitInsn(FindOpcode(mnem, MODE_INDY), MODE_INDY, v, 0);
            return;
        }
        if (form == 1) {
            if (HasMode(mnem, MODE_INDX)) {
                u16 v = 0;
                if (!Evaluate(itemBuf, ctx, v, 0))
                    return;
                if (v > 0xFFu) {
                    Msg m;
                    m.Add("zero page address out of range");
                    Report(m);
                    return;
                }
                EmitInsn(FindOpcode(mnem, MODE_INDX), MODE_INDX, v, 0);
                return;
            }
            Msg m;
            if (strcmp(mnem, "JMP") == 0)
                m.Add("65C02 addressing mode not supported: JMP (abs,X)");
            else {
                m.Add("addressing mode not supported for ");
                m.Add(mnem);
            }
            Report(m);
            return;
        }
        /* plain (expr) */
        if (HasMode(mnem, MODE_IND)) {
            u16 v = 0;
            if (!Evaluate(itemBuf, ctx, v, 0))
                return;
            EmitInsn(FindOpcode(mnem, MODE_IND), MODE_IND, v, 0);
            return;
        }
        Msg m;
        m.Add("65C02 addressing mode (zp) not supported for ");
        m.Add(mnem);
        Report(m);
        return;
    }

    /* Direct / indexed operand.  Find a top-level comma (not in [] or a
       character constant). */
    const char *comma = 0;
    {
        const char *q = p;
        unsigned bdepth = 0;
        while (*q) {
            if (*q == '\'') {
                ++q;
                if (*q)
                    ++q;
                if (*q == '\'')
                    ++q;
                continue;
            }
            if (*q == '[')
                ++bdepth;
            else if (*q == ']' && bdepth > 0)
                --bdepth;
            else if (*q == ',' && bdepth == 0) {
                comma = q;
                break;
            }
            ++q;
        }
    }

    int index = 0; /* 1 = X, 2 = Y */
    const char *exprStart = p;
    unsigned exprLen = 0;
    if (comma) {
        const char *r = SkipSpaces(comma + 1);
        if ((r[0] == 'X' || r[0] == 'x') && r[1] == 0)
            index = 1;
        else if ((r[0] == 'Y' || r[0] == 'y') && r[1] == 0)
            index = 2;
        else {
            Msg m;
            m.Add("invalid index register (use ,X or ,Y)");
            Report(m);
            return;
        }
        exprLen = (unsigned)(comma - exprStart);
    } else {
        exprLen = (unsigned)strlen(exprStart);
    }
    if (!EnsureItem(exprLen + 1))
        return;
    if (exprLen)
        memcpy(itemBuf, exprStart, exprLen);
    itemBuf[exprLen] = 0;

    u16 v = 0;
    if (!Evaluate(itemBuf, ctx, v, 0))
        return;

    int opc = -1;
    if (index == 0) {
        if (!forceAbs && v <= 0xFFu && (opc = FindOpcode(mnem, MODE_ZP)) >= 0) {
            EmitInsn(opc, MODE_ZP, v, 0);
            return;
        }
        if ((opc = FindOpcode(mnem, MODE_ABS)) >= 0) {
            EmitInsn(opc, MODE_ABS, v, 0);
            return;
        }
        if (FindOpcode(mnem, MODE_ZP) >= 0) {
            Msg m;
            m.Add("zero page address out of range");
            Report(m);
            return;
        }
    } else if (index == 1) {
        if (!forceAbs && v <= 0xFFu && (opc = FindOpcode(mnem, MODE_ZPX)) >= 0) {
            EmitInsn(opc, MODE_ZPX, v, 0);
            return;
        }
        if ((opc = FindOpcode(mnem, MODE_ABSX)) >= 0) {
            EmitInsn(opc, MODE_ABSX, v, 0);
            return;
        }
        if (FindOpcode(mnem, MODE_ZPX) >= 0) {
            Msg m;
            m.Add("zero page address out of range");
            Report(m);
            return;
        }
    } else {
        if (!forceAbs && v <= 0xFFu && (opc = FindOpcode(mnem, MODE_ZPY)) >= 0) {
            EmitInsn(opc, MODE_ZPY, v, 0);
            return;
        }
        if ((opc = FindOpcode(mnem, MODE_ABSY)) >= 0) {
            EmitInsn(opc, MODE_ABSY, v, 0);
            return;
        }
        if (FindOpcode(mnem, MODE_ZPY) >= 0) {
            Msg m;
            m.Add("zero page address out of range");
            Report(m);
            return;
        }
    }
    Msg m;
    m.Add("addressing mode not supported for ");
    m.Add(mnem);
    Report(m);
}

/* ========================================================================= */
/* Data directives                                                           */
/* ========================================================================= */

bool CAsm6502::Impl::ExtractItem(const char *&p, bool &more)
{
    more = false;
    p = SkipSpaces(p);
    if (*p == 0) {
        if (!EnsureItem(1))
            return false;
        itemBuf[0] = 0;
        return false;
    }
    const char *start = p;
    bool inStr = false;
    unsigned depth = 0;
    while (*p) {
        char c = *p;
        if (inStr) {
            if (c == '"')
                inStr = false;
            ++p;
            continue;
        }
        if (c == '"') {
            inStr = true;
            ++p;
            continue;
        }
        if (c == '\'') {
            ++p;
            if (*p)
                ++p;
            if (*p == '\'')
                ++p;
            continue;
        }
        if (c == '[' || c == '(')
            ++depth;
        else if ((c == ']' || c == ')') && depth > 0)
            --depth;
        else if (c == ',' && depth == 0)
            break;
        ++p;
    }
    const char *end = p;
    more = (*p == ',');
    if (more)
        ++p;
    while (end > start && IsSpaceCh(end[-1]))
        --end;
    start = SkipSpaces(start);
    unsigned len = (end > start) ? (unsigned)(end - start) : 0;
    if (!EnsureItem(len + 1))
        return false;
    if (len)
        memcpy(itemBuf, start, len);
    itemBuf[len] = 0;
    return true;
}

bool CAsm6502::Impl::EvaluateItem(const char *text, unsigned short &value)
{
    EvalCtx ctx = CurrentCtx();
    if (!Evaluate(text, ctx, value, 0))
        return false;
    return true;
}

static unsigned ScreenCode(unsigned c)
{
    c &= 0x7Fu;
    if (c < 0x20u)
        c += 0x40u;
    else if (c < 0x60u)
        c -= 0x20u;
    return c;
}

void CAsm6502::Impl::DoByte(const char *operand, int flavor)
{
    const char *p = SkipSpaces(operand);
    if (*p == 0) {
        Msg m;
        m.Add("missing operand");
        Report(m);
        return;
    }
    unsigned modifier = 0;
    if (*p == '+') {
        const char *q = p + 1;
        bool more = false;
        if (!ExtractItem(q, more)) {
            if (!fatalOom) {
                Msg m;
                m.Add("missing operand");
                Report(m);
            }
            return;
        }
        u16 mv = 0;
        if (!EvaluateItem(itemBuf, mv))
            return;
        modifier = mv & 0xFFu;
        if (!more) {
            Msg m;
            m.Add("missing data after modifier");
            Report(m);
            return;
        }
        p = q;
    }

    for (;;) {
        bool more = false;
        if (!ExtractItem(p, more)) {
            if (!fatalOom) {
                Msg m;
                m.Add("missing operand");
                Report(m);
            }
            return;
        }
        if (itemBuf[0] == 0) {
            Msg m;
            m.Add("missing operand");
            Report(m);
        } else if (itemBuf[0] == '"') {
            char *s = itemBuf + 1;
            char *end = strchr(s, '"');
            if (!end) {
                Msg m;
                m.Add("unterminated string");
                Report(m);
            } else {
                bool trailing = false;
                for (char *r = end + 1; *r; ++r) {
                    if (!IsSpaceCh(*r)) {
                        trailing = true;
                        break;
                    }
                }
                if (trailing) {
                    Msg m;
                    m.Add("unexpected text after string");
                    Report(m);
                } else {
                    unsigned slen = (unsigned)(end - s);
                    for (unsigned i = 0; i < slen; ++i) {
                        unsigned code = (unsigned char)s[i];
                        if (flavor == 1)
                            code = ScreenCode(code);
                        unsigned byte = (code + modifier) & 0xFFu;
                        if (flavor == 2 && i + 1 == slen)
                            byte ^= 0x80u;
                        EmitByteOut((unsigned char)byte);
                    }
                }
            }
        } else {
            u16 v = 0;
            if (EvaluateItem(itemBuf, v)) {
                if (!(v <= 0xFFu || v >= 0xFF00u)) {
                    Msg m;
                    m.Add("value out of byte range");
                    Report(m);
                } else {
                    EmitByteOut((unsigned char)((v + modifier) & 0xFFu));
                }
            }
        }
        if (!more)
            break;
    }
}

void CAsm6502::Impl::DoWord(const char *operand, bool bigEndian)
{
    const char *p = operand;
    if (*SkipSpaces(p) == 0) {
        Msg m;
        m.Add("missing operand");
        Report(m);
        return;
    }
    for (;;) {
        bool more = false;
        if (!ExtractItem(p, more)) {
            if (!fatalOom) {
                Msg m;
                m.Add("missing operand");
                Report(m);
            }
            return;
        }
        if (itemBuf[0] == 0) {
            Msg m;
            m.Add("missing operand");
            Report(m);
        } else {
            u16 v = 0;
            if (EvaluateItem(itemBuf, v)) {
                if (bigEndian) {
                    EmitByteOut((unsigned char)((v >> 8) & 0xFFu));
                    EmitByteOut((unsigned char)(v & 0xFFu));
                } else {
                    EmitByteOut((unsigned char)(v & 0xFFu));
                    EmitByteOut((unsigned char)((v >> 8) & 0xFFu));
                }
            }
        }
        if (!more)
            break;
    }
}

/* Convert a non-negative decimal number to the Atari OS 6-byte BCD float:
   value = 0.mantissa * 100^(exponent-63), exponent in excess-64, the top
   bit of the exponent byte being the sign.  All digits are 5 packed BCD
   bytes, most significant byte first, rounded to the available digits. */
static long FloorHalf(long v)
{
    return v >= 0 ? v / 2 : -((-v + 1) / 2);
}

static bool ParseAtariFloat(const char *s, unsigned char out[6])
{
    memset(out, 0, 6);
    const char *p = s;
    bool neg = false;
    if (*p == '+' || *p == '-') {
        neg = (*p == '-');
        ++p;
    }
    const char *intStart = p;
    unsigned intDigits = 0;
    while (IsDigitCh(*p)) {
        ++p;
        ++intDigits;
    }
    const char *fracStart = p;
    unsigned fracDigits = 0;
    if (*p == '.') {
        ++p;
        fracStart = p;
        while (IsDigitCh(*p)) {
            ++p;
            ++fracDigits;
        }
    }
    if (intDigits == 0 && fracDigits == 0)
        return false;
    long exp10 = 0;
    if (*p == 'e' || *p == 'E') {
        ++p;
        bool eneg = false;
        if (*p == '+' || *p == '-') {
            eneg = (*p == '-');
            ++p;
        }
        if (!IsDigitCh(*p))
            return false;
        long e = 0;
        while (IsDigitCh(*p)) {
            if (e < 100000)
                e = e * 10 + (*p - '0');
            ++p;
        }
        exp10 = eneg ? -e : e;
    }
    if (*p != 0)
        return false;

    long total = (long)intDigits + (long)fracDigits;
    long first = -1;
    unsigned sig[16];
    unsigned sigCount = 0;
    for (long i = 0; i < total; ++i) {
        char dc = (i < (long)intDigits) ? intStart[i] : fracStart[i - (long)intDigits];
        if (first < 0) {
            if (dc == '0')
                continue;
            first = i;
        }
        if (sigCount < 16)
            sig[sigCount++] = (unsigned)(dc - '0');
    }
    if (first < 0)
        return true; /* zero */

    long k = (long)intDigits - first + exp10;
    long em63 = FloorHalf(k + 1);
    long E = 63 + em63;
    long shift = k - 2 * em63; /* 0 or -1 */
    if (shift != 0 && shift != -1)
        return false;
    unsigned count = (unsigned)(10 + shift); /* 10 or 9 */
    while (sigCount < count + 1)
        sig[sigCount++] = 0;
    bool roundUp = sig[count] >= 5;

    unsigned digits[10];
    for (unsigned i = 0; i < count; ++i)
        digits[i] = sig[i];
    bool overflow = false;
    if (roundUp) {
        int i = (int)count - 1;
        while (i >= 0) {
            if (digits[i] < 9) {
                ++digits[i];
                break;
            }
            digits[i] = 0;
            --i;
        }
        if (i < 0)
            overflow = true;
    }

    unsigned mant[10];
    if (overflow) {
        if (count == 10) {
            ++E;
            mant[0] = 0;
            mant[1] = 1;
            for (unsigned i = 2; i < 10; ++i)
                mant[i] = 0;
        } else {
            mant[0] = 1;
            for (unsigned i = 1; i < 10; ++i)
                mant[i] = 0;
        }
    } else if (count == 10) {
        for (unsigned i = 0; i < 10; ++i)
            mant[i] = digits[i];
    } else {
        mant[0] = 0;
        for (unsigned i = 0; i < 9; ++i)
            mant[i + 1] = digits[i];
    }

    if (E < 1 || E > 127)
        return false;
    out[0] = (unsigned char)((unsigned)E | (neg ? 0x80u : 0u));
    for (unsigned i = 0; i < 5; ++i)
        out[1 + i] = (unsigned char)((mant[2 * i] << 4) | mant[2 * i + 1]);
    return true;
}

void CAsm6502::Impl::DoFloat(const char *operand)
{
    const char *p = operand;
    if (*SkipSpaces(p) == 0) {
        Msg m;
        m.Add("missing operand");
        Report(m);
        return;
    }
    for (;;) {
        bool more = false;
        if (!ExtractItem(p, more)) {
            if (!fatalOom) {
                Msg m;
                m.Add("missing operand");
                Report(m);
            }
            return;
        }
        if (itemBuf[0] == 0) {
            Msg m;
            m.Add("missing operand");
            Report(m);
        } else {
            unsigned char bytes[6];
            if (!ParseAtariFloat(itemBuf, bytes)) {
                Msg m;
                m.Add("bad .FLOAT constant: ");
                m.Add(itemBuf);
                Report(m);
            } else {
                for (unsigned i = 0; i < 6; ++i)
                    EmitByteOut(bytes[i]);
            }
        }
        if (!more)
            break;
    }
}

static bool IsOptName(const char *s)
{
    return strcmp(s, "OBJ") == 0 || strcmp(s, "LIST") == 0 || strcmp(s, "ERR") == 0 ||
           strcmp(s, "EJECT") == 0 || strcmp(s, "MLIST") == 0 || strcmp(s, "CLIST") == 0 ||
           strcmp(s, "NUM") == 0 || strcmp(s, "XREF") == 0;
}

void CAsm6502::Impl::DoOpt(const char *operand)
{
    const char *p = operand;
    if (*SkipSpaces(p) == 0) {
        Msg m;
        m.Add("missing .OPT option");
        Report(m);
        return;
    }
    for (;;) {
        bool more = false;
        if (!ExtractItem(p, more)) {
            if (!fatalOom) {
                Msg m;
                m.Add("missing .OPT option");
                Report(m);
            }
            return;
        }
        if (itemBuf[0] != 0) {
            char u[64];
            unsigned ul = 0;
            bool okLen = true;
            for (const char *q = itemBuf; *q; ++q) {
                if (ul + 1 >= sizeof(u)) {
                    okLen = false;
                    break;
                }
                u[ul++] = UpperCh(*q);
            }
            u[ul] = 0;
            char *w = u;
            while (IsSpaceCh(*w))
                ++w;
            char *we = w + strlen(w);
            while (we > w && IsSpaceCh(we[-1]))
                *--we = 0;
            if (!okLen) {
                Msg m;
                m.Add(".OPT option too long");
                Report(m);
            } else if (*w == 0) {
                Msg m;
                m.Add("missing .OPT option");
                Report(m);
            } else {
                bool no = false;
                char *opt = w;
                if (w[0] == 'N' && w[1] == 'O') {
                    char *r = w + 2;
                    if (*r == 0 || IsSpaceCh(*r)) {
                        no = true;
                        while (IsSpaceCh(*r))
                            ++r;
                        opt = r;
                    } else if (IsOptName(r)) {
                        no = true;
                        opt = r;
                    }
                }
                if (*opt == 0) {
                    Msg m;
                    m.Add("missing .OPT option");
                    Report(m);
                } else {
                    char *oe = opt;
                    while (*oe && !IsSpaceCh(*oe))
                        ++oe;
                    *oe = 0;
                    if (!IsOptName(opt)) {
                        Msg m;
                        m.Add("unknown .OPT option: ");
                        m.Add(opt);
                        Report(m);
                    } else if (strcmp(opt, "OBJ") == 0) {
                        bool nv = !no;
                        if (nv != objEnabled) {
                            objEnabled = nv;
                            MixObj();
                        }
                    }
                    /* other options are accepted and ignored */
                }
            }
        }
        if (!more)
            break;
    }
}

void CAsm6502::Impl::DoInclude(const char *operand)
{
    const char *p = SkipSpaces(operand);
    if (*p == '#') {
        ++p;
        p = SkipSpaces(p);
    }
    const char *src = 0;
    unsigned slen = 0;
    if (*p == '"') {
        const char *s = p + 1;
        const char *q = s;
        while (*q && *q != '"')
            ++q;
        if (*q != '"') {
            Msg m;
            m.Add("unterminated file name");
            Report(m);
            return;
        }
        src = s;
        slen = (unsigned)(q - s);
        if (*SkipSpaces(q + 1) != 0) {
            Msg m;
            m.Add("unexpected text after file name");
            Report(m);
            return;
        }
    } else {
        const char *q = p + strlen(p);
        while (q > p && IsSpaceCh(q[-1]))
            --q;
        src = p;
        slen = (unsigned)(q - p);
    }
    if (slen == 0) {
        Msg m;
        m.Add("missing file name");
        Report(m);
        return;
    }
    if (!EnsureItem(slen + 1))
        return;
    memcpy(itemBuf, src, slen);
    itemBuf[slen] = 0;
    if (!includeFn) {
        Msg m;
        m.Add(".INCLUDE resolver not set");
        Report(m);
        return;
    }
    unsigned incLen = 0;
    const char *data = includeFn(includeCtx, itemBuf, &incLen);
    if (!data) {
        Msg m;
        m.Add("cannot include: ");
        m.Add(itemBuf);
        Report(m);
        return;
    }
    PushInclude(itemBuf, data, incLen);
}

void CAsm6502::Impl::DoError(const char *operand)
{
    Msg m;
    const char *p = SkipSpaces(operand);
    if (*p == '"') {
        const char *s = p + 1;
        const char *q = s;
        while (*q && *q != '"')
            ++q;
        if (*q != '"') {
            Msg e;
            e.Add("unterminated string");
            Report(e);
            return;
        }
        for (const char *r = s; r < q; ++r)
            m.AddChar(*r);
    } else {
        m.Add(p);
    }
    if (m.len == 0)
        m.Add("error");
    Report(m);
}

void CAsm6502::Impl::DoOrg(const char *operand)
{
    const char *p = SkipSpaces(operand);
    if (*p == 0) {
        Msg m;
        m.Add("missing expression");
        Report(m);
        return;
    }
    EvalCtx ctx = CurrentCtx();
    u16 v = 0;
    if (!Evaluate(p, ctx, v, 0))
        return;
    MixOrigin(v & 0xFFFFu);
    pc = v & 0xFFFFu;
}

/* ========================================================================= */
/* Disassembler                                                              */
/* ========================================================================= */

static void OutCh(char *b, unsigned cap, unsigned &n, char c)
{
    if (n + 1 < cap) {
        b[n++] = c;
        b[n] = 0;
    }
}

static void OutStr(char *b, unsigned cap, unsigned &n, const char *s)
{
    while (*s)
        OutCh(b, cap, n, *s++);
}

static void OutHex(char *b, unsigned cap, unsigned &n, unsigned v, unsigned digits)
{
    static const char hex[] = "0123456789ABCDEF";
    for (unsigned i = digits; i > 0; --i)
        OutCh(b, cap, n, hex[(v >> ((i - 1) * 4)) & 15u]);
}

unsigned Asm6502Disassemble(unsigned addr,
                            unsigned char (*read)(void *ctx, unsigned addr),
                            void *ctx, char *buf, unsigned buflen)
{
    if (buf && buflen > 0)
        buf[0] = 0;
    if (!read)
        return 1;

    addr &= 0xFFFFu;
    unsigned char op = read(ctx, addr);
    const OpInfo &oi = kOpTable[op];
    char tmp[40];
    unsigned n = 0;
    tmp[0] = 0;

    if (!oi.mnem) {
        OutStr(tmp, sizeof(tmp), n, ".BYTE $");
        OutHex(tmp, sizeof(tmp), n, op, 2);
        if (buf && buflen > 0) {
            unsigned i = 0;
            while (tmp[i] && i + 1 < buflen) {
                buf[i] = tmp[i];
                ++i;
            }
            buf[i] = 0;
        }
        return 1;
    }

    unsigned len = 1;
    unsigned b1 = 0, b2 = 0;
    switch (oi.mode) {
    case MODE_IMP:
        break;
    case MODE_ACC:
        break;
    case MODE_IMM:
    case MODE_ZP:
    case MODE_ZPX:
    case MODE_ZPY:
    case MODE_INDX:
    case MODE_INDY:
    case MODE_REL:
        len = 2;
        b1 = read(ctx, (addr + 1) & 0xFFFFu);
        break;
    default: /* ABS, ABSX, ABSY, IND */
        len = 3;
        b1 = read(ctx, (addr + 1) & 0xFFFFu);
        b2 = read(ctx, (addr + 2) & 0xFFFFu);
        break;
    }
    unsigned word = b1 | (b2 << 8);

    OutStr(tmp, sizeof(tmp), n, oi.mnem);
    switch (oi.mode) {
    case MODE_IMP:
        break;
    case MODE_ACC:
        OutStr(tmp, sizeof(tmp), n, " A");
        break;
    case MODE_IMM:
        OutStr(tmp, sizeof(tmp), n, " #$");
        OutHex(tmp, sizeof(tmp), n, b1, 2);
        break;
    case MODE_ZP:
        OutStr(tmp, sizeof(tmp), n, " $");
        OutHex(tmp, sizeof(tmp), n, b1, 2);
        break;
    case MODE_ZPX:
        OutStr(tmp, sizeof(tmp), n, " $");
        OutHex(tmp, sizeof(tmp), n, b1, 2);
        OutStr(tmp, sizeof(tmp), n, ",X");
        break;
    case MODE_ZPY:
        OutStr(tmp, sizeof(tmp), n, " $");
        OutHex(tmp, sizeof(tmp), n, b1, 2);
        OutStr(tmp, sizeof(tmp), n, ",Y");
        break;
    case MODE_ABS:
        OutStr(tmp, sizeof(tmp), n, " $");
        OutHex(tmp, sizeof(tmp), n, word, 4);
        break;
    case MODE_ABSX:
        OutStr(tmp, sizeof(tmp), n, " $");
        OutHex(tmp, sizeof(tmp), n, word, 4);
        OutStr(tmp, sizeof(tmp), n, ",X");
        break;
    case MODE_ABSY:
        OutStr(tmp, sizeof(tmp), n, " $");
        OutHex(tmp, sizeof(tmp), n, word, 4);
        OutStr(tmp, sizeof(tmp), n, ",Y");
        break;
    case MODE_IND:
        OutStr(tmp, sizeof(tmp), n, " ($");
        OutHex(tmp, sizeof(tmp), n, word, 4);
        OutStr(tmp, sizeof(tmp), n, ")");
        break;
    case MODE_INDX:
        OutStr(tmp, sizeof(tmp), n, " ($");
        OutHex(tmp, sizeof(tmp), n, b1, 2);
        OutStr(tmp, sizeof(tmp), n, ",X)");
        break;
    case MODE_INDY:
        OutStr(tmp, sizeof(tmp), n, " ($");
        OutHex(tmp, sizeof(tmp), n, b1, 2);
        OutStr(tmp, sizeof(tmp), n, "),Y");
        break;
    case MODE_REL: {
        unsigned target = (addr + 2u + (unsigned)(int)(signed char)b1) & 0xFFFFu;
        OutStr(tmp, sizeof(tmp), n, " $");
        OutHex(tmp, sizeof(tmp), n, target, 4);
        break;
    }
    }

    if (buf && buflen > 0) {
        unsigned i = 0;
        while (tmp[i] && i + 1 < buflen) {
            buf[i] = tmp[i];
            ++i;
        }
        buf[i] = 0;
    }
    return len;
}

/* ========================================================================= */
/* Public CAsm6502 API                                                       */
/* ========================================================================= */

CAsm6502::CAsm6502()
{
    impl_ = (Impl *)malloc(sizeof(Impl));
    if (impl_)
        impl_->Init();
}

CAsm6502::~CAsm6502()
{
    if (impl_) {
        impl_->FreeEverything();
        free(impl_);
        impl_ = 0;
    }
}

void CAsm6502::SetEmitHandler(EmitFn fn, void *ctx)
{
    if (!impl_)
        return;
    impl_->emitFn = fn;
    impl_->emitCtx = ctx;
}

void CAsm6502::SetDiagHandler(DiagFn fn, void *ctx)
{
    if (!impl_)
        return;
    impl_->diagFn = fn;
    impl_->diagCtx = ctx;
}

void CAsm6502::SetIncludeResolver(IncludeFn fn, void *ctx)
{
    if (!impl_)
        return;
    impl_->includeFn = fn;
    impl_->includeCtx = ctx;
}

void CAsm6502::Reset()
{
    if (impl_)
        impl_->ResetAll();
}

bool CAsm6502::Assemble(const char *source, unsigned length, unsigned initialOrigin)
{
    Impl *im = impl_;
    if (!im)
        return false;
    im->ResetAll();
    if (!source) {
        if (length != 0) {
            im->diagEnabled = true;
            im->reportedErrors = 0;
            im->passErrors = 0;
            im->ReportGlobal("null source");
            return false;
        }
        source = "";
    }
    unsigned origin = initialOrigin & 0xFFFFu;
    im->havePrev = false;
    im->prevHash = 0;
    bool stable = false;

    for (unsigned pass = 0; pass < kMaxPasses; ++pass) {
        im->BeginPass(PM_SILENT, origin);
        im->RunPass(source, length);
        if (im->fatalOom) {
            im->ReportOom();
            return false;
        }
        unsigned long long h = im->outHash;
        bool eq = im->havePrev && h == im->prevHash &&
                  SymTablesEqual(im->tables[im->curIdx], im->tables[im->prevIdx]);
        im->prevHash = h;
        im->havePrev = true;
        im->AdvancePass(); /* prev := just-built, cur := cleared old prev */
        if (eq) {
            stable = true;
            break;
        }
    }
    if (!stable) {
        im->diagEnabled = true;
        im->reportedErrors = 0;
        im->passErrors = 0;
        im->ReportGlobal("assembly did not converge");
        return false;
    }
    im->stableHash = im->prevHash;

    /* One silent validation pass reports every remaining diagnostic. */
    im->BeginPass(PM_VALIDATE, origin);
    im->RunPass(source, length);
    if (im->fatalOom) {
        im->ReportOom();
        return false;
    }
    if (im->passErrors == 0 && im->outHash != im->stableHash) {
        im->diagEnabled = true;
        im->reportedErrors = 0;
        im->passErrors = 0;
        im->ReportGlobal("internal phase mismatch");
        return false;
    }
    if (im->passErrors != 0)
        return false;

    /* Validation succeeded: emit for real.  There are no errors here. */
    im->AdvancePass();
    im->BeginPass(PM_EMIT, origin);
    im->RunPass(source, length);
    return im->passErrors == 0;
}

bool CAsm6502::LookupSymbol(const char *name, unsigned *value) const
{
    if (!impl_ || !name)
        return false;
    unsigned len = (unsigned)strlen(name);
    if (len == 0 || len > kMaxName)
        return false;
    char upper[128];
    CopyUpper(upper, name, len, sizeof(upper));
    const SymbolTable &t = impl_->tables[impl_->curIdx];
    int i = SymFind(t, upper, len);
    if (i < 0 || !t.items[i].defined)
        return false;
    if (value)
        *value = t.items[i].value;
    return true;
}

unsigned CAsm6502::SymbolCount() const
{
    if (!impl_)
        return 0;
    const SymbolTable &t = impl_->tables[impl_->curIdx];
    unsigned n = 0;
    for (unsigned i = 0; i < t.count; ++i) {
        const Symbol &s = t.items[i];
        if (s.defined && s.name[0] != '?' && s.name[0] != '#')
            ++n;
    }
    return n;
}

bool CAsm6502::GetSymbolAt(unsigned index, const char **name, unsigned *value) const
{
    if (!impl_)
        return false;
    const SymbolTable &t = impl_->tables[impl_->curIdx];
    unsigned n = 0;
    for (unsigned i = 0; i < t.count; ++i) {
        const Symbol &s = t.items[i];
        if (!s.defined || s.name[0] == '?' || s.name[0] == '#')
            continue;
        if (n == index) {
            if (name)
                *name = s.name;
            if (value)
                *value = s.value;
            return true;
        }
        ++n;
    }
    return false;
}

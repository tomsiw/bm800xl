/*
 * Host test harness for src/monitor/asm6502.{h,cpp}.
 *
 * Compiled for the build machine, not for the Pi.  From the repository root,
 * in the MSYS2 shell:
 *
 *   g++ -std=c++17 -O2 -I src/monitor src/monitor/asm6502.cpp \
       scripts/asm6502_test.cpp -o build/asm6502_test
 *   ./build/asm6502_test
 *
 * The harness covers the opcode table, addressing modes, expressions,
 * directives, macros, conditionals, includes, error/no-emit behaviour, symbol
 * APIs and the disassembler.  It is not part of the kernel image.
 */
#include "asm6502.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>

static unsigned char g_mem[65536];
static unsigned g_emitCount;
static unsigned g_diagCount;
static char g_diagMsg[128][160];
static unsigned g_diagLine[128];
static int g_checks;
static int g_failures;

static void Check(bool ok, const char *what, int line)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(x) Check((x), #x, __LINE__)

static void EmitCb(void *, unsigned addr, unsigned char byte)
{
    ++g_emitCount;
    g_mem[addr & 0xFFFFu] = byte;
}

static void DiagCb(void *, unsigned line, const char *msg)
{
    if (g_diagCount < 128) {
        std::strncpy(g_diagMsg[g_diagCount], msg, sizeof(g_diagMsg[0]) - 1);
        g_diagMsg[g_diagCount][sizeof(g_diagMsg[0]) - 1] = 0;
        g_diagLine[g_diagCount] = line;
    }
    ++g_diagCount;
}

static void ResetEnv()
{
    std::memset(g_mem, 0xA5, sizeof(g_mem));
    g_emitCount = 0;
    g_diagCount = 0;
    std::memset(g_diagMsg, 0, sizeof(g_diagMsg));
    std::memset(g_diagLine, 0, sizeof(g_diagLine));
}

static bool HasDiag(const char *substr, unsigned *lineOut = 0)
{
    unsigned n = g_diagCount < 128 ? g_diagCount : 128;
    for (unsigned i = 0; i < n; ++i) {
        if (std::strstr(g_diagMsg[i], substr)) {
            if (lineOut)
                *lineOut = g_diagLine[i];
            return true;
        }
    }
    return false;
}

static bool Run(CAsm6502 &a, const char *src, unsigned origin = 0x2000)
{
    ResetEnv();
    return a.Assemble(src, (unsigned)std::strlen(src), origin);
}

static void ExpectBytes(const unsigned char *expected, unsigned n, const char *what,
                        unsigned base = 0x2000, int line = 0)
{
    ++g_checks;
    bool ok = g_emitCount == n;
    for (unsigned i = 0; ok && i < n; ++i)
        if (g_mem[base + i] != expected[i])
            ok = false;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: %s (emitCount=%u expected=%u)\n", line, what, g_emitCount, n);
        std::printf("  got: ");
        for (unsigned i = 0; i < g_emitCount && i < 64; ++i)
            std::printf("%02X ", g_mem[base + i]);
        std::printf("\n  exp: ");
        for (unsigned i = 0; i < n && i < 64; ++i)
            std::printf("%02X ", expected[i]);
        std::printf("\n");
    }
}
#define EXPECT_BYTES(arr, base) ExpectBytes((arr), (unsigned)sizeof(arr), #arr, (base), __LINE__)

static void ExpectFail(CAsm6502 &a, const char *src, const char *diagSubstr, const char *what,
                       int line, unsigned origin = 0x2000)
{
    bool ok = Run(a, src, origin);
    ++g_checks;
    if (ok || g_emitCount != 0 || g_diagCount == 0 || !HasDiag(diagSubstr)) {
        ++g_failures;
        std::printf("FAIL line %d: %s (ok=%d emits=%u diags=%u need diag '%s')\n", line, what,
                    (int)ok, g_emitCount, g_diagCount, diagSubstr);
        unsigned n = g_diagCount < 128 ? g_diagCount : 128;
        for (unsigned i = 0; i < n; ++i)
            std::printf("  diag[%u] line %u: %s\n", i, g_diagLine[i], g_diagMsg[i]);
    }
}
#define EXPECT_FAIL(src, sub) ExpectFail(a, src, sub, #src, __LINE__)

/* ---------------------------------------------------------------------- */
/* Include resolver fixtures                                               */
/* ---------------------------------------------------------------------- */

struct IncFixture {
    const char *name;
    const char *data;
};

static const IncFixture g_includes[] = {
    {"inc1.inc", "INC1 = $42\n .BYTE INC1\n"},
    {"inc2.inc", " .INCLUDE #inc3.inc\n .BYTE 9\n"},
    {"inc3.inc", "INC3 = $55\n .BYTE INC3\n"},
    {"bad.inc", " NOP\n LDA MISSING\n"},
    {"cyc.inc", " .INCLUDE #cyc.inc\n"},
};

static const char *IncludeCb(void *, const char *spec, unsigned *length)
{
    for (unsigned i = 0; i < sizeof(g_includes) / sizeof(g_includes[0]); ++i) {
        if (std::strcmp(g_includes[i].name, spec) == 0) {
            if (length)
                *length = (unsigned)std::strlen(g_includes[i].data);
            return g_includes[i].data;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------------- */
/* Tests                                                                   */
/* ---------------------------------------------------------------------- */

static void TestBasic(CAsm6502 &a)
{
    static const char src[] =
        "*=$2000\n"
        "START LDA #$00\n"
        "      STA $80\n"
        "LOOP  INX\n"
        "      BNE LOOP\n"
        "      JMP START\n"
        "      LDA #<START\n"
        "      LDX #>START\n"
        "      RTS\n";
    char copy[sizeof(src)];
    std::memcpy(copy, src, sizeof(src));
    bool ok = Run(a, src);
    CHECK(ok);
    CHECK(std::memcmp(copy, src, sizeof(src)) == 0);
    static const unsigned char exp[] = {
        0xA9, 0x00, 0x85, 0x80, 0xE8, 0xD0, 0xFD, 0x4C,
        0x00, 0x20, 0xA9, 0x00, 0xA2, 0x20, 0x60
    };
    EXPECT_BYTES(exp, 0x2000);
    CHECK(g_emitCount == sizeof(exp));
    unsigned v = 0;
    CHECK(a.LookupSymbol("START", &v) && v == 0x2000);
    CHECK(a.LookupSymbol("loop", &v) && v == 0x2004);
    CHECK(!a.LookupSymbol("NOPE", &v));

    unsigned count = a.SymbolCount();
    CHECK(count == 2);
    bool sawStart = false, sawLoop = false;
    for (unsigned i = 0; i < count; ++i) {
        const char *name = 0;
        unsigned val = 0;
        CHECK(a.GetSymbolAt(i, &name, &val));
        if (name && std::strcmp(name, "START") == 0 && val == 0x2000)
            sawStart = true;
        if (name && std::strcmp(name, "LOOP") == 0 && val == 0x2004)
            sawLoop = true;
    }
    CHECK(sawStart && sawLoop);
    CHECK(!a.GetSymbolAt(count, 0, 0));

    a.Reset();
    CHECK(a.SymbolCount() == 0);
    CHECK(!a.LookupSymbol("START", &v));

    /* Assemble again with the same object: symbols must be fresh. */
    ok = Run(a, "*=$3000\nFOO .BYTE 1\n");
    CHECK(ok);
    CHECK(g_emitCount == 1 && g_mem[0x3000] == 1);
    CHECK(a.LookupSymbol("FOO", &v) && v == 0x3000);
    CHECK(!a.LookupSymbol("START", &v));
    CHECK(a.SymbolCount() == 1);

    /* Disassembly of the branch from the first program. */
    ok = Run(a, src);
    CHECK(ok);
    {
        unsigned char b[2] = {g_mem[0x2005], g_mem[0x2006]};
        struct Ctx {
            unsigned char *b;
        } ctx = {b};
        unsigned len = Asm6502Disassemble(0x2005, [](void *c, unsigned addr) -> unsigned char {
            Ctx *x = (Ctx *)c;
            return x->b[(addr - 0x2005) & 1];
        }, &ctx, 0, 0);
        CHECK(len == 2);
    }
}

static void TestAddressingModes(CAsm6502 &a)
{
    static const char src[] =
        "*=$2000\n"
        " LDA #$12\n"
        " LDA $34\n"
        " LDA $34,X\n"
        " LDA $1234\n"
        " LDA $1234,X\n"
        " LDA $1234,Y\n"
        " LDA ($34,X)\n"
        " LDA ($34),Y\n"
        " STA $34\n"
        " STA $34,X\n"
        " STA $1234\n"
        " STA $1234,X\n"
        " STA $1234,Y\n"
        " STA ($34,X)\n"
        " STA ($34),Y\n"
        " LDX #$12\n"
        " LDX $34\n"
        " LDX $34,Y\n"
        " LDX $1234\n"
        " LDX $1234,Y\n"
        " LDY #$12\n"
        " LDY $34\n"
        " LDY $34,X\n"
        " LDY $1234\n"
        " LDY $1234,X\n";
    static const unsigned char exp[] = {
        0xA9, 0x12, 0xA5, 0x34, 0xB5, 0x34, 0xAD, 0x34, 0x12, 0xBD, 0x34, 0x12,
        0xB9, 0x34, 0x12, 0xA1, 0x34, 0xB1, 0x34,
        0x85, 0x34, 0x95, 0x34, 0x8D, 0x34, 0x12, 0x9D, 0x34, 0x12, 0x99, 0x34, 0x12,
        0x81, 0x34, 0x91, 0x34,
        0xA2, 0x12, 0xA6, 0x34, 0xB6, 0x34, 0xAE, 0x34, 0x12, 0xBE, 0x34, 0x12,
        0xA0, 0x12, 0xA4, 0x34, 0xB4, 0x34, 0xAC, 0x34, 0x12, 0xBC, 0x34, 0x12
    };
    CHECK(Run(a, src));
    EXPECT_BYTES(exp, 0x2000);

    static const char src2[] =
        "*=$2000\n"
        " LDA !$12\n"
        " LDA $0012\n"
        " LDA $12,X\n"
        " LDA !$12,X\n"
        " LDY $10,X\n"
        " LDX $10,Y\n"
        " LDA $10,Y\n"
        " ASL\n"
        " ASL A\n"
        " ROL A\n"
        " LSR A\n"
        " ROR A\n"
        " BRK\n"
        " NOP\n";
    static const unsigned char exp2[] = {
        0xAD, 0x12, 0x00, 0xA5, 0x12, 0xB5, 0x12, 0xBD, 0x12, 0x00,
        0xB4, 0x10, 0xB6, 0x10, 0xB9, 0x10, 0x00,
        0x0A, 0x0A, 0x2A, 0x4A, 0x6A, 0x00, 0xEA
    };
    CHECK(Run(a, src2));
    EXPECT_BYTES(exp2, 0x2000);

    static const char src3[] =
        "*=$2000\n"
        " ADC #1\n AND #2\n CMP #3\n EOR #4\n ORA #5\n SBC #6\n"
        " ADC $10\n AND $10,X\n CMP $10,Y\n EOR $1234\n ORA $1234,X\n SBC $1234,Y\n"
        " CPX #1\n CPY #2\n CPX $10\n CPY $10\n CPX $1234\n CPY $1234\n"
        " DEC $10\n DEC $10,X\n DEC $1234\n DEC $1234,X\n"
        " INC $10\n INC $10,X\n INC $1234\n INC $1234,X\n"
        " BIT $10\n BIT $1234\n"
        " JMP $1234\n JMP ($1234)\n JSR $1234\n";
    CHECK(Run(a, src3));
    /* spot-check key opcodes */
    CHECK(g_mem[0x2000] == 0x69 && g_mem[0x2001] == 0x01);
    CHECK(g_mem[0x2002] == 0x29 && g_mem[0x2003] == 0x02);
    CHECK(g_mem[0x2004] == 0xC9 && g_mem[0x2005] == 0x03);
    CHECK(g_mem[0x2006] == 0x49 && g_mem[0x2007] == 0x04);
    CHECK(g_mem[0x2008] == 0x09 && g_mem[0x2009] == 0x05);
    CHECK(g_mem[0x200A] == 0xE9 && g_mem[0x200B] == 0x06);

    static const char src4[] =
        "*=$2000\n"
        "ZP = $42\n"
        " LDA ZP\n"
        " LDA ZP+$100\n"
        " LDA <$1234\n"
        " LDA [ZP+2]*2\n";
    static const unsigned char exp4[] = {
        0xA5, 0x42, 0xAD, 0x42, 0x01, 0xA5, 0x34, 0xA5, 0x88
    };
    CHECK(Run(a, src4));
    EXPECT_BYTES(exp4, 0x2000);

    /* All eleven branch mnemonics. */
    static const char src5[] =
        "BRA_PLACE = $2000\n"
        "*=$2000\n"
        " BCC $2000\n BCS $2000\n BEQ $2000\n BMI $2000\n BNE $2000\n"
        " BPL $2000\n BVC $2000\n BVS $2000\n";
    static const unsigned char exp5[] = {
        0x90, 0xFE, 0xB0, 0xFC, 0xF0, 0xFA, 0x30, 0xF8,
        0xD0, 0xF6, 0x10, 0xF4, 0x50, 0xF2, 0x70, 0xF0
    };
    CHECK(Run(a, src5));
    EXPECT_BYTES(exp5, 0x2000);
}

static void TestForwardZeroPageAndDirectives(CAsm6502 &a)
{
    static const char src[] =
        "*=$2000\n"
        " LDA ZPVAR\n"
        " RTS\n"
        "*=$10\n"
        "ZPVAR .BYTE 0\n";
    CHECK(Run(a, src));
    static const unsigned char exp[] = {0xA5, 0x10, 0x60};
    CHECK(g_emitCount == 4);
    for (unsigned i = 0; i < 3; ++i)
        CHECK(g_mem[0x2000 + i] == exp[i]);
    CHECK(g_mem[0x10] == 0x00);

    static const char src2[] =
        "*=$2000\n"
        "FOO = $1234\n"
        "BAR .= FOO+1\n"
        "VAL = 3*[FOO & $FF] + 1\n"
        " .WORD FOO,1,-1\n"
        " .DBYTE $1234,1,-1\n"
        " .BYTE VAL\n"
        "BUF .DS 4\n"
        "AFTER .BYTE 1\n";
    CHECK(Run(a, src2));
    static const unsigned char exp2[] = {
        0x34, 0x12, 0x01, 0x00, 0xFF, 0xFF,
        0x12, 0x34, 0x00, 0x01, 0xFF, 0xFF,
        0x9D, 0x01
    };
    /* The 0x01 is at 0x2011, not adjacent to 0x9D. */
    CHECK(g_emitCount == 14);
    for (unsigned i = 0; i < 13; ++i)
        CHECK(g_mem[0x2000 + i] == exp2[i]);
    CHECK(g_mem[0x2011] == 0x01);
    for (unsigned i = 0; i < 4; ++i)
        CHECK(g_mem[0x200D + i] == 0xA5);
    unsigned v = 0;
    CHECK(a.LookupSymbol("FOO", &v) && v == 0x1234);
    CHECK(a.LookupSymbol("BAR", &v) && v == 0x1235);
    CHECK(a.LookupSymbol("VAL", &v) && v == 0x9D);
    CHECK(a.LookupSymbol("BUF", &v) && v == 0x200D);
    CHECK(a.LookupSymbol("AFTER", &v) && v == 0x2011);
}

static void TestExpressions(CAsm6502 &a)
{
    static const char src[] =
        "*=$2000\n"
        " .BYTE 2+3*4\n"
        " .BYTE [2+3]*4\n"
        " .BYTE $F0 & $3C\n"
        " .BYTE $F0 ! $0F\n"
        " .BYTE $FF A $0F\n"
        " .BYTE $FF ^ $0F\n"
        " .BYTE 3=3, 3<>4, 4<5, 5<=5, 6>5, 6>=6\n"
        " .BYTE 1 .AND 0, 1 .OR 0, .NOT 0, .NOT 5\n"
        " .BYTE <$1234, >$1234\n"
        " .BYTE -1 & $FF\n"
        " .BYTE $1234 / $100\n"
        " .BYTE 'A', 'Z+1\n"
        " .BYTE 1 .OR 0 .AND 0\n"
        " .BYTE .NOT 0 * 2\n"
        " .BYTE 1+2*3&$0F\n"
        " .BYTE 5 > 3 .AND 2 < 1\n"
        " .WORD >$1234+$100\n";
    static const unsigned char exp[] = {
        0x0E, 0x14, 0x30, 0xFF, 0xF0, 0xF0,
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x00, 0x01, 0x01, 0x00,
        0x34, 0x12, 0xFF, 0x12, 0x41, 0x5B,
        0x01, 0x02, 0x07, 0x00, 0x12, 0x01
    };
    CHECK(Run(a, src));
    EXPECT_BYTES(exp, 0x2000);

    static const char src2[] =
        "*=$2000\n"
        " .BYTE .DEF LATER\n"
        " .BYTE .REF LATER2\n"
        " .WORD LATER2\n"
        " .BYTE .REF LATER2\n"
        "LATER = 1\n"
        " .BYTE .DEF LATER\n"
        " .IF .DEF LATER\n"
        " .BYTE $AA\n"
        " .ENDIF\n"
        "LATER2 = $1234\n";
    static const unsigned char exp2[] = {0x00, 0x00, 0x34, 0x12, 0x01, 0x01, 0xAA};
    CHECK(Run(a, src2));
    EXPECT_BYTES(exp2, 0x2000);
}

static void TestConditionals(CAsm6502 &a)
{
    static const char src[] =
        "*=$2000\n"
        "FLAG = 1\n"
        " .IF FLAG\n"
        " .BYTE 1\n"
        " .IF 0\n"
        " .BYTE 2\n"
        " .ELSE\n"
        " .BYTE 3\n"
        " .ENDIF\n"
        " .ELSE\n"
        " .BYTE 4\n"
        " .ENDIF\n"
        " .IF .NOT FLAG\n"
        " .BYTE 5\n"
        " .ELSE\n"
        " .BYTE 6\n"
        " .ENDIF\n"
        " .IF 0\n"
        " .ERROR \"SKIPPED\"\n"
        " LDA NOT_DEFINED\n"
        " .MACRO HIDDEN\n"
        " .BYTE 9\n"
        " .ENDM\n"
        " .ELSE\n"
        " .BYTE 7\n"
        " .ENDIF\n";
    static const unsigned char exp[] = {0x01, 0x03, 0x06, 0x07};
    CHECK(Run(a, src));
    CHECK(g_diagCount == 0);
    EXPECT_BYTES(exp, 0x2000);

    static const char src2[] =
        "*=$2000\n"
        " .IF .DEF FOO\n"
        " .BYTE 1\n"
        " .ENDIF\n"
        "FOO = 1\n"
        " .IF .DEF FOO\n"
        " .BYTE 2\n"
        " .ENDIF\n";
    static const unsigned char exp2[] = {0x02};
    CHECK(Run(a, src2));
    EXPECT_BYTES(exp2, 0x2000);
}

static void TestMacros(CAsm6502 &a)
{
    static const char src[] =
        "*=$2000\n"
        " .MACRO PUSHXY\n"
        " TXA\n"
        " PHA\n"
        " TYA\n"
        " PHA\n"
        " .ENDM\n"
        " .MACRO MOVE6\n"
        " LDX #5\n"
        "LOOP LDA FROM,X\n"
        " STA TO,X\n"
        " DEX\n"
        " BPL LOOP\n"
        " .ENDM\n"
        " .MACRO SHOW\n"
        " .IF %0=0 .OR %0>2\n"
        " .ERROR \"BAD COUNT\"\n"
        " .ELSE\n"
        " LDA %1\n"
        " .BYTE %$2\n"
        " .ENDIF\n"
        " .ENDM\n"
        "START PUSHXY\n"
        " MOVE6\n"
        " SHOW $12,\"AB\"\n"
        " RTS\n"
        "FROM .BYTE 1,2,3,4,5,6\n"
        "TO   .DS 6\n";
    static const unsigned char exp[] = {
        0x8A, 0x48, 0x98, 0x48,
        0xA2, 0x05,
        0xBD, 0x14, 0x20,
        0x9D, 0x1A, 0x20,
        0xCA,
        0x10, 0xF7,
        0xA5, 0x12,
        0x41, 0x42,
        0x60,
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06
    };
    CHECK(Run(a, src));
    EXPECT_BYTES(exp, 0x2000);
    unsigned v = 0;
    CHECK(a.LookupSymbol("START", &v) && v == 0x2000);
    CHECK(a.LookupSymbol("FROM", &v) && v == 0x2014);
    CHECK(a.LookupSymbol("TO", &v) && v == 0x201A);
    CHECK(!a.LookupSymbol("LOOP", &v));
    for (unsigned i = 0; i < 6; ++i)
        CHECK(g_mem[0x201A + i] == 0xA5);

    static const char src2[] =
        "*=$2000\n"
        "LOOP NOP\n"
        " .MACRO SPIN\n"
        "LOOP DEX\n"
        " BNE LOOP\n"
        " .ENDM\n"
        " SPIN\n"
        " SPIN\n";
    static const unsigned char exp2[] = {0xEA, 0xCA, 0xD0, 0xFD, 0xCA, 0xD0, 0xFD};
    CHECK(Run(a, src2));
    EXPECT_BYTES(exp2, 0x2000);
    CHECK(a.LookupSymbol("LOOP", &v) && v == 0x2000);

    static const char src3[] =
        "*=$2000\n"
        " .MACRO INNER\n"
        " .BYTE %1\n"
        " .ENDM\n"
        " .MACRO OUTER\n"
        " INNER %1+1\n"
        " .ENDM\n"
        " .MACRO PSTR\n"
        " .BYTE \"%$1\"\n"
        " .ENDM\n"
        " OUTER 5\n"
        " PSTR XY\n";
    static const unsigned char exp3[] = {0x06, 'X', 'Y'};
    CHECK(Run(a, src3));
    EXPECT_BYTES(exp3, 0x2000);

    static const char src4[] =
        "*=$2000\n"
        " .MACRO ZPARAM\n"
        " .BYTE %0\n"
        " .BYTE %1\n"
        " .ENDM\n"
        " ZPARAM $34\n";
    static const unsigned char exp4[] = {0x01, 0x34};
    CHECK(Run(a, src4));
    EXPECT_BYTES(exp4, 0x2000);
}

static void TestLocals(CAsm6502 &a)
{
    static const char src[] =
        "*=$2000\n"
        " INX\n"
        "?L1 DEX\n"
        " BNE ?L1\n"
        " .LOCAL\n"
        "?L1 DEY\n"
        " BNE ?L1\n"
        " .LOCAL\n"
        "?K = 6\n"
        " LDY #?K\n";
    static const unsigned char exp[] = {
        0xE8, 0xCA, 0xD0, 0xFD, 0x88, 0xD0, 0xFD, 0xA0, 0x06
    };
    CHECK(Run(a, src));
    EXPECT_BYTES(exp, 0x2000);
    unsigned v = 0;
    CHECK(!a.LookupSymbol("?L1", &v));
    CHECK(!a.LookupSymbol("?K", &v));
}

static void TestOptObj(CAsm6502 &a)
{
    static const char src[] =
        "*=$2000\n"
        " .BYTE 1\n"
        " .OPT NO OBJ\n"
        " .BYTE 2\n"
        " .OPT NO LIST, OBJ\n"
        " .BYTE 3\n"
        " .OPT LIST\n"
        " .BYTE 4\n";
    CHECK(Run(a, src));
    CHECK(g_emitCount == 3);
    CHECK(g_mem[0x2000] == 1);
    CHECK(g_mem[0x2001] == 0xA5);
    CHECK(g_mem[0x2002] == 3);
    CHECK(g_mem[0x2003] == 4);

    static const char src2[] =
        "*=$2000\n"
        " .OPT NOOBJ\n"
        " .BYTE 5\n"
        " .OPT OBJ\n"
        " .BYTE 6\n";
    CHECK(Run(a, src2));
    CHECK(g_emitCount == 1);
    CHECK(g_mem[0x2000] == 0xA5);
    CHECK(g_mem[0x2001] == 6);

    static const char src3[] =
        " LDA #$01\n"
        " RTS\n";
    CHECK(Run(a, src3, 0x3000));
    CHECK(g_emitCount == 3);
    CHECK(g_mem[0x3000] == 0xA9 && g_mem[0x3001] == 0x01 && g_mem[0x3002] == 0x60);

    static const char src4[] =
        "*=$2000\n"
        "LOC *= $1234\n"
        " .BYTE 1\n";
    CHECK(Run(a, src4, 0x2000));
    unsigned v = 0;
    CHECK(a.LookupSymbol("LOC", &v) && v == 0x2000);
    CHECK(g_emitCount == 1 && g_mem[0x1234] == 1 && g_mem[0x2000] == 0xA5);

    static const char src5[] =
        "*=$2000\n"
        " .ORG $2002\n"
        " .BYTE 7\n";
    CHECK(Run(a, src5));
    CHECK(g_emitCount == 1 && g_mem[0x2002] == 7 && g_mem[0x2000] == 0xA5);

    static const char src6[] =
        "*=$2000\n"
        "BUF *= *+4\n"
        " .BYTE 1\n";
    CHECK(Run(a, src6));
    CHECK(a.LookupSymbol("BUF", &v) && v == 0x2000);
    CHECK(g_emitCount == 1 && g_mem[0x2004] == 1);
    CHECK(g_mem[0x2000] == 0xA5 && g_mem[0x2003] == 0xA5);
}

static void TestBytesAndFloats(CAsm6502 &a)
{
    static const char src[] =
        "*=$2000\n"
        " .BYTE \"Hi; there\",0,'A','B',$FF,-1\n"
        " .BYTE +$80,\"ABC\",-1\n"
        " .BYTE +$40,\"A12\"\n"
        " .SBYTE \"Hello!\"\n"
        " .SBYTE +$40,\"A12\"\n"
        " .CBYTE 1,\"SYSTEM\"\n"
        " .BYTE \"aBc\"\n";
    static const unsigned char exp[] = {
        'H', 'i', ';', ' ', 't', 'h', 'e', 'r', 'e', 0x00, 'A', 'B', 0xFF, 0xFF,
        0xC1, 0xC2, 0xC3, 0x7F,
        0x81, 0x71, 0x72,
        0x28, 0x65, 0x6C, 0x6C, 0x6F, 0x01,
        0x61, 0x51, 0x52,
        0x01, 'S', 'Y', 'S', 'T', 'E', 'M' ^ 0x80,
        'a', 'B', 'c'
    };
    CHECK(Run(a, src));
    EXPECT_BYTES(exp, 0x2000);

    static const char src2[] =
        "*=$2000\n"
        " .FLOAT 0.02, 37.0, 3.14156295, -2.718281828, 0\n"
        " .FLOAT 99.999999999\n";
    static const unsigned char exp2[] = {
        0x3F, 0x02, 0x00, 0x00, 0x00, 0x00,
        0x40, 0x37, 0x00, 0x00, 0x00, 0x00,
        0x40, 0x03, 0x14, 0x15, 0x62, 0x95,
        0xC0, 0x02, 0x71, 0x82, 0x81, 0x83,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x41, 0x01, 0x00, 0x00, 0x00, 0x00
    };
    CHECK(Run(a, src2));
    EXPECT_BYTES(exp2, 0x2000);

    static const char src3[] =
        "*=$2000\n"
        " .BYTE $02,$1A,$80\n";
    static const unsigned char exp3[] = {0x02, 0x1A, 0x80};
    CHECK(Run(a, src3));
    EXPECT_BYTES(exp3, 0x2000);
}

static void TestIncludes(CAsm6502 &a)
{
    static const char src[] =
        "*=$2000\n"
        " .INCLUDE #inc1.inc\n"
        " .INCLUDE \"inc2.inc\"\n"
        " .BYTE INC1+1\n"
        " .END\n"
        " .BYTE 99\n";
    static const unsigned char exp[] = {0x42, 0x55, 0x09, 0x43};
    CHECK(Run(a, src));
    EXPECT_BYTES(exp, 0x2000);

    EXPECT_FAIL(" NOP\n LDA MISSING\n", "undefined symbol: MISSING");
    EXPECT_FAIL("*=$2000\n .INCLUDE #bad.inc\n", "bad.inc: undefined symbol: MISSING");
    unsigned line = 0;
    CHECK(HasDiag("bad.inc: undefined symbol", &line) && line == 2);
    EXPECT_FAIL("*=$2000\n .INCLUDE #nope.inc\n", "cannot include: nope.inc");
    EXPECT_FAIL("*=$2000\n .INCLUDE #cyc.inc\n", "recursive include: cyc.inc");
}

static void TestErrors(CAsm6502 &a)
{
    EXPECT_FAIL("*=$2000\n LDA MISSING\n RTS\n", "undefined symbol: MISSING");
    EXPECT_FAIL("*=$2000\n NOP\n .ERROR \"BOOM\"\n", "BOOM");
    EXPECT_FAIL("*=$2000\n .BYTE 300\n", "value out of byte range");
    EXPECT_FAIL("*=$2000\n .BYTE -300\n", "value out of byte range");
    EXPECT_FAIL("*=$2000\n BRA $2000\n", "65C02 instruction not supported: BRA");
    EXPECT_FAIL("*=$2000\n PHX\n", "65C02 instruction not supported: PHX");
    EXPECT_FAIL("*=$2000\n LDA ($10)\n", "65C02 addressing mode (zp) not supported for LDA");
    EXPECT_FAIL("*=$2000\n JMP ($1234,X)\n", "65C02 addressing mode not supported: JMP (abs,X)");
    EXPECT_FAIL("*=$2000\n BIT $10,X\n", "addressing mode not supported for BIT");
    EXPECT_FAIL("*=$2000\n .DS 200\n BEQ $2000\n", "branch target out of range");
    EXPECT_FAIL("*=$2000\nX = 1\nX = 2\n", "symbol already defined: X");
    EXPECT_FAIL("*=$2000\nX .= 1\nX = 2\n", "symbol already defined: X");
    EXPECT_FAIL("*=$2000\nL NOP\nL .= 5\n", "symbol already defined: L");
    EXPECT_FAIL("*=$2000\n .BYTE 1,\n", "missing operand");
    EXPECT_FAIL("*=$2000\n LDA #$1234\n", "immediate value out of range");
    EXPECT_FAIL("*=$2000\n LDA #$100\n", "immediate value out of range");
    EXPECT_FAIL("*=$2000\n LDA ($1234),Y\n", "zero page address out of range");
    EXPECT_FAIL("*=$2000\n .OPT BOGUS\n", "unknown .OPT option: BOGUS");
    EXPECT_FAIL("*=$2000\n .FLOAT abc\n", "bad .FLOAT constant");
    EXPECT_FAIL("*=$2000\n .IF 1\n NOP\n", "missing .ENDIF");
    EXPECT_FAIL("*=$2000\n .MACRO M\n NOP\n", "missing .ENDM");
    EXPECT_FAIL("*=$2000\n .INCLUDE #nope.inc\n", "cannot include");
    EXPECT_FAIL("*=$2000\n LDA !($10)\n", "! cannot be used with indirect mode");
    EXPECT_FAIL("*=$2000\n .BYTE \"unterminated\n", "unterminated string");
    EXPECT_FAIL("*=$2000\n .BYTE 1+2*3*4 + 256\n", "value out of byte range");
    EXPECT_FAIL("*=$2000\n .WORD\n", "missing operand");
    EXPECT_FAIL("*=$2000\n .DBYTE\n", "missing operand");
    EXPECT_FAIL("*=$2000\n LDX $1234,X\n", "addressing mode not supported for LDX");
    EXPECT_FAIL("*=$2000\n STX $1234,Y\n", "zero page address out of range");
    EXPECT_FAIL("*=$2000\n .ENDM\n", ".ENDM without .MACRO");
    EXPECT_FAIL("*=$2000\n .ELSE\n", ".ELSE without .IF");
    EXPECT_FAIL("*=$2000\n .ENDIF\n", ".ENDIF without .IF");
    EXPECT_FAIL("*=$2000\n .IF 1 .AND [2/0]\n NOP\n .ENDIF\n", "division by zero");
    EXPECT_FAIL("*=$2000\n .BYTE [1+2\n", "missing ]");
    EXPECT_FAIL("*=$2000\n .BYTE (1+2)\n", "use [ ] for expression grouping");

    /* Line numbers: comments and blank lines count. */
    bool ok = Run(a, "\n\n; comment\n LDA MISSING\n");
    CHECK(!ok && g_emitCount == 0);
    unsigned line = 0;
    CHECK(HasDiag("undefined symbol: MISSING", &line) && line == 4);

    /* A failed assembly never calls emit, even after valid output lines. */
    ResetEnv();
    ok = a.Assemble("*=$2000\n NOP\n NOP\n .ERROR \"late\"\n", 30, 0x2000);
    CHECK(!ok && g_emitCount == 0);

    /* Error in the middle of a .BYTE list: nothing is emitted. */
    ResetEnv();
    static const char partial[] = "*=$2000\n .BYTE 1,2,300,4\n";
    ok = a.Assemble(partial, (unsigned)std::strlen(partial), 0x2000);
    CHECK(!ok && g_emitCount == 0);
    CHECK(HasDiag("value out of byte range"));
}

static void TestMisc(CAsm6502 &a)
{
    /* .TITLE/.PAGE accepted and ignored; .DS leaves memory alone. */
    static const char src[] =
        "*=$2000\n"
        " .TITLE \"MY PROGRAM\"\n"
        " .PAGE \"PAGE HEADING\"\n"
        " .BYTE $11\n"
        " .DS 3\n"
        " .BYTE $22\n";
    CHECK(Run(a, src));
    CHECK(g_emitCount == 2);
    CHECK(g_mem[0x2000] == 0x11 && g_mem[0x2004] == 0x22);
    for (unsigned i = 1; i < 4; ++i)
        CHECK(g_mem[0x2000 + i] == 0xA5);

    /* Case-insensitivity and labels beginning with @. */
    static const char src2[] =
        "*=$2000\n"
        "start lda #$ab\n"
        "@Loop dey\n"
        "       bne @loop\n"
        "       jmp start\n";
    static const unsigned char exp2[] = {0xA9, 0xAB, 0x88, 0xD0, 0xFD, 0x4C, 0x00, 0x20};
    CHECK(Run(a, src2));
    EXPECT_BYTES(exp2, 0x2000);

    /* Column-0 mnemonic without a label, and labels with a colon. */
    static const char src3[] =
        "*=$2000\n"
        "LDA #$01\n"
        "RTS\n"
        "FN: LDA #$02\n"
        " RTS\n";
    static const unsigned char exp3[] = {0xA9, 0x01, 0x60, 0xA9, 0x02, 0x60};
    CHECK(Run(a, src3));
    EXPECT_BYTES(exp3, 0x2000);
    unsigned v = 0;
    CHECK(a.LookupSymbol("FN", &v) && v == 0x2003);

    /* A '*' line comment that is not an origin. */
    static const char src4[] =
        "*=$2000\n"
        "* this is a comment\n"
        " .BYTE 5\n";
    static const unsigned char exp4[] = {0x05};
    CHECK(Run(a, src4));
    EXPECT_BYTES(exp4, 0x2000);

    /* No '#include'; multiple Assemble calls must be repeatable. */
    for (int i = 0; i < 3; ++i) {
        CHECK(Run(a, src4));
        CHECK(g_emitCount == 1 && g_mem[0x2000] == 5);
    }
}

/* ---------------------------------------------------------------------- */
/* Disassembler tests                                                      */
/* ---------------------------------------------------------------------- */

struct CodeCtx {
    unsigned char b[3];
};

static unsigned char ReadCode(void *ctx, unsigned addr)
{
    const CodeCtx *c = (const CodeCtx *)ctx;
    unsigned a = addr & 0xFFFFu;
    if (a >= 0x2000u && a < 0x2003u)
        return c->b[a - 0x2000u];
    return 0;
}

static void TestDisassembler(CAsm6502 &a)
{
    (void)a;
    static const unsigned char validList[] = {
        0x00, 0x01, 0x05, 0x06, 0x08, 0x09, 0x0A, 0x0D, 0x0E,
        0x10, 0x11, 0x15, 0x16, 0x18, 0x19, 0x1D, 0x1E,
        0x20, 0x21, 0x24, 0x25, 0x26, 0x28, 0x29, 0x2A, 0x2C, 0x2D, 0x2E,
        0x30, 0x31, 0x35, 0x36, 0x38, 0x39, 0x3D, 0x3E,
        0x40, 0x41, 0x45, 0x46, 0x48, 0x49, 0x4A, 0x4C, 0x4D, 0x4E,
        0x50, 0x51, 0x55, 0x56, 0x58, 0x59, 0x5D, 0x5E,
        0x60, 0x61, 0x65, 0x66, 0x68, 0x69, 0x6A, 0x6C, 0x6D, 0x6E,
        0x70, 0x71, 0x75, 0x76, 0x78, 0x79, 0x7D, 0x7E,
        0x81, 0x84, 0x85, 0x86, 0x88, 0x8A, 0x8C, 0x8D, 0x8E,
        0x90, 0x91, 0x94, 0x95, 0x96, 0x98, 0x99, 0x9A, 0x9D,
        0xA0, 0xA1, 0xA2, 0xA4, 0xA5, 0xA6, 0xA8, 0xA9, 0xAA, 0xAC, 0xAD, 0xAE,
        0xB0, 0xB1, 0xB4, 0xB5, 0xB6, 0xB8, 0xB9, 0xBA, 0xBC, 0xBD, 0xBE,
        0xC0, 0xC1, 0xC4, 0xC5, 0xC6, 0xC8, 0xC9, 0xCA, 0xCC, 0xCD, 0xCE,
        0xD0, 0xD1, 0xD5, 0xD6, 0xD8, 0xD9, 0xDD, 0xDE,
        0xE0, 0xE1, 0xE4, 0xE5, 0xE6, 0xE8, 0xE9, 0xEA, 0xEC, 0xED, 0xEE,
        0xF0, 0xF1, 0xF5, 0xF6, 0xF8, 0xF9, 0xFD, 0xFE
    };
    bool valid[256] = {false};
    for (unsigned i = 0; i < sizeof(validList); ++i)
        valid[validList[i]] = true;
    unsigned validCount = 0;
    for (unsigned i = 0; i < 256; ++i)
        if (valid[i])
            ++validCount;
    CHECK(validCount == 151);

    CAsm6502 roundtrip;
    roundtrip.SetEmitHandler(EmitCb, 0);
    roundtrip.SetDiagHandler(DiagCb, 0);

    unsigned byteCount = 0;
    unsigned goodRoundtrips = 0;
    for (unsigned b = 0; b < 256; ++b) {
        CodeCtx c;
        c.b[0] = (unsigned char)b;
        c.b[1] = 0x34;
        c.b[2] = 0x12;
        char out[64];
        std::memset(out, 0xEE, sizeof(out));
        unsigned len = Asm6502Disassemble(0x2000, ReadCode, &c, out, sizeof(out));
        bool isByte = std::strncmp(out, ".BYTE $", 7) == 0;
        CHECK(valid[b] ? !isByte : isByte);
        CHECK((unsigned char)out[sizeof(out) - 1] == 0xEE);
        if (isByte) {
            ++byteCount;
            char expect[16];
            std::snprintf(expect, sizeof(expect), ".BYTE $%02X", b);
            CHECK(std::strcmp(out, expect) == 0);
            CHECK(len == 1);
        } else {
            CHECK(len >= 1 && len <= 3);
        }
        ResetEnv();
        char line[80];
        std::snprintf(line, sizeof(line), "%s\n", out);
        bool ok = roundtrip.Assemble(line, (unsigned)std::strlen(line), 0x2000);
        bool bytesOk = ok && g_emitCount == len;
        for (unsigned i = 0; bytesOk && i < len; ++i)
            if (g_mem[0x2000 + i] != c.b[i])
                bytesOk = false;
        ++g_checks;
        if (!bytesOk) {
            ++g_failures;
            std::printf("FAIL roundtrip opcode %02X: text='%s' len=%u emits=%u ok=%d\n", b, out,
                        len, g_emitCount, (int)ok);
            unsigned n = g_diagCount < 128 ? g_diagCount : 128;
            for (unsigned i = 0; i < n; ++i)
                std::printf("  diag[%u] line %u: %s\n", i, g_diagLine[i], g_diagMsg[i]);
        } else {
            ++goodRoundtrips;
        }
    }
    CHECK(byteCount == 105);
    CHECK(goodRoundtrips == 256);

    struct Spot {
        unsigned char b[3];
        const char *expect;
        unsigned len;
    };
    static const Spot spots[] = {
        {{0xA9, 0x00, 0}, "LDA #$00", 2},
        {{0xA5, 0x12, 0}, "LDA $12", 2},
        {{0xAD, 0x34, 0x12}, "LDA $1234", 3},
        {{0xBD, 0x34, 0x12}, "LDA $1234,X", 3},
        {{0xB9, 0x34, 0x12}, "LDA $1234,Y", 3},
        {{0xB5, 0x12, 0}, "LDA $12,X", 2},
        {{0xB6, 0x12, 0}, "LDX $12,Y", 2},
        {{0xA1, 0x12, 0}, "LDA ($12,X)", 2},
        {{0xB1, 0x12, 0}, "LDA ($12),Y", 2},
        {{0x6C, 0x34, 0x12}, "JMP ($1234)", 3},
        {{0x4C, 0x34, 0x12}, "JMP $1234", 3},
        {{0x20, 0x34, 0x12}, "JSR $1234", 3},
        {{0xD0, 0xFE, 0}, "BNE $2000", 2},
        {{0xD0, 0x00, 0}, "BNE $2002", 2},
        {{0x0A, 0, 0}, "ASL A", 1},
        {{0xEA, 0, 0}, "NOP", 1},
        {{0x02, 0, 0}, ".BYTE $02", 1},
    };
    for (unsigned i = 0; i < sizeof(spots) / sizeof(spots[0]); ++i) {
        CodeCtx c;
        std::memset(&c, 0, sizeof(c));
        for (unsigned j = 0; j < 3; ++j)
            c.b[j] = spots[i].b[j];
        char out[64];
        unsigned len = Asm6502Disassemble(0x2000, ReadCode, &c, out, sizeof(out));
        ++g_checks;
        if (len != spots[i].len || std::strcmp(out, spots[i].expect) != 0) {
            ++g_failures;
            std::printf("FAIL disasm spot %u: got '%s' len %u, expected '%s' len %u\n", i, out,
                        len, spots[i].expect, spots[i].len);
        }
    }

    /* Truncation, null buffer, and reads-only-needed-bytes. */
    {
        CodeCtx c;
        c.b[0] = 0xAD;
        c.b[1] = 0x34;
        c.b[2] = 0x12;
        char small[5];
        std::memset(small, 'Z', sizeof(small));
        unsigned len = Asm6502Disassemble(0x2000, ReadCode, &c, small, sizeof(small));
        CHECK(len == 3);
        CHECK(std::strlen(small) == 4);
        CHECK(std::strcmp(small, "LDA ") == 0);
        char one[1];
        one[0] = 'Q';
        len = Asm6502Disassemble(0x2000, ReadCode, &c, one, sizeof(one));
        CHECK(len == 3 && one[0] == 0);
        len = Asm6502Disassemble(0x2000, ReadCode, &c, 0, 0);
        CHECK(len == 3);
        len = Asm6502Disassemble(0x2000, 0, 0, 0, 0);
        CHECK(len == 1);
    }
    {
        struct CountCtx {
            const unsigned char *mem;
            unsigned calls;
            unsigned addrs[4];
        };
        unsigned char m[3] = {0xEA, 0xEA, 0xEA};
        CountCtx cc = {m, 0, {0, 0, 0, 0}};
        char out[32];
        unsigned len = Asm6502Disassemble(0xFFFF, [](void *ctx, unsigned addr) -> unsigned char {
            CountCtx *x = (CountCtx *)ctx;
            if (x->calls < 4)
                x->addrs[x->calls] = addr;
            ++x->calls;
            return x->mem[0];
        }, &cc, out, sizeof(out));
        CHECK(len == 1 && cc.calls == 1 && cc.addrs[0] == 0xFFFF);
        CHECK(std::strcmp(out, "NOP") == 0);

        /* Operand fetch wraps at 16 bits: LDA abs at $FFFF reads $0000/$0001. */
        unsigned char m2[3] = {0xAD, 0x34, 0x12};
        CountCtx c2 = {m2, 0, {0, 0, 0, 0}};
        len = Asm6502Disassemble(0xFFFF, [](void *ctx, unsigned addr) -> unsigned char {
            CountCtx *x = (CountCtx *)ctx;
            if (x->calls < 4)
                x->addrs[x->calls] = addr;
            unsigned i = x->calls++;
            if (i == 0)
                return 0xAD;
            return i == 1 ? 0x34 : 0x12;
        }, &c2, out, sizeof(out));
        CHECK(len == 3 && c2.calls == 3);
        CHECK(c2.addrs[0] == 0xFFFF && c2.addrs[1] == 0 && c2.addrs[2] == 1);
        CHECK(std::strcmp(out, "LDA $1234") == 0);
    }
}

int main()
{
    CAsm6502 a;
    a.SetEmitHandler(EmitCb, 0);
    a.SetDiagHandler(DiagCb, 0);
    a.SetIncludeResolver(IncludeCb, 0);

    TestBasic(a);
    TestAddressingModes(a);
    TestForwardZeroPageAndDirectives(a);
    TestExpressions(a);
    TestConditionals(a);
    TestMacros(a);
    TestLocals(a);
    TestOptObj(a);
    TestBytesAndFloats(a);
    TestIncludes(a);
    TestErrors(a);
    TestMisc(a);
    TestDisassembler(a);

    /* Without a resolver, .INCLUDE must fail cleanly with no emits. */
    {
        CAsm6502 b;
        b.SetEmitHandler(EmitCb, 0);
        b.SetDiagHandler(DiagCb, 0);
        bool ok = Run(b, "*=$2000\n .INCLUDE #inc1.inc\n");
        CHECK(!ok && g_emitCount == 0 && HasDiag(".INCLUDE resolver not set"));
    }

    std::printf("%s: %d checks, %d failures\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
    return g_failures ? 1 : 0;
}

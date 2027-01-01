// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// acme_report — an ACME report listing (`acme -r`) turned into a .p2map
// (src/AcmeReport.h), then loaded by the debugger's own importer and read
// back address by address.
//
// The first fixture is real ACME output, not a hand-made imitation: ACME
// 0.97 "Zem" (28 June 2020), `acme -f plain -o out.bin -r report.txt
// -l labels.txt main.a`, on the source reproduced above it. The second is
// written to the shape ACME's svn trunk r517 prints (macro bodies under
// "macro from", "back", "done", no blank rows) — read from its source
// (input.c, macro.c, flow.c), not run. The third is hand-made in the 0.97
// layout for the !pseudopc cases the first does not reach.

#include "AcmeReport.h"
#include "DebuggerSourceMap.h"
#include "DebuggerSymbols.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <locale>
#include <string>

namespace {

using B = pom2::DebugBank;
namespace acme = pom2::acme;

// main.a, for reading the expectations below (sub/inc.a is "SUB nop / rts"):
//    1 ; demo                          17        }
//    2 !macro wait .n {                18        !byte 1,2,3,4,5,6,7,8,9,10,11,12
//    3        ldx #.n                  19        !pseudopc $9000 {
//    4 -      dex                      20 RELOC  lda RELOC
//    5        bne -                    21        nop
//    6 }                               22        }
//    7 OFFSET = $3800                  23        rts
//    8        *= $0800                 24 BASE
//    9 START  lda #$00                 25        !pseudopc BASE+OFFSET { ; "{" in a comment
//   10        sta $C050                26        !text "}"
//   11                                 27        jmp *
//   12        !source "sub/inc.a"      28        }
//   13        jsr SUB                  29        !fill 20, $ea
//   14        +wait 5                  30        *= $2000
//   15        !for i, 0, 3 {           31        brk
//   16        sta $0400+i
const char* kAcme097 =
    "\n"
    "; ******** Source: main.a\n"
    "     1                          ; demo\n"
    "     2                          !macro wait .n {\n"
    "     3                          \tldx #.n\n"
    "     4                          -\tdex\n"
    "     5                          \tbne -\n"
    "     6                          }\n"
    "     7                          OFFSET = $3800\n"
    "     8                          \t*= $0800\n"
    "     9  0800 a900               START\tlda #$00\n"
    "    10  0802 8d50c0             \tsta $C050\n"
    "    11                          \n"
    "\n"
    "; ******** Source: sub/inc.a\n"
    "     1  0805 ea                 SUB\tnop\n"
    "     2  0806 60                 \trts\n"
    "\n"
    "; ******** Source: main.a\n"
    "    13  0807 200508             \tjsr SUB\n"
    "    14  080a a205cad0fd         \t+wait 5\n"
    "    15                          \t!for i, 0, 3 {\n"
    "    16                          \tsta $0400+i\n"
    "    17  080f 8d00048d01048d02...\t}\n"
    "    18  081b 0102030405060708...\t!byte 1,2,3,4,5,6,7,8,9,10,11,12\n"
    "    19                          \t!pseudopc $9000 {\n"
    "    20  0827 ad0090             RELOC\tlda RELOC\n"
    "    21  082a ea                 \tnop\n"
    "    22                          \t}\n"
    "    23  082b 60                 \trts\n"
    "    24                          BASE\n"
    "    25                          \t!pseudopc BASE+OFFSET { ; \"{\" in a comment\n"
    "    26  082c 7d                 \t!text \"}\"\n"
    "    27  082d 4c2d40             \tjmp *\n"
    "    28                          \t}\n"
    "    29  0830 eaeaeaeaeaeaeaea...\t!fill 20, $ea\n"
    "    30                          \t*= $2000\n"
    "    31  2000 00                 \tbrk\n"
    "\n";

/// The label file ACME wrote beside it (`-l labels.txt`), as the debugger's
/// Symbols tab would hand it over.
bool labels(std::string_view name, long long& value)
{
    struct { const char* name; long long value; } const k[] = {
        {"SUB", 0x805}, {"i", 4}, {"RELOC", 0x9000}, {"START", 0x800},
        {"OFFSET", 0x3800}, {"BASE", 0x82c}};
    for (const auto& e : k)
        if (name == e.name) { value = e.value; return true; }
    return false;
}

/// A row exactly as ACME prints one: "%6d  %-4s %-19s%s".
std::string row(int line, const char* address, const char* bytes, const char* text)
{
    char out[256];
    std::snprintf(out, sizeof out, "%6d  %-4s %-19s%s\n", line, address, bytes, text);
    return out;
}

struct Loaded {
    acme::Conversion c;
    pom2::DebuggerSourceMap map;
    unsigned line(uint16_t a, B bank = {}) const
    {
        const auto* e = map.lookup({a, bank});
        return e ? e->line : 0u;
    }
    std::string file(uint16_t a) const
    {
        const auto* e = map.lookup({a, {}});
        return e ? e->file : std::string();
    }
};

bool load(Loaded& out, std::string_view report, std::string_view bank = {},
          const acme::SymbolLookup& lookup = {})
{
    std::string error;
    if (!acme::toSourceMap(report, out.c, error, bank, lookup)) return false;
    const bool ok = out.map.load(out.c.text, error);
    if (!ok) std::fprintf(stderr, "map refused: %s\n%s", error.c_str(), out.c.text.c_str());
    return ok;
}

void testRealAcme097()
{
    Loaded m;
    assert(load(m, kAcme097, {}, labels));
    assert(m.c.unresolved == 0 && m.c.skipped == 0);
    // Plain lines, and the included file and the return to the parent.
    assert(m.line(0x0800) == 9 && m.line(0x0801) == 9 && m.file(0x0800) == "main.a");
    assert(m.line(0x0802) == 10 && m.line(0x0804) == 10);
    assert(m.line(0x0805) == 1 && m.file(0x0805) == "sub/inc.a");
    assert(m.line(0x0806) == 2 && m.file(0x0806) == "sub/inc.a");
    assert(m.line(0x0807) == 13 && m.file(0x0807) == "main.a" && m.line(0x0809) == 13);
    // A macro call: its five bytes are listed on the call row.
    assert(m.line(0x080A) == 14 && m.line(0x080E) == 14);
    // The loop's twelve bytes sit on the row that closes it; the row shows
    // eight and "...", the rest runs on to the next listed address.
    assert(m.line(0x080F) == 17 && m.line(0x0817) == 17 && m.line(0x081A) == 17);
    assert(m.line(0x081B) == 18 && m.line(0x0826) == 18);
    // !pseudopc $9000: stored at $0827, mapped where it runs.
    assert(m.line(0x9000) == 20 && m.line(0x9002) == 20 && m.line(0x9003) == 21);
    assert(m.line(0x0827) == 0 && m.line(0x082A) == 0 && m.line(0x9004) == 0);
    assert(m.line(0x082B) == 23);
    // !pseudopc BASE+OFFSET: BASE from the label file, OFFSET from the
    // report's own assignment; a brace in a string and in a comment
    // counts for nothing.
    assert(m.line(0x402C) == 26 && m.line(0x402D) == 27 && m.line(0x402F) == 27);
    assert(m.line(0x082C) == 0);
    // "..." then a `*=`: the nine known bytes only, nothing guessed.
    assert(m.line(0x0830) == 29 && m.line(0x0838) == 29 && m.line(0x0839) == 0);
    assert(m.line(0x2000) == 31 && m.line(0x2001) == 0 && m.line(0x07FF) == 0);
    // Lines that emit nothing own no address.
    for (unsigned a = 0; a < 0x10000; ++a) {
        const unsigned l = m.line(static_cast<uint16_t>(a));
        assert(l != 8 && l != 15 && l != 16 && l != 19 && l != 22);
    }
    // Unqualified: the fallback for every bank.
    assert(m.line(0x0800, {B::Aux, 3}) == 9);

    // The text each line had, for a source file that is not on disk. 0.97
    // loses the `!source` line itself (line 12).
    const auto& text = m.c.sourceText;
    assert(text.at("main.a").at(9) == "START\tlda #$00");
    assert(text.at("main.a").at(8) == "\t*= $0800");
    assert(text.at("main.a").at(11).empty());
    assert(text.at("main.a").count(12) == 0);
    assert(text.at("sub/inc.a").at(1) == "SUB\tnop");

    // Without the label file, BASE is unknown: that block's two rows are
    // left out rather than placed at $082C, and counted.
    Loaded bare;
    assert(load(bare, kAcme097));
    assert(bare.c.unresolved == 2 && bare.line(0x082C) == 0 && bare.line(0x402C) == 0);
    assert(bare.line(0x9000) == 20);                 // a literal needs no label

    // A POM2 bank qualifier, when the caller names one.
    Loaded aux;
    assert(load(aux, kAcme097, "aux1", labels));
    assert(aux.line(0x0800, {B::Aux, 1}) == 9 && aux.line(0x0800, {B::Main}) == 0);
}

// Trunk r517: macro bodies are listed under "macro from", numbered in the
// file that defines them; "back" returns into a macro body (after a loop in
// it, a nested macro or a file it included); "Source:" names the file the
// listing returns to; blank rows are not printed.
void testTrunkMacroBanners()
{
    std::string r = "\n; ******** Source: main.a\n";
    r += row(1, "", "", "\t*= $0800");
    r += row(2, "0800", "a900", "\tlda #$00");
    r += row(3, "", "", "\t+outer");
    r += "\n; ******** macro from lib/macros.a\n";
    r += row(2, "0802", "ea", "\tnop");
    r += row(3, "", "", "\t!for i, 0, 1 {");
    r += row(4, "", "", "\tiny");
    r += "\n; ******** back\n";                        // the loop ends: still lib/macros.a
    r += row(5, "0803", "c8c8", "\t}");
    r += row(6, "", "", "\t+inner");
    r += "\n; ******** macro from lib/inner.a\n";
    r += row(2, "0805", "e8", "\tinx");
    r += "\n; ******** back\n";                        // the nested macro ends
    r += row(7, "0806", "ca", "\tdex");
    r += row(8, "", "", "\t!source \"lib/data.a\"");
    r += "\n; ******** Source: lib/data.a\n";
    r += row(1, "0807", "0102", "\t!byte 1, 2");
    r += "\n; ******** back\n";                        // the include ends, inside the macro
    r += row(9, "0809", "60", "\trts");
    r += "\n; ******** Source: main.a\n";
    r += row(4, "080a", "4c0008", "\tjmp $0800");
    r += "\n; ******** done\n";
    Loaded m;
    assert(load(m, r));
    assert(m.line(0x0800) == 2 && m.file(0x0801) == "main.a");
    assert(m.line(0x0802) == 2 && m.file(0x0802) == "lib/macros.a");
    assert(m.line(0x0803) == 5 && m.line(0x0804) == 5 && m.file(0x0804) == "lib/macros.a");
    assert(m.line(0x0805) == 2 && m.file(0x0805) == "lib/inner.a");
    assert(m.line(0x0806) == 7 && m.file(0x0806) == "lib/macros.a");
    assert(m.line(0x0807) == 1 && m.file(0x0808) == "lib/data.a");
    assert(m.line(0x0809) == 9 && m.file(0x0809) == "lib/macros.a");
    assert(m.line(0x080A) == 4 && m.line(0x080C) == 4 && m.file(0x080C) == "main.a");
    assert(m.c.sourceText.at("lib/macros.a").at(6) == "\t+inner");
}

// "Source:" returns to a file that is open, wherever it sits under macro
// bodies and other files, and opens one that is not: a file left by a
// return, by "back" or by "done" is opened afresh the next time it is named.
//
// A return is looked up in an index (where each file sits among the open
// inputs). The deep case checks that the index answers as a walk of the open
// inputs would, where the two could part: 4096 inputs open, a return to a
// file in the middle of the macro stack, a return to the file at its bottom,
// a file left and named again. It does not measure speed: a walk would also
// pass, in seconds, inside the test's time limit.
void testSourceReturns()
{
    std::string r = "\n; ******** Source: main.a\n";
    r += row(1, "0800", "ea", "\tnop");
    r += "\n; ******** Source: inc.a\n";
    r += row(1, "0801", "ea", "\tnop");
    r += "\n; ******** macro from lib.a\n";
    r += row(5, "0802", "ea", "\tnop");
    r += "\n; ******** Source: main.a\n";                 // back to main: inc.a and the macro left
    r += row(2, "0803", "ea", "\tnop");
    r += "\n; ******** Source: inc.a\n";                  // inc.a again: opened afresh
    r += row(2, "0804", "ea", "\tnop");
    r += "\n; ******** Source: main.a\n";
    r += row(3, "0805", "ea", "\tnop");
    r += "\n; ******** macro from lib.a\n";
    r += "\n; ******** Source: inc.a\n";                  // a file the macro includes
    r += row(3, "0806", "ea", "\tnop");
    r += "\n; ******** back\n";                           // inc.a ends, inside the macro
    r += row(6, "0807", "ea", "\tnop");
    r += "\n; ******** Source: inc.a\n";                  // left by "back": opened again
    r += row(4, "0808", "ea", "\tnop");
    r += "\n; ******** Source: main.a\n";
    r += row(4, "0809", "ea", "\tnop");
    r += "\n; ******** done\n";
    r += "\n; ******** Source: inc.a\n";                  // after "done": a fresh start
    r += row(5, "080a", "ea", "\tnop");
    Loaded m;
    assert(load(m, r));
    assert(m.file(0x0800) == "main.a" && m.line(0x0800) == 1);
    assert(m.file(0x0801) == "inc.a" && m.line(0x0801) == 1);
    assert(m.file(0x0802) == "lib.a" && m.line(0x0802) == 5);
    assert(m.file(0x0803) == "main.a" && m.line(0x0803) == 2);
    assert(m.file(0x0804) == "inc.a" && m.line(0x0804) == 2);
    assert(m.file(0x0805) == "main.a" && m.line(0x0805) == 3);
    assert(m.file(0x0806) == "inc.a" && m.line(0x0806) == 3);
    assert(m.file(0x0807) == "lib.a" && m.line(0x0807) == 6);
    assert(m.file(0x0808) == "inc.a" && m.line(0x0808) == 4);
    assert(m.file(0x0809) == "main.a" && m.line(0x0809) == 4);
    assert(m.file(0x080A) == "inc.a" && m.line(0x080A) == 5);

    // a.a, 2000 macro bodies, b.a, 2093 more: 4095 inputs open.
    std::string deep = "\n; ******** Source: a.a\n";
    for (int i = 0; i < 2000; ++i) deep += "; ******** macro from m.a\n";
    deep += "; ******** Source: b.a\n";
    for (int i = 0; i < 2093; ++i) deep += "; ******** macro from m.a\n";
    // A file that is not open, opened as the 4096th input and left by "back".
    for (int i = 0; i < 3; ++i) deep += "; ******** Source: z.a\n; ******** back\n";
    deep += "; ******** macro from m.a\n";                 // 4096 open: full
    deep += row(7, "0800", "ea", "\tnop");
    deep += "; ******** Source: b.a\n";                    // a return needs no room
    deep += row(2, "0801", "ea", "\tnop");
    deep += "; ******** back\n";                           // b.a ends inside body 2000
    deep += row(8, "0802", "ea", "\tnop");
    deep += "; ******** Source: a.a\n";                    // back to the bottom
    deep += row(3, "0803", "ea", "\tnop");
    deep += "; ******** Source: b.a\n";                    // left by "back": opened afresh
    deep += row(9, "0804", "ea", "\tnop");
    deep += "; ******** Source: a.a\n";                    // and left again by a return
    deep += row(4, "0805", "ea", "\tnop");
    Loaded d;
    assert(load(d, deep));
    assert(d.file(0x0800) == "m.a" && d.line(0x0800) == 7);
    assert(d.file(0x0801) == "b.a" && d.line(0x0801) == 2);
    assert(d.file(0x0802) == "m.a" && d.line(0x0802) == 8);
    assert(d.file(0x0803) == "a.a" && d.line(0x0803) == 3);
    assert(d.file(0x0804) == "b.a" && d.line(0x0804) == 9);
    assert(d.file(0x0805) == "a.a" && d.line(0x0805) == 4);
    // Full again, a file that is not open is refused: the z.a pairs above
    // were taken only because "back" closed each one.
    std::string full = deep;
    for (int i = 0; i < 4095; ++i) full += "; ******** macro from m.a\n";
    full += "; ******** Source: z.a\n";
    {
        acme::Conversion c;
        std::string error;
        assert(!acme::toSourceMap(full, c, error));
        assert(error.find("nested too deep") != std::string::npos);
    }
    // The nesting limit still holds: 4096 inputs open, and one more is refused.
    std::string tooDeep = "\n; ******** Source: a.a\n";
    for (int i = 0; i < 4096; ++i) tooDeep += "; ******** macro from a.a\n";
    tooDeep += row(1, "0800", "ea", "\tnop");
    acme::Conversion c;
    std::string error;
    assert(!acme::toSourceMap(tooDeep, c, error));
    assert(error.find("nested too deep") != std::string::npos);
}

// !pseudopc in more shapes: around an included file, nested, on one line,
// a brace in a character literal.
void testPseudoPcShapes()
{
    std::string r = "\n; ******** Source: reloc.a\n";
    r += row(1, "", "", "\t*= $1000");
    r += row(2, "", "", "\t!pseudopc $D000 {");
    r += "\n; ******** Source: part.a\n";
    r += row(1, "1000", "a97b", "\tlda #'{'");
    r += row(2, "", "", "\t!pseudopc $E000 {");
    r += row(3, "1002", "ea", "\tnop");
    r += row(4, "", "", "\t}");
    r += row(5, "1003", "60", "\trts");
    r += "\n; ******** Source: reloc.a\n";
    r += row(4, "", "", "\t}");
    r += row(5, "1004", "ea", "\tnop");
    r += row(6, "1005", "ea", "\t!pseudopc $C000 { nop }");
    r += row(7, "1006", "ea", "\tnop");
    Loaded m;
    assert(load(m, r));
    assert(m.line(0xD000) == 1 && m.line(0xD001) == 1 && m.file(0xD000) == "part.a");
    assert(m.line(0xE000) == 3 && m.line(0xD002) == 0);
    assert(m.line(0xD003) == 5);                     // back in the outer block
    assert(m.line(0x1004) == 5 && m.file(0x1004) == "reloc.a");
    assert(m.line(0xC000) == 6 && m.line(0x1005) == 0);
    assert(m.line(0x1006) == 7);
    assert(m.c.unresolved == 0 && m.c.skipped == 0);

    // ACME 0.97: !word * records the runtime PC in the report's bytes.
    r = "; ******** Source: pc.a\n";
    r += row(1, "", "", "*=$1000");
    r += row(2, "1000", "0080", "!pseudopc 0b1000000000000000 { !word * }");
    r += row(3, "1002", "0090", "!if 1 {!pseudopc $9000 { !word * }}");
    r += row(4, "", "", "!pseudopc $a000 {");
    r += row(5, "1004", "00a0", " !word *");
    r += row(6, "1006", "0610", "}:!word *");
    r += row(7, "", "", "here+2 = $4567");
    r += row(8, "1008", "6745", "!pseudopc here { !word * }");
    assert(load(m, r));
    assert(m.line(0x8000) == 2 && m.line(0x9000) == 3 && !m.line(0x1002));
    assert(m.line(0xA000) == 5 && m.line(0x1006) == 6 && !m.line(0xA002));
    assert(m.line(0x4567) == 8 && !m.c.unresolved);
    const auto plain = m.c.text;
    r.insert(0, "\xEF\xBB\xBF");
    assert(acme::looksLikeReport(r) && load(m, r) && m.c.text == plain);

    // [B] ACME docs/QuickRef.txt: `<` and `>` apply after the sum, so
    // `>buf+1` is `>(buf+1)`, $12, and not $12 + 1.
    r = "\n; ******** Source: prio.a\n";
    r += row(1, "", "", "\tbuf = $1234");
    r += row(2, "", "", "\t*= $1000");
    r += row(3, "", "", "\t!pseudopc $3000+(>buf+1) {");
    r += row(4, "1000", "ea", "\tnop");
    r += row(5, "", "", "\t}");
    Loaded prio;
    assert(load(prio, r));
    assert(prio.line(0x3012) == 4 && prio.line(0x3013) == 0);

    // The report lists the line a false `!if` skipped. The label file has the
    // value ACME used; without it the name has two, and the block no address.
    r = "\n; ******** Source: cond.a\n";
    r += row(1, "", "", "\tDEBUG = 1");
    r += row(2, "", "", "\t!if DEBUG {");
    r += row(3, "", "", "\tBASE = $2000");
    r += row(4, "", "", "\t} else {");
    r += row(5, "", "", "\tBASE = $3000");
    r += row(6, "", "", "\t}");
    r += row(7, "", "", "\t*= $1000");
    r += row(8, "", "", "\t!pseudopc BASE {");
    r += row(9, "1000", "ea", "\tnop");
    r += row(10, "", "", "\t}");
    r += row(11, "1001", "60", "\trts");
    Loaded cond, blind;
    assert(load(cond, r, {}, [](std::string_view name, long long& v) {
        v = 0x2000; return name == "BASE"; }));
    assert(cond.line(0x2000) == 9 && cond.line(0x3000) == 0 && cond.c.unresolved == 0);
    assert(load(blind, r));
    assert(blind.line(0x2000) == 0 && blind.line(0x3000) == 0 && blind.line(0x1001) == 11 && blind.c.unresolved == 1);

    // Thousands of plain blocks around a !pseudopc, a plain block inside it:
    // the rows follow the innermost !pseudopc, and leave it at its brace.
    r = "\n; ******** Source: deep.a\n";
    r += row(1, "", "", "\t*= $1000");
    std::string braces = "     2" + std::string(26, ' ') + "\t";
    for (int i = 0; i < 4000; ++i) braces += "{ ";
    r += braces + "\n";
    r += row(3, "", "", "\t!pseudopc $9000 {");
    r += row(4, "1000", "ea", "\tnop");
    r += row(5, "", "", "\t{ }");
    r += row(6, "1001", "ea", "\tnop");
    r += row(7, "", "", "\t}");
    r += row(8, "1002", "ea", "\tnop");
    Loaded deep;
    assert(load(deep, r));
    assert(deep.line(0x9000) == 4 && deep.line(0x9001) == 6 && deep.line(0x1000) == 0);
    assert(deep.line(0x1002) == 8 && deep.line(0x9002) == 0);
    assert(deep.c.unresolved == 0 && deep.c.skipped == 0);
}

void testEdges()
{
    // An address past $FFFF (65816 code) is skipped, not wrapped.
    std::string r = "\n; ******** Source: a.a\n";
    r += row(1, "10000", "ea", "\tnop");
    r += row(2, "0800", "ea", "\tnop");
    Loaded m;
    assert(load(m, r));
    assert(m.c.skipped == 1 && m.c.entries == 1 && m.line(0x0000) == 0 && m.line(0x0800) == 2);

    // The last 32-bit address: skipped, and the loop over its bytes ends.
    // The trap is a 32-bit `unsigned long` counter (MSVC, wasm32), which wraps
    // and never ends it.
    r = "\n; ******** Source: a.a\n";
    r += row(1, "ffffffff", "ea", "\tnop");
    r += row(2, "fffffff8", "0102030405060708...", "\t!fill 12, 1");
    r += row(3, "0800", "ea", "\tnop");
    assert(load(m, r));
    assert(m.c.skipped == 2 && m.c.entries == 1 && m.line(0x0800) == 3);

    // !pseudopc arithmetic that would overflow is refused before it is
    // computed (signed overflow is undefined behaviour); in range, it maps.
    for (const char* expr : {"$ffffffffff * $ffffffffff", "$ffffffffff << 40", "$8000000000 * $10000000"}) {
        r = "\n; ******** Source: a.a\n";
        r += row(1, "", "", "\t*= $1000");
        r += row(2, "", "", (std::string("\t!pseudopc ") + expr + " {").c_str());
        r += row(3, "1000", "ea", "\tnop");
        r += row(4, "", "", "\t}");
        r += row(5, "1001", "ea", "\tnop");
        assert(load(m, r));
        assert(m.c.unresolved == 1 && m.line(0x1001) == 5 && m.line(0x1000) == 0);
    }
    r = "\n; ******** Source: a.a\n";
    r += row(1, "", "", "\t*= $1000");
    r += row(2, "", "", "\t!pseudopc $10 * $100 + (1 << 4) {");
    r += row(3, "1000", "ea", "\tnop");
    r += row(4, "", "", "\t}");
    assert(load(m, r));
    assert(m.c.unresolved == 0 && m.line(0x1010) == 3);

    // Two rows on one address (overlays): the first keeps it.
    r = "\n; ******** Source: a.a\n";
    r += row(1, "", "", "\t*= $0800");
    r += row(2, "0800", "ea", "\tnop");
    r += row(3, "", "", "\t*= $0800");
    r += row(4, "0800", "60", "\trts");
    assert(load(m, r));
    assert(m.line(0x0800) == 2 && m.c.skipped == 1);

    // CR LF line ends, and a no-byte row whose trailing blanks were trimmed.
    r = "\r\n; ******** Source: a.a\r\n     1\r\n     2  0800 ea                 \tnop\r\n";
    assert(load(m, r) && m.line(0x0800) == 2);

    // !skip between a "..." row and the next: the run-on stops at nine bytes.
    r = "\n; ******** Source: a.a\n";
    r += row(1, "0800", "0102030405060708...", "\t!fill 12, 1");
    r += row(2, "", "", "\t!skip 4");
    r += row(3, "0810", "ea", "\tnop");
    assert(load(m, r));
    assert(m.line(0x0808) == 1 && m.line(0x0809) == 0 && m.line(0x0810) == 3);

    // ACME 0.97 Zem: a leading origin sets the start, a trailing skip
    // separates this row from the next. Check actual debugger lookups.
    r = "; ******** Source: demo.a\n";
    r += row(1, "2000", "0000000000000000...", "!fill 9,0 : !skip 7");
    r += row(2, "2010", "ea", "nop");
    r += row(3, "2100", "0000000000000000...", "*=$2100 : !fill 16,0");
    r += row(4, "2110", "ea", "nop");
    assert(load(m, r));
    assert(m.line(0x2008) == 1 && m.line(0x2009) == 0 && m.line(0x200F) == 0);
    assert(m.line(0x210F) == 3 && m.line(0x2110) == 4);

    // Sniffing: the report's banner, not a cc65 .dbg nor a .p2map.
    assert(acme::looksLikeReport(kAcme097));
    assert(acme::looksLikeReport("; ******** Source: x.a\n"));
    assert(!acme::looksLikeReport("version\tmajor=2,minor=0\n"));
    assert(!acme::looksLikeReport("# map\n$0800-$0801 \"main.a\" 9\n"));
    assert(!acme::looksLikeReport("; ******** macro from x.a\n"));
    assert(!acme::looksLikeReport(""));
}

void testRefusals()
{
    acme::Conversion c;
    std::string error;
    const std::string head = "\n; ******** Source: a.a\n";
    for (const std::string& bad : {
             std::string(),                                          // empty: no rows
             head + row(1, "", "", "\t*= $0800"),                    // no code
             row(1, "0800", "ea", "\tnop"),                          // a row before any banner
             head + "    12  08\n",                                  // cut inside the address
             head + "    12  0800\n",                                // address, no bytes
             head + "    12  0800 a9b                text\n",        // half a byte
             head + "    12  0800 a9...              text\n",        // "..." after one pair
             head + "    12  0800 zz                 text\n",        // not hex
             head + "    12  0800 0102030405060708090a\n",            // nine pairs, no "..."
             head + "    1x  0800 ea                 nop\n",         // line number
             head + " 1000001  0800 ea                 nop\n",       // line number too large
             head + "    12 0800 ea                 nop\n",          // one separator blank
             head + "    12      x                  nop\n",          // junk in the blank fields
             head + "hello\n",                                       // not a row
             std::string("\n; ******** Sour\n") + row(1, "0800", "ea", "\tnop"),  // unknown banner
             head + "\n; ******** back\n" + row(1, "0800", "ea", "\tnop"),         // back outside a macro
             std::string("\n; ******** Source: \n") + row(1, "0800", "ea", "\tnop"), // no file name
             head + row(1, "0800", "ea", "\tnop") + "\n; ******** done\n" +
                 row(2, "0801", "ea", "\tnop")}) {                  // a row after "done"
        assert(!acme::toSourceMap(bad, c, error));
        assert(!error.empty());
    }
    // A refusal names the line.
    assert(!acme::toSourceMap(head + "    12  08\n", c, error));
    assert(error.find("line 3") != std::string::npos);
    // Too big.
    assert(!acme::toSourceMap(std::string(acme::kMaxReportBytes + 1, ' '), c, error));

    // Every truncation of the real report either converts or is refused
    // with a message — never a read past the end.
    const std::string real = kAcme097;
    for (std::size_t n = 0; n <= real.size(); ++n) {
        const bool ok = acme::toSourceMap(std::string_view(real).substr(0, n), c, error);
        assert(ok || !error.empty());
        if (ok) {
            pom2::DebuggerSourceMap map;
            assert(map.load(c.text, error));
        }
    }
    // A run-on cannot be stretched past its budget by a hostile report:
    // "..." rows alternating with far-away addresses still convert quickly.
    std::string hostile = head;
    for (int i = 0; i < 2000; ++i) {
        hostile += row(i + 1, "0000", "0102030405060708...", "x");
        hostile += row(i + 1, "fff0", "ea", "y");
    }
    assert(acme::toSourceMap(hostile, c, error));
    // A row of `* * * …` ending in a long run of blanks: trimming the rest of
    // the line at every `*` costs the square of the line's length, hours for
    // this report. The test's time limit is what catches it.
    std::string stars = head + "     1" + std::string(26, ' ');
    for (int i = 0; i < 200000; ++i) stars += "* ";
    stars += std::string(1000000, ' ') + "\n" + row(2, "0800", "ea", "\tnop");
    assert(acme::toSourceMap(stars, c, error) && c.entries == 1);
}

// ACME's `-l` symbol list, loaded in Symbols before the report: it also
// holds constants that are no address (a negative one as $fffffffe, one above
// 16 bits, a float). They are skipped and counted, and the labels around them
// load: one such line must not refuse the whole file.
void testLabelFileConstants()
{
    pom2::DebuggerSymbols symbols;
    std::string error;
    assert(symbols.load("main\t= $c00\t; unused\nNEG = $fffffffe\nBIG = $12345\n"
                        "PI = 3.5\nloop = $c10\n", error));
    assert(symbols.size() == 2 && symbols.skippedConstants() == 3);
    pom2::DebugAddress a;
    assert(symbols.resolveLocation("loop", a) && a.addr == 0x0C10);
    assert(symbols.resolveLocation("main", a) && a.addr == 0x0C00);
    // A conflict is still an error, in the assignment form too.
    assert(!symbols.load("A = $0800\nA = $0801\n", error));
}

void testDebuggerTextImports()
{
    pom2::DebuggerSymbols symbols;
    pom2::DebuggerSourceMap map;
    std::string error;
    const bool symbolBom = symbols.load("\xEF\xBB\xBF" "0800 start\r\n", error);
    const bool sourceBom = map.load("\xEF\xBB\xBF" "# source map\r\n0800 source.s 10\r\n", error);
    assert(symbols.load("0800 start\n", error));
    const bool badBank = !symbols.load("start = aux128:$0800\n", error) && symbols.size() == 1;
    const bool badName = !symbols.load("bad!name = $10000\n", error) && symbols.size() == 1;

    assert(symbols.load("$0800 = $1800\nmain:$0800 = $2800\n0x0800 = $3800\n", error));
    pom2::DebugAddress address;
    const bool numeric = symbols.resolveLocation("$0800", address) && address.addr == 0x0800 &&
        symbols.resolveLocation("main:$0800", address) && address.addr == 0x0800 &&
        address.bank.kind == B::Main && symbols.resolveLocation("0x0800", address) && address.addr == 0x0800;

    std::string full;
    for (unsigned i = 0; i < 65536; ++i) full += "0800 name" + std::to_string(i) + '\n';
    full += "0800 name0\n";
    const bool duplicate = symbols.load(full, error) && symbols.size() == 65536 &&
                           symbols.label(0x0800) == "name0";

    assert(map.load("0800 source.s 10\n", error));
    const std::string nulPath = std::string("0800 \"source.s") + '\0' + "other.s\" 11\n";
    const bool decimal = !map.load("0800 source.s -4294967295\n", error) && map.size() == 1;
    const bool nul = !map.load(nulPath, error) && map.size() == 1;
    const bool delimiter = !map.load("0800 \"source.s\"11\n", error) && map.size() == 1;
    if (!symbolBom || !sourceBom) std::fprintf(stderr, "FAIL: UTF-8 BOM prevents debugger text import\n");
    if (!badBank || !badName) std::fprintf(stderr, "FAIL: malformed assignment silently skipped\n");
    if (!numeric) std::fprintf(stderr, "FAIL: a label shadows an explicit hexadecimal address\n");
    if (!duplicate) std::fprintf(stderr, "FAIL: a duplicate label counts against the unique-name limit\n");
    if (!decimal) std::fprintf(stderr, "FAIL: a negative source line wraps to a positive line\n");
    if (!nul) std::fprintf(stderr, "FAIL: a source path containing a NUL was accepted\n");
    if (!delimiter) std::fprintf(stderr, "FAIL: a quoted source path lost its field boundary\n");
    assert(symbolBom && sourceBom && badBank && badName && numeric && duplicate && decimal && nul && delimiter);
    assert(map.lookup({0x0800, {}})->line == 10);
}

void testImportedAssemblyLabels()
{
    pom2::DebuggerSymbols symbols;
    std::string error;
    uint16_t address = 0;
    assert(symbols.load("first=$1234\nBEEF Equ $1234\nFEED = aux1:0X2345\nal=$3456", error));
    assert(symbols.resolveName("first", address) && address == 0x1234);
    assert(symbols.resolveName("BEEF", address) && address == 0x1234);
    assert(symbols.resolveName("FEED", address) && address == 0x2345);
    assert(symbols.resolveName("al", address) && address == 0x3456);
    assert(!symbols.resolveName("CAFE", address));
    assert(!symbols.load("broken==$1234", error));
    assert(symbols.label(0x1234) == "first");
}

void testAssignmentsAndLocale()
{
    const std::string head = "\n; ******** Source: symbols.a\n";
    std::string report = head;
    report += row(1, "", "", "\t!set Where = $9000");
    report += row(2, "", "", "\t!set Where = UNRESOLVED");
    report += row(3, "", "", "\t!pseudopc Where {");
    report += row(4, "2000", "ea", "\tnop");
    report += row(5, "", "", "\t}");
    report += row(6, "", "", "\t!set\tWhere = $A000");
    report += row(7, "", "", "\t!pseudopc Where {");
    report += row(8, "2001", "ea", "\tnop");
    report += row(9, "", "", "\t}");
    Loaded m;
    const auto finalSymbols = [](std::string_view name, long long& value) {
        if (name != "Where") return false;
        value = 0xA000;
        return true;
    };
    const bool assignment = load(m, report, {}, finalSymbols) && m.c.unresolved == 1 &&
                            m.line(0x9000) == 0 && m.line(0xA000) == 8;

    struct GroupedDigits : std::numpunct<char> {
        char do_thousands_sep() const override { return '_'; }
        std::string do_grouping() const override { return "\3"; }
    };
    const auto localizedReport = head + row(1234, "1234", "ea", "\tnop");
    const auto previous = std::locale::global(std::locale(std::locale::classic(), new GroupedDigits));
    const bool numeric = load(m, localizedReport) && m.line(0x1234) == 1234;
    std::locale::global(previous);
    if (!assignment) std::fprintf(stderr, "FAIL: an unresolved assignment kept a stale address\n");
    if (!numeric) std::fprintf(stderr, "FAIL: locale affected the generated source map\n");
    assert(assignment && numeric);
}

} // namespace

int main()
{
    testLabelFileConstants();
    testDebuggerTextImports();
    testImportedAssemblyLabels();
    testAssignmentsAndLocale();
    testRealAcme097();
    testTrunkMacroBanners();
    testSourceReturns();
    testPseudoPcShapes();
    testEdges();
    testRefusals();
    std::printf("acme_report: OK\n");
    return 0;
}

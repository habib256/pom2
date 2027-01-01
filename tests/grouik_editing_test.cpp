// SPDX-License-Identifier: GPL-3.0-or-later
// Editing a demo while stopped, and preparing its HGR pages.
#include "Assembler6502.h"
#include "DisasmListing.h"
#include "Disassembler6502.h"
#include "hgrpaint/HgrPaintModel.h"
#include "memoryviewer/MemoryViewerPolicy.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <map>

namespace {
using namespace pom2;
using namespace hgrpaint;
using C = HgrColor;
using B = DebugBank;
using Page = std::array<uint8_t, kHiresSize>;
using Ram = std::array<uint8_t, 65536>;
using std::to_string;
int cases = 0, failed = 0;

void check(bool ok, const std::string& name)
{
    std::printf("%03d %s %s\n", ++cases, ok ? "PASS" : "FAIL", name.c_str());
    if (!ok) ++failed;
}

void paint()
{
    // Mirror whole colour pairs. Reflecting twice restores every dot.
    for (int w : {4, 8, 14, 28})
        for (auto hue : {C::Blue, C::Orange, C::Green, C::Violet}) {
            Page page{};
            const int start = 6;
            for (int x = start; x < start + w; ++x)
                if (snapColumn(x, hue) == x) plotPage(page.data(), x, 191, hue);
            PaintClip clip;
            clip.w = w;
            clip.h = 1;
            readHgrClip(page.data(), start, 191, clip);
            const auto before = clip.px;
            flipClipH(clip);
            const bool full = clip.px == before;
            flipClipH(clip);
            check(full && clip.px == before, "mirror solid hue " + to_string(int(hue)) + " width " + to_string(w));
        }
    for (int dest : {-3, 0, 1, 6, 7, 272})
        for (int y : {0, 191}) {
            Page source{}, target{};
            for (int x = 0; x < 280; ++x)
                plotPage((x & 1) ? target.data() : source.data(), x, y, (x & 1) ? C::Orange : C::Blue);
            PaintClip clip;
            clip.w = 15; clip.h = 1;
            readHgrClip(source.data(), 0, y, clip);
            auto before = target;
            std::map<int, uint8_t> undo;
            bool ok = true;
            placeHgrClip(target.data(), clip, dest, y, [&](int off, uint8_t old) {
                if (!undo.emplace(off, old).second || old != before[off]) ok = false;
            });
            for (int x = 0; x < 280; ++x) {
                const bool lit = x >= dest && x < dest + 15 ? (x - dest) % 2 == 0 : x % 2 == 1;
                if (pixelOn(target.data(), x, y) != lit) ok = false;
            }
            for (auto [off, old] : undo) target[off] = old;
            check(ok && target == before, "opaque paste and undo at " + to_string(dest) + "," + to_string(y));
        }
    for (int start : {0, 1, 6, 7, 13, 271})
        for (auto ink : {C::White, C::Blue}) {
            Page page;
            page.fill(0xFF);
            for (int x = start; x < start + 9; ++x) plotPage(page.data(), x, 63, C::Black);
            bool rendered = false;
            const int n = fillRegion(page.data(), start, 63, ink, [&](auto, auto) { rendered = true; });
            bool ok = n == 9 && !rendered;
            for (int x = 0; x < 280; ++x) {
                const bool lit = x < start || x >= start + 9 || ink == C::White || !(x & 1);
                if (pixelOn(page.data(), x, 63) != lit) ok = false;
            }
            check(ok, "fill enclosed gap at " + to_string(start) + " ink " + to_string(int(ink)));
        }
}

void listing()
{
    Ram mem;
    const DisasmView view{mem.data(), Cpu6502Set::Ncr65C02, nullptr};
    std::vector<DisasmLine> lines;
    for (uint16_t at : {0x0BFF, 0x1FFF, 0xDFFF})
        for (const char* instruction : {"STA $59", "STA $60"}) {
            mem.fill(0xEA);
            mem[at] = 0x85;
            mem[at + 1] = 0x58;
            DisasmWalk walk;
            walk.anchorAt(view, at + 1);
            walk.layout(view, 8, 18, lines);
            std::vector<uint8_t> bytes;
            std::string error;
            const bool assembled = assemble6502(instruction, at, view.set, bytes, error);
            std::copy(bytes.begin(), bytes.end(), mem.begin() + at);
            walk.disassembleAt(view, at);
            walk.scroll(view, 21);
            walk.scroll(view, -21);
            walk.layout(view, 8, 18, lines);
            int length = 0;
            check(assembled && lines[8].addr == at && !lines[8].data && lines[8].length == 2 &&
                  lines[9].addr == at + 2 && disassemble6502(mem.data(), at, length, view.set) == instruction,
                  "reassemble " + std::string(instruction) + " at " + to_string(at));
        }

    // An arrow or wheel event can arrive before the first redraw after a
    // write or bank change. Compare against the new instruction boundaries.
    for (uint16_t at : {0x0BFF, 0x1FFF, 0xFFFF})
        for (auto op : {0x85, 0x8D})
            for (bool shrink : {false, true})
                for (bool arrow : {false, true}) {
                    mem.fill(0xEA);
                    mem[at] = shrink ? op : 0xEA;
                    DisasmWalk walk;
                    walk.anchorAt(view, at);
                    walk.layout(view, 3, 12, lines);
                    mem[at] = shrink ? 0xEA : op;
                    const int len = shrink ? 1 : op == 0x85 ? 2 : 3;
                    if (!arrow) walk.scroll(view, 2);
                    const auto next = arrow ? walk.neighbour(view, at, 1) : walk.anchor();
                    check(next == uint16_t(at + len + (arrow ? 0 : 1)),
                          std::string(arrow ? "arrow" : "wheel") + (shrink ? " shrink " : " grow ") +
                          to_string(op) + " at " + to_string(at));
                }
}

void operands()
{
    Ram mem{};
    mem[0xFF] = 0xFE;
    mem[0] = 0xFF;
    mem[0x100] = 0x40;
    mem[0x20FF] = 0x34;
    mem[0x2000] = 0x12;
    mem[0x2100] = 0x56;
    struct Example { int op, lo, hi, expected; };
    for (const Example e : {Example{0x95,0xFF,0,2}, {0x96,0xFE,0,3}, {0x9D,0xFF,0xFF,2},
                            {0x99,0xFE,0xFF,3}, {0x91,0xFF,0,3}, {0x81,0xFC,0,0xFFFE},
                            {0x92,0xFF,0,0xFFFE}, {0x6C,0xFF,0x20,0x5634},
                            {0x7C,0xFC,0x20,0x5634}, {0xA9,0xFF,0,-1},
                            {0x85,0x59,0,0x59}, {0x8D,0,0x20,0x2000}}) {
        mem[0xBFF] = e.op;
        mem[0xC00] = e.lo;
        mem[0xC01] = e.hi;
        uint16_t target = 0;
        const int got = effectiveOperand(mem.data(), 0xBFF, Cpu6502Set::Ncr65C02, 3, 5, target) ? target : -1;
        check(got == e.expected, "effective address opcode " + to_string(e.op));
    }
    const auto note = [](uint16_t a, B from, B to) { return writeCellNote(a, from, 0x12, to, 0xAB); };
    check(note(0x200,{B::Main},{B::Aux}) == "aux0:0200:AB", "RAMWRT only");
    check(note(0x400,{B::Aux},{B::Main}) == "main:0400:AB", "text RAMRD only");
    check(note(0x2000,{B::Aux,127},{B::Aux,127}) == "2000:AB", "same HGR cell");
    check(note(0xFF,{B::Main},{B::Aux,1}) == "aux1:00FF:AB", "ALTZP write");
    check(note(0xD000,{B::Rom},{B::Language,0,2}) == "lc2:D000:AB", "ROM over LC2");
    check(note(0xDFFF,{B::Rom},{B::Ignored}) == "DFFF:12 no write", "protected LC");
    check(note(0xE000,{B::Language,0,1},{B::Language,0,2}) == "E000:AB", "shared LC");
    check(note(0x4000,{B::Main},{B::AuxA15}) == "aux0lc1:D000:AB", "inverted A15");
}

void laptop()
{
    for (int width : {4,8,16,32,64})
        for (int dir : {-1,1}) {
            const uint16_t top = dir > 0 ? uint16_t(-width) : 0;
            check(memview::stepRows(top, dir * memview::pageRows(1), width) == uint16_t(top + dir * width) &&
                  memview::pageRows(8) == 7, "one-row hex page " + to_string(dir * width));
        }
}
} // namespace

int main()
{
    paint();
    listing();
    operands();
    laptop();
    std::printf("%d cases, %d failed\n", cases, failed);
    return failed || cases != 100;
}

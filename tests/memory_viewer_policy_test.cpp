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

// Pins MemoryViewerPolicy.h — the Memory Viewer's decisions with no ImGui in
// them (Grouik's requests of 2026-11-30: several viewers, a code view, the
// wheel by lines).

#include "memoryviewer/MemoryViewerPolicy.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace mv = pom2::memview;
using pom2::DebugBank;

namespace {

int g_failures = 0;

void check(bool ok, const char* what)
{
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++g_failures; }
}

void testRows()
{
    check(mv::alignRow(0x1234, 16) == 0x1230, "a row starts on its width");
    check(mv::alignRow(0x1234, 32) == 0x1220, "32-byte rows");
    check(mv::sanitizeRowWidth(24) == 16 && mv::sanitizeRowWidth(64) == 64, "widths are powers of two");
    check(mv::stepRows(0x0300, 3, 16) == 0x0330, "three lines down");
    check(mv::stepRows(0xFFF0, 1, 16) == 0x0000, "down past $FFFF wraps to $0000");
    check(mv::stepRows(0x0000, -1, 16) == 0xFFF0, "up past $0000 wraps to the last row");
    check(mv::stepRows(0x0010, -2, 8) == 0x0000, "8-byte rows");
    // Fit: address column 10, text on.
    check(mv::rowChars(16, 10, true) == 10 + 2 + 48 + 1 + 1 + 16, "a 16-byte row's width");
    check(mv::rowChars(8, 10, false) == 10 + 2 + 24, "8 bytes, no text, no group gap");
    check(mv::fitBytesPerRow(mv::rowChars(32, 10, true), 10, true) == 32, "exactly 32 fits");
    check(mv::fitBytesPerRow(mv::rowChars(32, 10, true) - 1, 10, true) == 16, "one short: 16");
    check(mv::fitBytesPerRow(5, 10, true) == mv::kFitMin, "nothing fits: the smallest");
    // Keep a byte visible without re-centring.
    check(mv::keepVisible(0x1000, 10, 16, 0x1050) == 0x1000, "on screen: no move");
    check(mv::keepVisible(0x1000, 10, 16, 0x10A0) == 0x1010, "one row below: one row down");
    check(mv::keepVisible(0x1000, 10, 16, 0x0FF5) == 0x0FF0, "one row above: it becomes the top");
    check(mv::keepVisible(0x0000, 4, 16, 0xFFF8) == 0xFFF0, "above across the wrap");
    // The wheel: three rows a notch, fractions carried.
    float acc = 0.0f;
    check(mv::wheelSteps(acc, -1.0f) == 3, "a notch toward the user: three rows down");
    check(mv::wheelSteps(acc, 1.0f) == -3, "a notch away: three up");
    acc = 0.0f;
    check(mv::wheelSteps(acc, -0.2f) == 0 && mv::wheelSteps(acc, -0.2f) == 1,
          "a trackpad's fractions add up");
}

void testSelectionAndHistory()
{
    mv::Selection s{true, 0x2010, 0x2000};
    check(s.first() == 0x2000 && s.last() == 0x2010 && s.length() == 17, "a drag upward");
    check(s.contains(0x2008) && !s.contains(0x2011), "contains");
    check(mv::selectionText(s) == "start $2000  end $2010  length $0011 (17)", "the status line");
    mv::Selection all{true, 0x0000, 0xFFFF};
    check(all.length() == 0x10000 &&
          mv::selectionText(all) == "start $0000  end $FFFF  length $10000 (65536)", "the whole space");
    check(mv::Selection{}.length() == 0 && mv::selectionText(mv::Selection{}).empty(), "nothing selected");

    const std::vector<uint8_t> mem = [] {
        std::vector<uint8_t> m(0x10000, 0);
        m[0x0006] = 0x00; m[0x0007] = 0x60;      // ($06) = $6000
        m[0x00FF] = 0x34; m[0x0000] = 0x12;      // ($FF) wraps in the zero page
        m[0xFFFF] = 0x78;
        return m;
    }();
    check(mv::wordAt(mem.data(), 0x0006) == 0x6000, "a little-endian word");
    check(mv::wordAt(mem.data(), 0xFFFF) == 0x1278, "a word across $FFFF takes its high byte at $0000");
    uint16_t t = 0;
    check(mv::followTarget(mv::Follow::Pc, 0xC600, 0xFD, 0, mem.data(), t) && t == 0xC600, "follow PC");
    check(mv::followTarget(mv::Follow::Sp, 0, 0xFD, 0, mem.data(), t) && t == 0x01FD, "follow SP");
    check(mv::followTarget(mv::Follow::ZpPointer, 0, 0, 0x06, mem.data(), t) && t == 0x6000, "follow ($06)");
    check(mv::followTarget(mv::Follow::ZpPointer, 0, 0, 0xFF, mem.data(), t) && t == 0x1234,
          "($FF) takes its high byte from $00, as the 6502 does");
    check(!mv::followTarget(mv::Follow::None, 0, 0, 0, mem.data(), t), "no follow");

    mv::History h;
    pom2::DebugAddress to;
    const pom2::DebugAddress cpu{0x2000, {}}, main{0x2000, {DebugBank::Main}}, aux{0x2000, {DebugBank::Aux, 3}};
    check(!h.back(cpu, to), "nothing to go back to");
    h.visit(cpu);
    h.visit(main);
    check(h.back(aux, to) && to == main, "back to main RAM at the same address");
    check(h.back(main, to) && to == cpu, "back to the CPU view");
    check(h.forward(cpu, to) && to == main, "forward restores the bank");
    h.visit(main);
    check(!h.canForward(), "a new visit drops the forward stack");
    for (int i = 0; i < 100; ++i) h.visit({static_cast<uint16_t>(i), {}});
    int depth = 0;
    while (h.back(cpu, to)) ++depth;
    check(depth == static_cast<int>(mv::History::kMax), "the history is capped");
}

void testFind()
{
    std::vector<uint8_t> bytes(0x10000), known(0x10000, 1);
    bytes[0x0800] = 'A'; bytes[0x0801] = 'B';
    bytes[0x0900] = 'A' | 0x80; bytes[0x0901] = 'B' | 0x80;
    bytes[0xC000] = 'A'; bytes[0xC001] = 'B';
    const std::vector<uint8_t> needle{'A', 'B'};
    uint16_t at = 0;
    check(mv::findBytes(bytes.data(), nullptr, {}, needle, false, 0x0800, false, at) && at == 0x0800,
          "first search includes its start");
    check(mv::findBytes(bytes.data(), nullptr, {}, needle, true, 0x0801, false, at) && at == 0x0900,
          "Apple text matches the high-bit form");
    check(mv::findBytes(bytes.data(), nullptr, {}, needle, true, 0x07FF, true, at) && at == 0x0900,
          "reverse search wraps and skips I/O");
    known[0x0801] = 0;
    check(!mv::findBytes(bytes.data(), known.data(), {DebugBank::Main}, needle, false, 0, false, at),
          "a range with an unavailable byte is not a match");
    bytes[0xFFFF] = 'X'; bytes[0] = 'Y';
    check(!mv::findBytes(bytes.data(), nullptr, {}, {'X', 'Y'}, false, 0xFFFF, false, at),
          "a contiguous match cannot cross the end of memory");
}

void testSources()
{
    const DebugBank cpu{}, main{DebugBank::Main}, aux3{DebugBank::Aux, 3},
                    lc2{DebugBank::Language, 0, 2}, auxlc1{DebugBank::AuxLanguage, 1, 1},
                    rom{DebugBank::Rom, 0}, slot6{DebugBank::Slot, 6};
    check(mv::validSource(cpu) && mv::validSource(aux3) && mv::validSource(lc2) && mv::validSource(slot6),
          "the offered sources are valid");
    check(!mv::validSource(DebugBank{DebugBank::Language, 0, 0}), "lc0 is not a source (no $D000 bank)");
    check(!mv::validSource(DebugBank{DebugBank::Slot, 0}) && !mv::validSource(DebugBank{DebugBank::Io}),
          "no slot 0, no I/O source");
    check(mv::sourceCovers(main, 0xBFFF) && !mv::sourceCovers(main, 0xC000), "main: $0000-$BFFF");
    check(mv::sourceCovers(lc2, 0xD000) && !mv::sourceCovers(lc2, 0xCFFF), "LC: $D000-$FFFF");
    check(mv::sourceCovers(rom, 0xC100) && !mv::sourceCovers(rom, 0xC0FF), "ROM: from $C100");
    check(mv::sourceCovers(slot6, 0xC600) && mv::sourceCovers(slot6, 0xC800) &&
          !mv::sourceCovers(slot6, 0xC500) && !mv::sourceCovers(slot6, 0xCFFF), "slot 6: its page and $C800");
    check(mv::sourceBankAt(lc2, 0xD123).segment == 2 && mv::sourceBankAt(lc2, 0xE000).segment == 0,
          "the address column says lc2 at $D000, lc0 at $E000");
    check(mv::sourceBankAt(auxlc1, 0xF000).text() == "aux1lc0", "aux language card");
    check(mv::languageCardCell(DebugBank{DebugBank::Language, 0, 1}, 0xD123) == 0xC123 &&
          mv::languageCardCell(lc2, 0xD123) == 0xD123 && mv::languageCardCell(lc2, 0xE456) == 0xE456,
          "bank 1 lives at $C000 of Memory's physical layout");
    check(mv::sourceLabel(cpu) == "CPU view" && mv::sourceLabel(aux3) == "aux bank 3" &&
          mv::sourceLabel(auxlc1) == "LC bank 1 (aux 1)" && mv::sourceLabel(slot6) == "slot 6 ROM", "labels");
    check(mv::editable(cpu, 0x0300) && mv::editable(cpu, 0xD000), "RAM and the LC in the CPU view");
    check(!mv::editable(cpu, 0xC030) && !mv::editable(cpu, 0xC600), "never the I/O page or slot space");
    check(!mv::editable(main, 0x0300), "a physical bank is read-only here");
}

// The toolbar's CPU / Main / Aux / LC1 / LC2 and its ALTZP box.
void testQuickBanks()
{
    using Q = mv::QuickBank;
    const DebugBank cpu{}, aux3{DebugBank::Aux, 3};
    check(mv::quickSource(Q::Cpu, false, 3) == cpu && mv::quickSource(Q::Main, false, 3).text() == "main",
          "quick: CPU, Main");
    check(mv::quickSource(Q::Aux, false, 0).text() == "aux0", "quick: Aux is bank 0 at first");
    check(mv::quickSource(Q::Aux, false, 3) == aux3,
          "quick: Aux keeps the RamWorks bank");
    check(mv::quickSource(Q::Lc2, false, 3).text() == "lc2" &&
          mv::quickSource(Q::Lc1, true, 3).text() == "aux3lc1", "quick: LC, ALTZP takes the aux one");
    for (Q pick : {Q::Cpu, Q::Main, Q::Aux, Q::Lc1, Q::Lc2})
        for (bool altzp : {false, true}) {
            const DebugBank source = mv::quickSource(pick, altzp, 0);
            check(mv::validSource(source), "quick: a source the viewer has");
            check(mv::sourceCovers(source, mv::sourceFirst(source)), "quick: its first byte exists");
            int lit = 0;
            for (Q other : {Q::Cpu, Q::Main, Q::Aux, Q::Lc1, Q::Lc2}) lit += mv::quickShows(other, source);
            check(lit == 1 && mv::quickShows(pick, source), "quick: one button lit");
        }
    const DebugBank slot6{DebugBank::Slot, 6}, rom{DebugBank::Rom, 0};
    check(mv::sourceFirst(slot6) == 0xC600 && mv::sourceCovers(rom, mv::sourceFirst(rom)), "first: slot 6, ROM");
    // The bank that shows a named cell; the CPU view when no source does.
    const auto shows = [](uint16_t a, DebugBank b, DebugBank now) { return mv::sourceFor({a, b}, now).text(); };
    const DebugBank lc0{DebugBank::Language, 0, 0}, lc2{DebugBank::Language, 0, 2};
    check(shows(0xF000, lc0, cpu) == "lc1" && shows(0xF000, lc0, lc2) == "lc2", "sourceFor: lc0");
    check(shows(0x0300, aux3, cpu) == "aux3" && shows(0x0300, cpu, aux3) == "*", "sourceFor: aux, any");
    check(shows(0xE000, {DebugBank::Main}, cpu) == "*" && shows(0x2000, {DebugBank::Io}, cpu) == "*" &&
          shows(0x0123, {DebugBank::AuxA15, 0}, cpu) == "*", "sourceFor: no such cell there");
}

void testText()
{
    using S = mv::TextStyle;
    check(mv::appleTextStyle(0xC1, false) == S::Normal, "$C1: normal A");
    check(mv::appleTextStyle(0x01, false) == S::Inverse, "$01: inverse A");
    check(mv::appleTextStyle(0x41, false) == S::Flash, "$41: flashing A");
    check(mv::appleTextStyle(0x41, true) == S::MouseText, "$41 under ALTCHAR: MouseText");
    check(mv::appleTextStyle(0x61, true) == S::Inverse, "$61 under ALTCHAR: inverse lowercase");
}

void testChanges()
{
    std::vector<uint8_t> mem(0x10000, 0);
    mv::ChangeTracker t;
    t.observe(mem.data(), false, 100);      // primed, stopped at cycle 100
    check(!t.changed(0x0300), "nothing changed at the first look");
    // Run: a byte moves; it stays marked for a while (host frames).
    mem[0x0300] = 1;
    t.observe(mem.data(), true, 200);
    check(t.changed(0x0300), "running: a store is marked");
    for (int i = 0; i < mv::ChangeTracker::kRunningFrames; ++i) t.observe(mem.data(), true, 300);
    check(!t.changed(0x0300), "and fades");
    // Stop at B: changed = differs from the stop before (A, at 100).
    mem[0x0301] = 7;
    t.observe(mem.data(), false, 400);
    check(t.changed(0x0300) && t.changed(0x0301), "stopped: what moved since the previous stop");
    check(!t.changed(0x0302), "and nothing else");
    t.observe(mem.data(), false, 400);      // the same stop, another frame
    check(t.changed(0x0301), "stays marked while stopped there");
    // A step: only what that instruction changed.
    mem[0x0302] = 9;
    t.observe(mem.data(), false, 402);
    check(t.changed(0x0302) && !t.changed(0x0300) && !t.changed(0x0301), "a step shows its own change");
    t.reset();
    t.observe(mem.data(), false, 402);
    check(!t.changed(0x0302), "reset: start over");
}

void testComparison()
{
    std::vector<uint8_t> bytes(0x10000), known(0x10000, 1);
    const DebugBank cpu{}, main{DebugBank::Main};
    mv::Comparison bank, selection;
    known[0x0402] = 0;
    bank.capture(bytes.data(), known.data(), cpu);
    selection.capture(bytes.data(), known.data(), main, {true, 0x0404, 0x0401});
    bytes[0x0400] = 1;
    bytes[0x0401] = 2;
    bytes[0x0402] = 3;
    bytes[0x0403] = 4;
    bytes[0x0404] = 5;
    bytes[0xC030] = 6;
    known[0x0402] = 1;
    known[0x0404] = 0;

    bank.refresh(bytes.data(), known.data(), cpu);
    selection.refresh(bytes.data(), known.data(), main);
    check(bank.count() == 3 && selection.count() == 2,
          "comparison skips unknown bytes and I/O and respects the selected range");
    check(bank.previousValue(0x0400) == 0 && !selection.previousValue(0x0400),
          "the prior byte comes from its viewer's saved scope");
    check(selection.next(0x0401, false) == 0x0403 && selection.next(0x0403, false) == 0x0401,
          "next skips unchanged bytes and wraps within the selection");
    check(selection.next(0x0401, true) == 0x0403 && selection.next(0x0403, true) == 0x0401,
          "previous wraps in the other direction");
    selection.refresh(bytes.data(), known.data(), cpu);
    check(selection.hasReference() && selection.count() == 0 && !selection.next(0x0400, false),
          "switching banks suspends the comparison");
    bytes[0x0401] = 0;
    selection.refresh(bytes.data(), known.data(), main);
    check(selection.count() == 1 && !selection.previousValue(0x0401), "the reference survives and restored bytes disappear");
    selection.capture(bytes.data(), known.data(), main);
    selection.refresh(bytes.data(), known.data(), main);
    check(selection.count() == 0, "recapturing uses the current view as the reference");
    selection.clear();
    check(!selection.hasReference() && bank.hasReference(), "clearing one viewer preserves the other's reference");
}

void testPool()
{
    std::array<bool, mv::kViewerCount> open{};
    check(mv::firstClosed(open) == 0, "the first New opens viewer 1");
    open[0] = open[1] = true;
    check(mv::firstClosed(open) == 2, "then the next free one");
    open[1] = false;
    check(mv::firstClosed(open) == 1, "a closed one is reused, at its place");
    open.fill(true);
    check(mv::firstClosed(open) == -1, "eight open: none");
    std::array<bool, mv::kViewerCount> some{};
    some[3] = some[5] = true;
    check(mv::showTarget(some, 5) == 5, "\"show in the Memory Viewer\": the one focused last");
    check(mv::showTarget(some, 0) == 3, "...when it is closed, the first one open");
    check(mv::showTarget(std::array<bool, mv::kViewerCount>{}, 2) == -1, "none open: the caller opens viewer 1");
    check(std::strcmp(mv::windowId(0), "Memory viewer") == 0, "viewer 1 keeps the old window's identity");
    check(std::strcmp(mv::windowId(7), "Memory viewer 8") == 0, "viewer 8");

    // The settings text: defaults write nothing; anything else round trips.
    mv::ViewerArray v{};
    check(mv::serialize(v).empty(), "eight default viewers: an empty value");
    v[1].mode = mv::Mode::Code; v[1].addr = 0xC600;
    v[4].source = DebugBank{DebugBank::AuxLanguage, 2, 2}; v[4].addr = 0xD000; v[4].width = 0;
    v[4].text = false; v[4].follow = mv::Follow::ZpPointer; v[4].zp = 0x06;
    const std::string text = mv::serialize(v);
    check(text == "2:code,*,C600,16,1,none,00;5:hex,aux2lc2,D000,0,0,zp,06", "the written form");
    const mv::ViewerArray back = mv::parse(text);
    check(back == v, "round trip");
    // A damaged entry leaves its viewer at the default; others survive.
    const mv::ViewerArray rough = mv::parse("2:code,*,C600,16,1,none,00;3:hex,nowhere,0000,16,1,none,00;"
                                            "9:hex,*,0000,16,1,none,00;4:hex,*,ZZZZ;x;6:hex,main,0400,24,1,pc,00;"
                                            "7:hex,main,0400,8,1,pc,00,future");
    check(rough[1].mode == mv::Mode::Code, "a good entry is kept");
    check(rough[2] == mv::ViewerSettings{} && rough[3] == mv::ViewerSettings{} &&
          rough[5] == mv::ViewerSettings{}, "an unknown bank, bad hex, a width not offered: defaults");
    check(rough[6].width == 8 && rough[6].follow == mv::Follow::Pc, "a later field is ignored");
}

} // namespace

int main()
{
    testRows();
    testSelectionAndHistory();
    testFind();
    testSources();
    testQuickBanks();
    testText();
    testChanges();
    testComparison();
    testPool();
    if (g_failures) {
        std::printf("memory_viewer_policy: %d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("memory_viewer_policy: OK");
    return 0;
}

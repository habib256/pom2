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

// softcard2_card — the Microsoft SoftCard II (SoftCardIICard.h).
//
// Unit part, no media: the Am2950 latches and their two status bytes, boot
// mode (the 6502 feeds the Z80 its opcodes, the Z80 is held while the latch
// is empty and resumes without losing or doubling a byte, the first OUT ends
// it), $C0n3 reset, the 6 MHz pace and the snapshot round trip.
//
// Boot part: Microsoft's CP/M 2.28B for the card
// (disks_5.4/dsk/softcard2_cpm228b.dsk, the image izapple2 boots) on an
// enhanced //e with the card in slot 4: the banner and `A>` on the 80-column
// screen, then DIR lists the disk.

#include "TestTempPath.h"
#include "DiskIICard.h"
#include "M6502.h"
#include "Memory.h"
#include "Ccs7710Card.h"
#include "OsCallTrace.h"
#include "SoftCard2Protocol.h"
#include "SoftCardIICard.h"
#include "SuperSerialCard.h"
#include "VidexVideotermCard.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int64_t kSecond = 1'022'727;

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    ++g_fail; } } while (0)

// The 6502's view: DEVSEL offsets.
uint8_t rd(SoftCardIICard& c, uint8_t o) { return c.deviceSelectRead(o); }
void    wr(SoftCardIICard& c, uint8_t o, uint8_t v) { c.deviceSelectWrite(o, v); }

// Boot mode: the 6502 sends `LD A,$5A / LD ($1000),A / OUT ($00),A`. Each
// byte is fed only once the previous one is taken; the store below $8000
// comes back on the latch and does NOT reach RAM (A15 low is the mailbox);
// the OUT ends boot mode, after
// which the Z80 runs from its own RAM (zero from $0007: NOPs).
void testBootMode()
{
    SoftCardIICard c;
    CHECK(c.booting());
    CHECK(rd(c, 1) == 0x00);
    c.advanceCycles(50);                         // nothing to fetch: held at $0000
    CHECK(c.z80().getState().pc == 0x0000);

    const uint8_t prog[] = { 0x3E, 0x5A, 0x32, 0x00, 0x10, 0xD3, 0x00 };
    for (uint8_t b : prog) {
        wr(c, 0, b);
        CHECK(rd(c, 1) & 0x01);                  // not taken yet
        c.advanceCycles(20);
        CHECK(!(rd(c, 1) & 0x01));               // taken, exactly once
    }
    CHECK(c.z80().getState().a == 0x5A);
    CHECK(c.cardRam(0x1000) == 0x00);
    CHECK(!c.booting());
    CHECK(rd(c, 1) == 0x80);                      // the store came back
    CHECK(rd(c, 0) == 0x5A);
    CHECK(rd(c, 1) == 0x00);                      // and the latch is empty

    // Out of boot mode: OUT delivers, IN takes, status mirrors.
    SoftCardIICard d;
    wr(d, 0, 0xD3); d.advanceCycles(20);          // OUT ($00),A: leaves boot mode
    wr(d, 0, 0x00); d.advanceCycles(20);
    CHECK(!d.booting());
    CHECK(rd(d, 1) == 0x00);
    wr(d, 3, 0);                                   // $C0n3: back to boot mode
    CHECK(d.booting() && d.z80().getState().pc == 0x0000);

    // A 16-bit immediate fed through the latch arrives low byte first, as
    // the Z80 fetches it (M2 then M3). The latch serves bytes in CALL order,
    // so a core that evaluated `rd(a) | rd(a+1) << 8` right to left read
    // $3412 here (GCC -O2, the 2026-10-31 red nightly).
    SoftCardIICard e;
    const uint8_t ldhl[] = { 0x21, 0x34, 0x12 };    // LD HL,$1234
    for (uint8_t b : ldhl) { wr(e, 0, b); e.advanceCycles(20); }
    // PUSH HL writes H, then L ([B] Zilog UM008011-0816 p. 115): the one-byte
    // latch keeps the second.
    SoftCardIICard p;
    const uint8_t push[] = { 0x21, 0x34, 0x12, 0x31, 0x00, 0x20, 0xE5 };   // LD HL / LD SP,$2000 / PUSH HL
    for (uint8_t b : push) { wr(p, 0, b); p.advanceCycles(20); }
    CHECK(rd(p, 0) == 0x34);

    CHECK(e.z80().getState().h == 0x12);
    CHECK(e.z80().getState().l == 0x34);
}

// The Z80 runs at 6 MHz whatever the 6502's clock: a NOP is 4 T, so in
// 1023 CPU cycles at 1.0227 MHz it runs 1500 of them, and at 4 MHz the same
// 1023 cycles are a quarter of the time.
void testPace()
{
    auto nops = [](double hz) {
        SoftCardIICard c;
        c.setCpuClock(hz);
        wr(c, 0, 0xD3); c.advanceCycles(20);
        wr(c, 0, 0x00); c.advanceCycles(20);       // RAM is zero: NOPs from $0002
        const uint16_t pc0 = c.z80().getState().pc;
        c.advanceCycles(1023);
        return int(c.z80().getState().pc - pc0);
    };
    const int stock = nops(1'022'727.0);
    const int fast  = nops(4 * 1'022'727.0);
    CHECK(stock >= 1499 && stock <= 1502);
    CHECK(fast >= 374 && fast <= 377);
}

void testSnapshot()
{
    SoftCardIICard a;
    wr(a, 0, 0x3E); a.advanceCycles(20);           // LD A,n: the opcode taken,
    a.advanceCycles(20);                            // held waiting for n
    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    SoftCardIICard b;
    b.loadSnapshotState(blob.data(), blob.size());
    wr(b, 0, 0x77); b.advanceCycles(20);
    CHECK(b.z80().getState().a == 0x77);            // resumed mid-instruction
    CHECK(b.booting());
    CHECK(blob.size() > 0x10000);

    // The Z80's debt the blob leaves out: a rewind frame records it beside
    // the blob and puts it back after it; another card's pacing is ignored.
    a.setSessionTOwed(-1.5);
    std::vector<uint8_t> pacing;
    a.appendReplayPacing(pacing);
    SoftCardIICard c;
    c.loadSnapshotState(blob.data(), blob.size());
    CHECK(c.sessionTOwed() == 0.0);
    c.loadReplayPacing(pacing.data(), pacing.size());
    CHECK(c.sessionTOwed() == -1.5);
    pacing[0] ^= 0xFF;
    c.setSessionTOwed(-0.5);
    c.loadReplayPacing(pacing.data(), pacing.size());
    CHECK(c.sessionTOwed() == -0.5);
}

// The OS-call trace's decoder is not in the blob, and a restore leaves it
// lost: it cannot know whether the restored moment falls inside a call. Left
// where the watched run had got to, a rewind to before a call made that
// call's own bytes the tail of the one in flight: "$06 (out of step)", then a
// READSLOT that never happened. Lost, it prints nothing until a call fits
// whole and ends on the 6502's reply (here the READSEC, not printed: a run
// of bytes can fit one by chance), then prints the next one.
void testTraceDecoderFollowsARestore()
{
    struct Lines final : pom2::Z80Observer {
        std::vector<std::string> lines;
        void onZ80Instruction(const pom2::Z80&) override {}
        void onCardLine(const char* line) override { lines.emplace_back(line); }
    };
    SoftCardIICard a;
    wr(a, 0, 0xD3); a.advanceCycles(20);           // OUT ($00),A: leaves boot mode,
    wr(a, 0, 0x00); a.advanceCycles(20);           // then NOPs from its own RAM
    CHECK(!a.booting());
    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    // READSEC: the command, then track $11, drive (bit 0: D1), slot 6 and
    // sector 5, one OUT each; then wait for the 6502's reply (IN A,($01)
    // bit 7) and take it; then STATSLOT 3, and HALT — planted where the Z80
    // stands.
    const uint8_t call[] = { 0x3E,0x03, 0xD3,0x00, 0x3E,0x11, 0xD3,0x00, 0x3E,0x01, 0xD3,0x00,
                             0x3E,0x06, 0xD3,0x00, 0x3E,0x05, 0xD3,0x00,
                             0xDB,0x01, 0x07, 0x30,0xFB, 0xDB,0x00,
                             0x3E,0x07, 0xD3,0x00, 0x3E,0x03, 0xD3,0x00, 0x76 };
    const uint16_t at = a.z80().getState().pc;
    const std::size_t ram = blob.size() - 0x10000;
    for (std::size_t i = 0; i < sizeof call; ++i) blob[ram + at + i] = call[i];

    SoftCardIICard b;
    b.loadSnapshotState(blob.data(), blob.size());
    CHECK(b.z80().getState().pc == at && !b.booting());
    Lines trace;
    b.z80().setObserver(&trace);
    // The command and the track sent: the decoder is inside the call...
    for (int i = 0; i < 100 && b.z80().getState().pc < at + 8; ++i) b.advanceCycles(1);
    CHECK(b.z80().getState().pc == at + 8);
    // ...when the card goes back to before it, and makes the call whole.
    b.loadSnapshotState(blob.data(), blob.size());
    b.advanceCycles(200);
    CHECK(!b.z80().getState().halted);              // waiting for the reply
    wr(b, 0, 0x40);                                 // the 6502's reply: I/O error
    b.advanceCycles(200);
    CHECK(b.z80().getState().halted);
    wr(b, 0, 0xFF);                                 // STATSLOT: ready
    const bool whole = trace.lines.size() == 1 && trace.lines[0] == "SC2  STATSLOT S3 -> ready";
    CHECK(whole && "the calls made after a restore were not decoded as they were made");
    if (!whole)
        for (const auto& l : trace.lines) std::fprintf(stderr, "  trace after a restore: %s\n", l.c_str());
    b.z80().setObserver(nullptr);
}

// The trace switched off and on again while the Z80 is inside a call. The
// decoder is fed only while an observer hangs on the Z80, so it missed the
// call's first bytes; until 2026-12-22 it was still in step, read the
// drive, slot and sector of a READSEC as READMEM $0506 and printed a call
// that never happened. Attached, it now starts lost (SoftCardIICard::
// feedTrace) and prints from the next call it reads whole.
void testTraceDecoderLosesStepWhenTheTraceComesOn()
{
    struct Lines final : pom2::Z80Observer {
        std::vector<std::string> lines;
        void onZ80Instruction(const pom2::Z80&) override {}
        void onCardLine(const char* line) override { lines.emplace_back(line); }
    };
    SoftCardIICard a;
    wr(a, 0, 0xD3); a.advanceCycles(20);           // leave boot mode
    wr(a, 0, 0x00); a.advanceCycles(20);
    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    // READSEC (3, track $11, drive 1, slot 6, sector 5), wait for the reply
    // and take it; STATSLOT (7, slot 3), the same; both again; HALT.
    const uint8_t readsec[] = { 0x3E,0x03, 0xD3,0x00, 0x3E,0x11, 0xD3,0x00, 0x3E,0x01, 0xD3,0x00,
                                0x3E,0x06, 0xD3,0x00, 0x3E,0x05, 0xD3,0x00 };
    const uint8_t statslot[] = { 0x3E,0x07, 0xD3,0x00, 0x3E,0x03, 0xD3,0x00 };
    const uint8_t wait[] = { 0xDB,0x01, 0x07, 0x30,0xFB, 0xDB,0x00 };
    std::vector<uint8_t> code;
    for (int i = 0; i < 2; ++i) {
        code.insert(code.end(), std::begin(readsec), std::end(readsec));
        code.insert(code.end(), std::begin(wait), std::end(wait));
        code.insert(code.end(), std::begin(statslot), std::end(statslot));
        code.insert(code.end(), std::begin(wait), std::end(wait));
    }
    code.push_back(0x76);
    const uint16_t at = a.z80().getState().pc;
    const std::size_t ram = blob.size() - 0x10000;
    for (std::size_t i = 0; i < code.size(); ++i) blob[ram + at + i] = code[i];

    SoftCardIICard b;
    b.loadSnapshotState(blob.data(), blob.size());
    Lines trace;
    b.z80().setObserver(&trace);
    b.advanceCycles(200); wr(b, 0, 0x40);          // READSEC: resyncs, unprinted
    b.advanceCycles(200); wr(b, 0, 0xFF);          // STATSLOT: printed
    CHECK(trace.lines.size() == 1);
    // Off; the Z80 sends the second READSEC's command and track unwatched.
    b.z80().setObserver(nullptr);
    const uint16_t mid = uint16_t(at + sizeof readsec + 2 * sizeof wait + sizeof statslot + 8);
    for (int i = 0; i < 400 && b.z80().getState().pc < mid; ++i) b.advanceCycles(1);
    CHECK(b.z80().getState().pc == mid);
    // On again for the rest of the call and one more.
    b.z80().setObserver(&trace);
    b.advanceCycles(200); wr(b, 0, 0x40);
    b.advanceCycles(200); wr(b, 0, 0xFF);
    b.advanceCycles(200);
    CHECK(b.z80().getState().halted);
    const bool ok = trace.lines.size() == 2 && trace.lines[0] == "SC2  STATSLOT S3 -> ready" &&
                    trace.lines[1] == "SC2  STATSLOT S3 -> ready";
    CHECK(ok && "the trace printed a call made of the tail of one it did not see");
    if (!ok)
        for (const auto& l : trace.lines) std::fprintf(stderr, "  trace: %s\n", l.c_str());
    b.z80().setObserver(nullptr);
}

// The decoder alone, fed the mailbox bytes. A program polling the console
// (STATSLOT: 7, slot 3, the 6502's reply $00 "not ready", again and again)
// and a decoder that starts between the 7 and the 3, as after a reset of the
// decoder at that moment: the 3 opens a READSEC. Its 257-byte reply used to
// swallow the polls, and the decoder dropped the byte that overflowed it —
// the next 7 — so the following 3 opened a READSEC again, for as long as the
// polling lasted: an "out of step" line every three polls and never a
// STATSLOT. Since 2026-12-04 the 6502's $00, a reply before the READSEC's
// parameters, is the out-of-step byte itself. Back in step within a call,
// said once.
void testTraceDecoderComesBackInStep()
{
    std::vector<std::string> lines;
    pom2::SoftCard2Protocol p([&lines](const std::string& l) { lines.push_back(l); });
    const auto poll = [&p] { p.z80Sent(7); p.z80Sent(3); p.appleSent(0x00); };
    p.z80Sent(7);
    p.reset();                                       // between the 7 and the 3
    p.z80Sent(3);
    p.appleSent(0x00);
    for (int i = 0; i < 12; ++i) poll();
    int outOfStep = 0, polls = 0;
    for (const auto& l : lines) {
        if (l.find("out of step") != std::string::npos) ++outOfStep;
        if (l == "SC2  STATSLOT S3 -> not ready") ++polls;
    }
    CHECK(outOfStep == 1 && "the decoder said it was out of step more than once");
    CHECK(polls >= 9 && "the decoder did not come back in step");
    CHECK(!lines.empty() && lines.back() == "SC2  STATSLOT S3 -> not ready");
    CHECK(p.inStep());
    if (outOfStep != 1 || polls < 9)
        for (const auto& l : lines) std::fprintf(stderr, "  polling after a reset: %s\n", l.c_str());

    // Lost (a restore), it invents nothing. Console output (WRITESLOT: 6,
    // slot 3, the status, then the character) read from its slot byte on,
    // with returns and line feeds: no call is printed until one ends on a
    // reply, and that one is not printed either; the next call is.
    const auto writeslot = [&p](uint8_t ch) { p.z80Sent(6); p.z80Sent(3); p.appleSent(0x80); p.z80Sent(ch); };
    const auto dump = [&lines](const char* what) {
        for (const auto& l : lines) std::fprintf(stderr, "  %s: %s\n", what, l.c_str());
    };
    lines.clear();
    p.loseStep();
    CHECK(!p.inStep());
    p.z80Sent(3); p.appleSent(0x80); p.z80Sent('H');  // the tail of a WRITESLOT
    for (uint8_t ch : {uint8_t('I'), uint8_t(0x0D), uint8_t(0x0A), uint8_t(0x0A), uint8_t(0x0D)})
        writeslot(ch);
    CHECK(lines.empty() && "a lost decoder printed something");
    p.z80Sent(7); p.z80Sent(3); p.appleSent(0xFF);    // STATSLOT: back in step
    CHECK(lines.empty() && p.inStep());
    writeslot('J');
    CHECK(lines.size() == 1 && lines[0] == "SC2  WRITESLOT S3 'J'");
    if (lines.size() != 1) dump("lost in console output");

    // Read from the line feed on, "LF, 6, 3, status" fits a FORMAT S6 whole
    // and ends on a reply: that FORMAT never happened and is not printed.
    // The next character is no command; said once, and silent again until
    // the next STATSLOT.
    lines.clear();
    p.loseStep();
    p.z80Sent(0x0A);
    writeslot('K');
    writeslot(0x0D);
    writeslot(0x0A);
    p.z80Sent(7); p.z80Sent(3); p.appleSent(0x00);
    writeslot('L');
    CHECK(lines.size() == 2 && lines[0] == "SC2  $4B (not a 6502 BIOS call)" &&
          lines[1] == "SC2  WRITESLOT S3 'L'");
    for (const auto& l : lines) CHECK(l.find("FORMAT") == std::string::npos && l.find("CLEAR") == std::string::npos);
    if (lines.size() != 2) dump("lost on a line feed");

    // A stray byte is said once until the decoder is back in step, and a
    // reset (the Z80's) puts it back in step: the next stray is said again.
    lines.clear();
    p.z80Sent(0x41);
    p.z80Sent(0x42);
    CHECK(lines.size() == 1 && !p.inStep());
    p.reset();
    CHECK(p.inStep());
    p.z80Sent(0x43);
    CHECK(lines.size() == 2 && lines[1] == "SC2  $43 (not a 6502 BIOS call)");

    // In step, 6502 bytes the call does not take: before its parameters (a
    // WRITESEC waits for 260 Z80 bytes) or past its reply (a WRITESLOT takes
    // one status byte). Each is said once and the decoder is lost — it used
    // to keep every such byte, without bound.
    lines.clear();
    p.reset();
    p.z80Sent(4);                                     // WRITESEC
    for (int i = 0; i < 100000; ++i) p.appleSent(uint8_t(i));
    CHECK(lines.size() == 1 && lines[0] == "SC2  $00 from the 6502 (out of step: call abandoned)");
    CHECK(!p.inStep());
    p.z80Sent(7); p.z80Sent(3); p.appleSent(0x00);    // STATSLOT: back in step
    CHECK(p.inStep());
    lines.clear();
    p.z80Sent(6); p.z80Sent(3); p.appleSent(0x80); p.appleSent(0x81);
    CHECK(lines.size() == 1 && lines[0] == "SC2  $81 from the 6502 (out of step: call abandoned)");
    CHECK(!p.inStep());
}

uint16_t textRowBase(int row) { return uint16_t(0x0400 + (row % 8) * 0x80 + (row / 8) * 0x28); }

// The //e's 80 columns: even display columns in AUX, odd in main.
std::vector<std::string> screen80(Memory& mem)
{
    std::vector<std::string> rows;
    const uint8_t* aux = mem.auxData();
    for (int r = 0; r < 24; ++r) {
        std::string s;
        for (int c = 0; c < 80; ++c) {
            const uint16_t a = uint16_t(textRowBase(r) + c / 2);
            uint8_t ch = uint8_t(((c & 1) ? mem.memRead(a) : aux[a]) & 0x7F);
            if (ch < 0x20) ch = uint8_t(ch + 0x40);
            s.push_back(ch < 0x7F ? char(ch) : '.');
        }
        while (!s.empty() && s.back() == ' ') s.pop_back();
        rows.push_back(s);
    }
    return rows;
}

bool onScreen80(Memory& mem, const std::string& text)
{
    for (const auto& r : screen80(mem)) if (r.find(text) != std::string::npos) return true;
    return false;
}

void dump80(Memory& mem)
{
    for (const auto& r : screen80(mem)) std::fprintf(stderr, "|%s\n", r.c_str());
}

std::string findFirst(std::initializer_list<const char*> c)
{
    for (const char* p : c) if (fs::is_regular_file(p)) return p;
    return {};
}

// 0 = ran (failures counted in g_fail), 77 = media missing.
int testBoot()
{
    const std::string rom    = findFirst({ "roms/apple2e.rom" });
    const std::string prom   = findFirst({ "roms/disk2.rom" });
    const std::string master = findFirst({ "disks_5.4/dsk/softcard2_cpm228b.dsk" });
    if (rom.empty() || prom.empty() || master.empty())
        return 77;
    // A temp copy: the Disk II writes back to the file it was given.
    const fs::path tmp = pom2test::tempDir() / "pom2_softcard2.dsk";
    std::error_code ec;
    fs::copy_file(master, tmp, fs::copy_options::overwrite_existing, ec);
    if (ec) { std::fprintf(stderr, "FAIL: copy %s\n", master.c_str()); ++g_fail; return 0; }

    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    auto d2 = std::make_unique<DiskIICard>(6);
    if (!mem.loadAppleIIRom(rom.c_str()) || !d2->loadBootRom(prom)
        || !d2->insertDisk(tmp.string())) {
        std::fprintf(stderr, "FAIL: machine setup\n");
        ++g_fail;
        return 0;
    }
    mem.slotBus().plug(6, std::move(d2));
    mem.slotBus().plug(4, std::make_unique<SoftCardIICard>());
    cpu.hardReset();
    mem.slotBus().reset();
    auto run = [&](int64_t cycles) {
        for (int64_t t = 0; t < cycles;) t += cpu.run(4096);
    };

    run(15 * kSecond);
    const bool booted = onScreen80(mem, "Softcard II CP/M") && onScreen80(mem, "A>");
    CHECK(booted);
    if (!booted) { dump80(mem); return 0; }
    mem.pasteText("DIR\r");
    run(5 * kSecond);
    CHECK(onScreen80(mem, "A: PIP      COM"));
    if (g_fail || std::getenv("POM2_DUMP")) dump80(mem);
    return 0;
}

std::vector<uint8_t> slurp(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
}

// The Videoterm's 2 KB of VRAM as text. The screen starts wherever the
// firmware has scrolled it to, so a line can wrap the end of the buffer:
// searched twice over.
std::string videotermText(const VidexVideotermCard& v)
{
    std::string s;
    for (int i = 0; i < 2 * int(VidexVideotermCard::kVramBytes); ++i) {
        const char c = char(v.vram()[i % VidexVideotermCard::kVramBytes] & 0x7F);
        s.push_back(c >= 0x20 && c < 0x7F ? c : ' ');
    }
    return s;
}

// CP/M 2.28B on a ][+ whose console is a Videx Videoterm in slot 3. The
// server's built-in console assumes a //e's aux 80 columns; on a ][+ it
// loses every other column, and the Videoterm is the 80-column card the
// packaging asked for there: the loader types it as an Apple High-Speed
// Serial-class card ($Cn05/$Cn07 = $38/$18) and drives it through its $C800
// entry points. Found by Simon Babcock's SoftCard2 (HARDWARE-REFERENCE.md,
// "Built-in console").
int testBootIIPlusVideoterm()
{
    const std::string rom    = findFirst({ "roms/apple2p.rom" });
    const std::string prom   = findFirst({ "roms/disk2.rom" });
    const std::string master = findFirst({ "disks_5.4/dsk/softcard2_cpm228b.dsk" });
    const std::string fw     = findFirst({ "roms/videx_videoterm_v24_60hz.bin" });
    const std::string chars  = findFirst({ "roms/videx_videoterm_char_normal.bin" });
    if (rom.empty() || prom.empty() || master.empty() || fw.empty() || chars.empty())
        return 77;
    const fs::path tmp = pom2test::tempDir() / "pom2_softcard2.dsk";
    std::error_code ec;
    fs::copy_file(master, tmp, fs::copy_options::overwrite_existing, ec);
    if (ec) { std::fprintf(stderr, "FAIL: copy %s\n", master.c_str()); ++g_fail; return 0; }

    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    auto d2 = std::make_unique<DiskIICard>(6);
    auto vt = std::make_unique<VidexVideotermCard>(3);
    if (!mem.loadAppleIIRom(rom.c_str()) || !d2->loadBootRom(prom)
        || !d2->insertDisk(tmp.string()) || !vt->loadFirmware(slurp(fw))
        || !vt->loadCharRoms(slurp(chars), {})) {
        std::fprintf(stderr, "FAIL: ][+ machine setup\n");
        ++g_fail;
        return 0;
    }
    const VidexVideotermCard* videx = vt.get();
    mem.slotBus().plug(6, std::move(d2));
    mem.slotBus().plug(3, std::move(vt));
    mem.slotBus().plug(4, std::make_unique<SoftCardIICard>());
    cpu.hardReset();
    mem.slotBus().reset();
    auto run = [&](int64_t cycles) {
        for (int64_t t = 0; t < cycles;) t += cpu.run(4096);
    };
    run(15 * kSecond);
    const std::string boot = videotermText(*videx);
    const bool booted = boot.find("Softcard II CP/M") != std::string::npos
                     && boot.find("A>") != std::string::npos;
    CHECK(booted);
    mem.pasteText("DIR\r");
    run(5 * kSecond);
    const std::string dir = videotermText(*videx);
    CHECK(dir.find("A: PIP      COM") != std::string::npos);
    if (!booted || g_fail || std::getenv("POM2_DUMP")) {
        const std::string t = dir.substr(0, VidexVideotermCard::kVramBytes);
        for (std::size_t i = 0; i < t.size(); i += 80)
            std::fprintf(stderr, "  |%s\n", t.substr(i, 80).c_str());
    }
    return 0;
}

// The loader's slot scan, the 6502 BIOS calls on the mailbox, and the
// printer. A //e with a CCS 7710 (6850, type 3) in slot 1, a Super Serial
// (Pascal 1.1 firmware, type 6) in 2, the SoftCard II in 4, the Disk II in
// 6. sbabcoc's SoftCard2 HARDWARE-REFERENCE.md: the slot types land at Z80
// $F3B9-$F3BF (slot 3 empty = the built-in console, type 1); the 6502 BIOS
// extension words at $F38E-$F395 read $0D54/$0D44/$1600/$DB00 in the
// running system; slot 1's type 3 card is CP/M's LST:, which ^P echoes the
// console to.
int testSlotsCallsAndPrinter()
{
    const std::string rom    = findFirst({ "roms/apple2e.rom" });
    const std::string prom   = findFirst({ "roms/disk2.rom" });
    const std::string master = findFirst({ "disks_5.4/dsk/softcard2_cpm228b.dsk" });
    const std::string sscRom = findFirst({ "roms/ssc_341-0065-a.bin" });
    if (rom.empty() || prom.empty() || master.empty() || sscRom.empty())
        return 77;
    const fs::path tmp = pom2test::tempDir() / "pom2_softcard2.dsk";
    std::error_code ec;
    fs::copy_file(master, tmp, fs::copy_options::overwrite_existing, ec);

    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    auto d2 = std::make_unique<DiskIICard>(6);
    auto ssc = std::make_unique<SuperSerialCard>(2);
    if (!mem.loadAppleIIRom(rom.c_str()) || !d2->loadBootRom(prom)
        || !d2->insertDisk(tmp.string()) || !ssc->loadFirmware(slurp(sscRom))) {
        std::fprintf(stderr, "FAIL: slots machine setup\n");
        ++g_fail;
        return 0;
    }
    auto ccs = std::make_unique<Ccs7710Card>(1);
    Ccs7710Card* printer = ccs.get();
    auto sc2 = std::make_unique<SoftCardIICard>();
    SoftCardIICard* card = sc2.get();
    mem.slotBus().plug(1, std::move(ccs));
    mem.slotBus().plug(2, std::move(ssc));
    mem.slotBus().plug(4, std::move(sc2));
    mem.slotBus().plug(6, std::move(d2));
    pom2::OsCallTrace trace;
    trace.setBdos(true);
    mem.slotBus().setZ80Observer(&trace);
    cpu.hardReset();
    mem.slotBus().reset();
    auto run = [&](int64_t cycles) { for (int64_t t = 0; t < cycles;) t += cpu.run(4096); };
    run(15 * kSecond);
    CHECK(onScreen80(mem, "A>"));

    // 2. The slot types, and 3. the BIOS extension words.
    const uint8_t types[7] = { card->cardRam(0xF3B9), card->cardRam(0xF3BA), card->cardRam(0xF3BB),
                               card->cardRam(0xF3BC), card->cardRam(0xF3BD), card->cardRam(0xF3BE),
                               card->cardRam(0xF3BF) };
    std::fprintf(stderr, "  slot types 1-7: %d %d %d %d %d %d %d\n", types[0], types[1], types[2],
                 types[3], types[4], types[5], types[6]);
    CHECK(types[0] == 3 && "slot 1: CCS 7710 = 6850 serial (type 3)");
    CHECK(types[1] == 6 && "slot 2: Super Serial = Pascal firmware (type 6)");
    CHECK(types[5] == 2 && "slot 6: Disk II (type 2)");
    auto word = [&](uint16_t a) { return card->cardRam(a) | card->cardRam(uint16_t(a + 1)) << 8; };
    CHECK(word(0xF38E) == 0x0D54 && word(0xF390) == 0x0D44);
    CHECK(word(0xF392) == 0x1600 && word(0xF394) == 0xDB00);

    // 1. The calls the boot made, decoded.
    auto saw = [&](const char* t) {
        for (const auto& l : trace.lines()) if (l.find(t) != std::string::npos) return true;
        return false;
    };
    CHECK(saw("SC2  READSEC S6,D1") && "disk reads through the 6502");
    CHECK(saw("SC2  WRITESLOT S3") && "console output through the 6502");

    // The printer: ^P echoes the console to LST: (slot 1, the 6850).
    mem.pasteKeyStream("\x10", 1);
    run(kSecond);
    mem.pasteText("DIR\r");
    run(5 * kSecond);
    mem.pasteKeyStream("\x10", 1);
    run(3 * kSecond);
    std::vector<uint8_t> out;
    printer->drainSpoolFrom(0, out);
    const std::string printed(out.begin(), out.end());
    CHECK(printed.find("PIP") != std::string::npos && "DIR reached the 6850");
    if (g_fail || std::getenv("POM2_DUMP")) {
        std::fprintf(stderr, "  printed %zu bytes: %.200s\n", out.size(), printed.c_str());
        int n = 0;
        for (const auto& l : trace.lines())
            if (l.rfind("SC2", 0) == 0 && n++ < 40) std::fprintf(stderr, "  | %s\n", l.c_str());
    }
    // A long paste: 80 CCP lines, 560 bytes, more than the 6502 server's
    // 256-byte type-ahead ring. POM2's paste waits for each line to be taken
    // (MemoryPaste.cpp); strobe-paced alone, 25 of the 80 were lost.
    trace.clear();
    std::string many;
    for (int i = 0; i < 80; ++i) many += "USER " + std::to_string(i % 10) + "\r";
    mem.pasteText(many);
    run(60 * kSecond);
    int users = 0;
    for (const auto& l : trace.lines())
        if (l.find("F_USERNUM") != std::string::npos && l.find("get") == std::string::npos) ++users;
    std::fprintf(stderr, "  long paste: %d of 80 lines reached the CCP\n", users);
    CHECK(users == 80 && "a long paste is not lost in CP/M's type-ahead ring");
    mem.slotBus().setZ80Observer(nullptr);
    return 0;
}

} // namespace

// Equal machine-cycle budgets retire equal NOPs across menu changes. The
// standalone reference keeps the hardware CPU clock, including acceleration.
void testUndrivenReads()
{
    SlotBus bus;
    bus.setFloatingBusSource([] { return uint8_t{0xA5}; });
    auto card = std::make_unique<SoftCardIICard>();
    auto* raw = card.get();
    bus.plug(4, std::move(card));
    CHECK(raw->deviceSelectRead(2) == 0xA5 && raw->deviceSelectRead(3) == 0xA5);
}

void testMachineClock()
{
    for (double stock : {1022727.0, 1015625.0})
        for (int accelerator : {1, 4}) {
            SoftCardIICard actual, reference;
            for (auto* card : {&actual, &reference}) {
                wr(*card, 0, 0xD3); card->advanceCycles(20);
                wr(*card, 0, 0x00); card->advanceCycles(20);
                CHECK(!card->booting());
            }
            reference.setCpuClock(stock * accelerator);
            for (double pacing : {1.0, 2.0, 4.0, 1.0, 0.5}) {
                actual.setCpuClock(stock * accelerator * pacing);
                actual.setMachineCpuClock(stock * accelerator);
                const uint16_t before = actual.z80().getState().pc;
                actual.advanceCycles(256);
                reference.advanceCycles(256);
                const int retired = uint16_t(actual.z80().getState().pc - before);
                const double expected = 256 * SoftCardIICard::kZ80Hz / (4 * stock * accelerator);
                CHECK(retired >= int(expected) - 1 && retired <= int(expected) + 2);
                CHECK(actual.z80().getState().pc == reference.z80().getState().pc);
            }
        }
}

int main()
{
    testUndrivenReads();
    testMachineClock();
    testBootMode();
    testPace();
    testSnapshot();
    testTraceDecoderFollowsARestore();
    testTraceDecoderLosesStepWhenTheTraceComesOn();
    testTraceDecoderComesBackInStep();
    const int boot = testBoot();
    const int bootIIPlus = testBootIIPlusVideoterm();
    testSlotsCallsAndPrinter();
    std::error_code ec;
    fs::remove(pom2test::tempDir() / "pom2_softcard2.dsk", ec);
    if (g_fail) {
        std::fprintf(stderr, "softcard2_card: %d failure(s)\n", g_fail);
        return 1;
    }
    if (bootIIPlus == 77)
        std::printf("softcard2_card: ][+ + Videoterm boot skipped — needs roms/apple2p.rom "
                    "and the Videoterm ROMs\n");
    if (boot == 77) {
        std::printf("softcard2_card: SKIP boot part — needs roms/apple2e.rom, "
                    "roms/disk2.rom, disks_5.4/dsk/softcard2_cpm228b.dsk\n");
        return 77;
    }
    std::printf("softcard2_card: PASS\n");
    return 0;
}

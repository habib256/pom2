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

// applicard_card — the PCPI Appli-Card (ApplicardCard.h).
//
// Unit part, synthetic ROM: the latches and their status bits on both sides,
// the ROM overlay over $0000-$7FFF (and the RAM under it, writable only once
// the ROM is off), $C0n5 reset keeping the RAM, $C0n7 NMI, the snapshot.
//
// Boot part: PCPI's CP/M 2.2 (disks_5.4/dsk/applicard_cpm22.dsk, the boot
// disk izapple2 ships) with the real v9 ROM (roms/applicard_v9.bin) on an
// enhanced //e, card in slot 4: "PCPI Ver 2.0" and `A>` on the 80-column
// screen, then DIR lists the disk.

#include "TestTempPath.h"
#include "ApplicardCard.h"
#include "DiskIICard.h"
#include "M6502.h"
#include "Memory.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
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

std::vector<uint8_t> slurp(const std::string& p)
{
    std::ifstream f(p, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
}

// A ROM that sends $5A to the 6502, waits for a byte, stores it at $9000,
// turns itself off, then loops at $8000 (planted in RAM by the test):
//   0000 3E 5A     LD A,$5A        0002 D3 00     OUT ($00),A
//   0004 DB 40     IN A,($40)      0006 07        RLCA
//   0007 30 FB     JR NC,$0004     0009 DB 20     IN A,($20)
//   000B 32 00 90  LD ($9000),A    000E 32 00 10  LD ($1000),A  (ROM on: lost)
//   0011 AF        XOR A           0012 D3 60     OUT ($60),A   (ROM off)
//   0014 C3 00 80  JP $8000
std::vector<uint8_t> testRom()
{
    std::vector<uint8_t> r(ApplicardCard::kRomBytes, 0x00);
    const uint8_t code[] = {
        0x3E, 0x5A, 0xD3, 0x00, 0xDB, 0x40, 0x07, 0x30, 0xFB, 0xDB, 0x20,
        0x32, 0x00, 0x90, 0x32, 0x00, 0x10, 0xAF, 0xD3, 0x60, 0xC3, 0x00, 0x80,
    };
    std::copy(std::begin(code), std::end(code), r.begin());
    return r;
}

void testLatches()
{
    ApplicardCard c;
    CHECK(!c.loadRom(std::vector<uint8_t>(100)));
    CHECK(c.loadRom(testRom()));
    CHECK(c.romOn());
    c.advanceCycles(20);
    // [B] PCPI schematic DWG 7039012 rev A: the status ports drive bit 7
    // alone (the bits below float: $FF on a card outside a machine).
    CHECK(c.deviceSelectRead(3) == 0xFF);         // $5A waits
    uint8_t peeked = 0;
    CHECK(c.peekSlotRom(0x05, peeked) && peeked == 0x5A);
    CHECK(c.slotRomRead(0x05) == 0x5A);           // $Cnxx: the same latch,
    CHECK(c.deviceSelectRead(3) == 0xFF);         // left full
    CHECK(c.deviceSelectRead(0) == 0x5A);
    CHECK(c.deviceSelectRead(3) == 0x7F);
    c.advanceCycles(50);                           // polling $40
    CHECK(c.deviceSelectRead(2) == 0x7F);
    c.deviceSelectWrite(9, 0xA7);                  // $C0n9 = $C0n1
    CHECK(c.deviceSelectRead(2) == 0xFF);          // not taken yet
    CHECK(c.deviceSelectRead(0xA) == 0xFF);        // $C0nA = $C0n2
    CHECK(c.deviceSelectRead(1) == 0xFF);          // write only: it floats
    c.advanceCycles(50);
    CHECK(c.deviceSelectRead(2) == 0x7F);          // taken
    CHECK(!c.romOn());
    // $C0n5: reset — ROM back on, PC 0, RAM kept (the ROM's warm start).
    c.deviceSelectRead(5);
    CHECK(c.romOn() && c.z80().getState().pc == 0x0000);
    std::vector<uint8_t> blob;
    c.appendSnapshotState(blob);
    CHECK(blob[4 + 3 + 32 + 0x9000] == 0xA7);      // the $9000 store landed,
    CHECK(blob[4 + 3 + 32 + 0x1000] == 0x00);      // the $1000 one met the ROM

    // A3 is not decoded: $C0nD is $C0n5, the reset. A write to $C0n0 empties
    // the output latch as a read does.
    c.advanceCycles(20);
    CHECK(c.z80().getState().pc != 0 && c.deviceSelectRead(3) == 0xFF);
    c.deviceSelectWrite(0, 0x00);
    CHECK(c.deviceSelectRead(3) == 0x7F);
    c.deviceSelectRead(0xD);
    CHECK(c.romOn() && c.z80().getState().pc == 0);

    // [B] Same drawing: the Apple's RESET is not wired to the card (OEM manual
    // pp. 19-20 resumes CP/M after one). Only a power cycle resets the Z80.
    c.advanceCycles(20);
    c.deviceSelectWrite(1, 0x11);
    std::vector<uint8_t> before, after;
    c.appendSnapshotState(before);
    c.onReset();
    c.appendSnapshotState(after);
    CHECK(before == after && c.z80().getState().pc != 0);
    c.onPowerCycle();
    CHECK(c.romOn() && c.z80().getState().pc == 0);
    CHECK(!(c.deviceSelectRead(2) & 0x80) && !(c.deviceSelectRead(3) & 0x80));

    // The Z80's decoder sees neither /RD nor /WR:
    //   0000 DB 1F  IN A,($1F) fills the output latch
    //   0002 D3 3F  OUT ($3F),A empties the input latch   0004 18 FE  JR $
    std::vector<uint8_t> io(ApplicardCard::kRomBytes, 0x00);
    const uint8_t ioCode[] = { 0xDB, 0x1F, 0xD3, 0x3F, 0x18, 0xFE };
    std::copy(std::begin(ioCode), std::end(ioCode), io.begin());
    ApplicardCard p;
    p.loadRom(io);
    p.deviceSelectWrite(1, 0x42);
    CHECK((p.deviceSelectRead(2) & 0x80) && !(p.deviceSelectRead(3) & 0x80));
    p.advanceCycles(20);
    CHECK(!(p.deviceSelectRead(2) & 0x80) && (p.deviceSelectRead(3) & 0x80));

    // $C0n7: NMI — the Z80 goes to $0066.
    ApplicardCard n;
    n.loadRom(std::vector<uint8_t>(ApplicardCard::kRomBytes, 0x00));   // NOPs
    n.advanceCycles(10);
    n.deviceSelectWrite(7, 0);
    n.advanceCycles(1);
    CHECK(n.z80().getState().pc >= 0x0066 && n.z80().getState().pc < 0x0070);
}

// The boot ROM's four wait states: a NOP is 8 T with it on, 4 T with it off.
void testRomWaitStates()
{
    for (const bool romOn : {true, false}) {
        ApplicardCard c;
        auto rom = std::vector<uint8_t>(ApplicardCard::kRomBytes, 0x00);
        if (!romOn) rom[0] = 0xD3, rom[1] = 0x60;   // OUT ($60),A, A even: the ROM off
        CHECK(c.loadRom(rom));
        c.setCpuClock(1e6);
        c.onPowerCycle();
        if (!romOn) {
            c.z80().setState([&] { auto s = c.z80().getState(); s.a = 0; return s; }());
            c.z80().step();
            CHECK(!c.romOn() && c.z80().getState().pc == 2);
        }
        c.advanceCycles(400);                       // 2400 T at 6 MHz
        CHECK(c.z80().peek(0) == 0);                // a look costs no time
        CHECK(c.z80().getState().pc == (romOn ? 300 : 602));
    }
}

void testSnapshot()
{
    ApplicardCard a;
    a.loadRom(testRom());
    a.advanceCycles(20);
    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    ApplicardCard b;
    b.loadRom(testRom());
    b.loadSnapshotState(blob.data(), blob.size());
    CHECK(b.z80().getState().pc == a.z80().getState().pc);
    CHECK(b.deviceSelectRead(0) == 0x5A);

    // One blob restored into two cards with different pasts runs the same
    // from there: the Z80's sub-instruction debt (tOwed_) is not in the blob
    // and used to survive the restore, so a replay was not repeatable
    // (bug hunt 2026-11-07).
    ApplicardCard c, d;
    c.loadRom(testRom()); d.loadRom(testRom());
    c.advanceCycles(7); d.advanceCycles(13);     // different histories
    c.loadSnapshotState(blob.data(), blob.size());
    d.loadSnapshotState(blob.data(), blob.size());
    for (int i = 0; i < 50; ++i) { c.advanceCycles(3); d.advanceCycles(3); }
    std::vector<uint8_t> bc, bd;
    c.appendSnapshotState(bc); d.appendSnapshotState(bd);
    CHECK(bc == bd);

    // ...and from a rewind frame it runs as the ORIGINAL did: the frame
    // records the debt beside the blob and puts it back after it. From zero
    // the Z80 ran up to an instruction ahead of the run being replayed.
    CHECK(a.sessionTOwed() != 0.0);
    const double recordedOwed = a.sessionTOwed();
    std::vector<uint8_t> pacing;
    a.appendReplayPacing(pacing);
    ApplicardCard e;
    e.loadRom(testRom());
    e.loadSnapshotState(blob.data(), blob.size());
    CHECK(e.sessionTOwed() == 0.0);
    e.loadReplayPacing(pacing.data(), pacing.size());
    CHECK(e.sessionTOwed() == a.sessionTOwed());
    for (int i = 0; i < 50; ++i) { a.advanceCycles(3); e.advanceCycles(3); }
    std::vector<uint8_t> ba, be;
    a.appendSnapshotState(ba); e.appendSnapshotState(be);
    CHECK(ba == be && e.sessionTOwed() == a.sessionTOwed());
    // Another card's pacing changes nothing (the debt set first differs from
    // the one the record carries, or taking it would go unseen).
    pacing[0] ^= 0xFF;
    e.setSessionTOwed(recordedOwed - 1.0);
    e.loadReplayPacing(pacing.data(), pacing.size());
    CHECK(e.sessionTOwed() == recordedOwed - 1.0);
}

uint16_t textRowBase(int row) { return uint16_t(0x0400 + (row % 8) * 0x80 + (row / 8) * 0x28); }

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
    const std::string z80rom = findFirst({ ApplicardCard::kRomPath });
    const std::string master = findFirst({ "disks_5.4/dsk/applicard_cpm22.dsk" });
    if (rom.empty() || prom.empty() || z80rom.empty() || master.empty())
        return 77;
    const fs::path tmp = pom2test::tempDir() / "pom2_applicard.dsk";
    std::error_code ec;
    fs::copy_file(master, tmp, fs::copy_options::overwrite_existing, ec);
    if (ec) { std::fprintf(stderr, "FAIL: copy %s\n", master.c_str()); ++g_fail; return 0; }

    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    auto d2 = std::make_unique<DiskIICard>(6);
    auto card = std::make_unique<ApplicardCard>();
    if (!mem.loadAppleIIRom(rom.c_str()) || !d2->loadBootRom(prom)
        || !d2->insertDisk(tmp.string()) || !card->loadRom(slurp(z80rom))) {
        std::fprintf(stderr, "FAIL: machine setup\n");
        ++g_fail;
        return 0;
    }
    mem.slotBus().plug(6, std::move(d2));
    mem.slotBus().plug(4, std::move(card));
    cpu.hardReset();
    mem.slotBus().reset();
    auto run = [&](int64_t cycles) {
        for (int64_t t = 0; t < cycles;) t += cpu.run(4096);
    };

    run(30 * kSecond);
    const bool booted = onScreen80(mem, "PCPI Ver 2.0") && onScreen80(mem, "A>");
    CHECK(booted);
    if (!booted) { dump80(mem); return 0; }
    mem.pasteText("DIR\r");
    run(5 * kSecond);
    CHECK(onScreen80(mem, ": PIP      COM : XSUB     COM"));
    // Ctrl-Reset (F11), F12 and a power cycle all come back to a prompt that
    // runs DIR, though only the last one resets the Z80 (as
    // EmulationController_Reset.cpp does each).
    for (const char* how : { "F11", "F12", "power cycle" }) {
        const std::string h = how;
        if (h == "power cycle") {
            mem.clearRam();
            mem.resetSoftSwitches();
            mem.slotBus().reset(/*powerCycle=*/true);
            cpu.hardReset();
        } else {
            mem.resetSoftSwitchesWarm();
            mem.slotBus().reset();
            if (h == "F11") cpu.softReset(); else cpu.hardReset();
        }
        run(30 * kSecond);
        mem.pasteText("\rSTAT\r");              // pushes the old listing off, or proves life
        run(8 * kSecond);
        const bool alive = onScreen80(mem, "R/W, Space:");
        std::printf("  after %s: %s\n", how, alive ? "CP/M runs STAT" : "no CP/M");
        CHECK(alive);
        if (!alive) { dump80(mem); return 0; }
        for (int i = 0; i < 24; ++i) { mem.pasteText("\r"); run(kSecond / 2); }
        CHECK(!onScreen80(mem, "R/W, Space:"));
    }
    if (g_fail || std::getenv("POM2_DUMP")) dump80(mem);
    return 0;
}

} // namespace

// Equal machine-cycle budgets retire equal NOPs (8 T, the ROM is on) across menu changes. The
// standalone reference keeps the hardware CPU clock, including acceleration.
void testMachineClock()
{
    for (double stock : {1022727.0, 1015625.0})
        for (int accelerator : {1, 4}) {
            ApplicardCard actual, reference;
            for (auto* card : {&actual, &reference})
                CHECK(card->loadRom(std::vector<uint8_t>(ApplicardCard::kRomBytes, 0)));
            reference.setCpuClock(stock * accelerator);
            for (double pacing : {1.0, 2.0, 4.0, 1.0, 0.5}) {
                actual.setCpuClock(stock * accelerator * pacing);
                actual.setMachineCpuClock(stock * accelerator);
                const uint16_t before = actual.z80().getState().pc;
                actual.advanceCycles(256);
                reference.advanceCycles(256);
                const int retired = uint16_t(actual.z80().getState().pc - before);
                const double expected = 256 * ApplicardCard::kZ80Hz / (8 * stock * accelerator);
                CHECK(retired >= int(expected) - 1 && retired <= int(expected) + 2);
                CHECK(actual.z80().getState().pc == reference.z80().getState().pc);
            }
        }
}

// A clock no machine runs at is refused and the last one kept: at 1 Hz the
// Z80 owed six million T-states per 6502 cycle, and at 1e12 Hz it never ran.
// The last value handed over is the huge one, so a card that took either
// fails at once instead of spinning.
void testRefusesImpossibleClock()
{
    const double hz = 1022727.0;
    ApplicardCard actual, reference;
    for (auto* card : {&actual, &reference}) {
        CHECK(card->loadRom(std::vector<uint8_t>(ApplicardCard::kRomBytes, 0)));
        card->setCpuClock(hz);
        card->setMachineCpuClock(hz);
    }
    actual.setMachineCpuClock(1.0);
    actual.setCpuClock(1.0);
    actual.setMachineCpuClock(std::numeric_limits<double>::quiet_NaN());
    actual.setCpuClock(std::numeric_limits<double>::infinity());
    actual.setMachineCpuClock(99999.0);
    actual.setMachineCpuClock(1e12);
    const uint16_t before = actual.z80().getState().pc;
    actual.advanceCycles(256);
    reference.advanceCycles(256);
    const int retired = uint16_t(actual.z80().getState().pc - before);
    const double expected = 256 * ApplicardCard::kZ80Hz / (8 * hz);
    CHECK(retired >= int(expected) - 1 && retired <= int(expected) + 2);
    CHECK(actual.z80().getState().pc == reference.z80().getState().pc);
    // A real machine's slowest clock is taken: a FASTChip at 0.2 MHz.
    actual.setMachineCpuClock(2.0e5);
    const uint16_t slowFrom = actual.z80().getState().pc;
    actual.advanceCycles(64);
    const int slowRetired = uint16_t(actual.z80().getState().pc - slowFrom);
    const double slowExpected = 64 * ApplicardCard::kZ80Hz / (8 * 2.0e5);
    CHECK(slowRetired >= int(slowExpected) - 1 && slowRetired <= int(slowExpected) + 2);
}

int main()
{
    testMachineClock();
    testRefusesImpossibleClock();
    testLatches();
    testRomWaitStates();
    testSnapshot();
    const int boot = testBoot();
    std::error_code ec;
    fs::remove(pom2test::tempDir() / "pom2_applicard.dsk", ec);
    if (g_fail) {
        std::fprintf(stderr, "applicard_card: %d failure(s)\n", g_fail);
        return 1;
    }
    if (boot == 77) {
        std::printf("applicard_card: SKIP boot part — needs roms/apple2e.rom, "
                    "roms/disk2.rom, roms/applicard_v9.bin, "
                    "disks_5.4/dsk/applicard_cpm22.dsk\n");
        return 77;
    }
    std::printf("applicard_card: PASS\n");
    return 0;
}

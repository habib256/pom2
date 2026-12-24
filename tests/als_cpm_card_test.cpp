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

// als_cpm_card — the ALS CP/M Card (AlsCpmCard.h) booting ALS's own CP/M Plus
// 3.01C (disks_5.4/dsk/als_cpm3_disk1.dsk), then BTERM driving a Super
// Serial Card in slot 2 through nothing but BIOS calls.
//
// Unit part, no media: the bank-0 window (the SoftCard map with Z80 A15
// inverted), the snapshot round trip and the speed (6 MHz on card RAM, a
// synced Apple bus cycle per access to the Apple).
//
// Hard-disk part (testProdosHardDisk): CP/M Plus started from ProDOS on a
// slot-5 hard disk, its RAM disk built by INITRAM in ProDOS's /RAM.
//
// Boot part: II+ Autostart ROM — not a poke at $C600: ALS's console goes
// through the 6502's COUT, which ANDs INVFLG, and only the ROM's reset sets
// it — ALS card in slot 4, the master with BTERM.COM added on a temp copy.
// Pins, in order:
//   1. the card is found (CPM3.SYSTEM/ZBOOT's $08FE handshake) and CP/M
//      Plus prints its banner and runs HELLO to `A>`;
//   2. BTERM P: with a byte waiting on the SSC, the BAT: column — and only
//      it — goes 00 → FF, the byte left in the ACIA. The ALS BIOS's CONST
//      follows the IOBYTE's CON: field (banked BIOS $5BA2, slot table at
//      Apple $08F5-$08F8), which the SoftCard's does not
//      (softcard_ssc_bterm);
//   3. BTERM 2 (serial = BAT:): what the remote sends is on the screen,
//      what is typed goes out through PUNCH, ^A Q quits to `A>`.
// The SSC is cabled null-modem: a terminal session has a peer, and with no
// cable the card reports DCD/DSR off and the 6502's PUNCH waits forever.

#include "TestTempPath.h"
#include "AlsCpmCard.h"
#include "CpmDiskFs.h"
#include "DiskIICard.h"
#include "M6502.h"
#include "Memory.h"
#include "ProDOSHardDiskCard.h"
#include "SuperSerialCard.h"

#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>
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

std::vector<uint8_t> slurp(const std::string& p)
{
    std::ifstream f(p, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
}

uint16_t textRowBase(int row) { return uint16_t(0x0400 + (row % 8) * 0x80 + (row / 8) * 0x28); }

std::vector<std::string> screen(Memory& mem)
{
    std::vector<std::string> rows;
    for (int r = 0; r < 24; ++r) {
        std::string s;
        for (int c = 0; c < 40; ++c) {
            const char ch = char(mem.memRead(uint16_t(textRowBase(r) + c)) & 0x7F);
            s.push_back(ch >= 0x20 && ch < 0x7F ? ch : '.');
        }
        rows.push_back(s);
    }
    return rows;
}

bool onScreen(Memory& mem, const std::string& text)
{
    for (const auto& r : screen(mem)) if (r.find(text) != std::string::npos) return true;
    return false;
}

int lastRowWith(Memory& mem, const std::string& text)
{
    const auto rows = screen(mem);
    for (int r = 23; r >= 0; --r) if (rows[size_t(r)].find(text) != std::string::npos) return r;
    return -1;
}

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

void dump(Memory& mem)
{
    for (const auto& r : screen(mem)) std::fprintf(stderr, "|%s|\n", r.c_str());
}

void testWindow()
{
    CHECK(AlsCpmCard::xlateBank0(0x0000) == 0x9000);   // ZBOOT
    CHECK(AlsCpmCard::xlateBank0(0x0100) == 0x9100);   // CPMLDR
    CHECK(AlsCpmCard::xlateBank0(0x2B00) == 0xBB00);   // banked BDOS
    CHECK(AlsCpmCard::xlateBank0(0x3000) == 0xD000);
    CHECK(AlsCpmCard::xlateBank0(0x5000) == 0xF000);   // ROM: ZBOOT's ALS test
    CHECK(AlsCpmCard::xlateBank0(0x5900) == 0xF900);   // banked BIOS
    CHECK(AlsCpmCard::xlateBank0(0x6400) == 0xC400);   // the toggle, slot 4
    CHECK(AlsCpmCard::xlateBank0(0x7300) == 0x0300);   // the call page
    CHECK(AlsCpmCard::xlateBank0(0x78FE) == 0x08FE);   // "card found"
    CHECK(AlsCpmCard::xlateBank0(0x8000) == 0x1000);
    CHECK(AlsCpmCard::xlateBank0(0xDFFF) == 0x6FFF);
}

void testSnapshot()
{
    AlsCpmCard a;
    pom2::Z80::State s = a.z80().getState();
    s.pc = 0x1234;
    s.a = 0x5A;
    a.z80().setState(s);
    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    AlsCpmCard b;
    b.loadSnapshotState(blob.data(), blob.size());
    CHECK(b.z80().getState().pc == 0x1234 && b.z80().getState().a == 0x5A);
    CHECK(blob.size() > 0x10000);
    // The "last step was LD A,I / LD A,R" bit rides in the blob (misc bit 6,
    // bug hunt 2026-12-17): an INT right after it clears P/V, the only card
    // whose Z80 takes INT being this one.
    CHECK(!b.z80().getState().afterLdAIr);
    s.afterLdAIr = true;
    a.z80().setState(s);
    std::vector<uint8_t> blobLd;
    a.appendSnapshotState(blobLd);
    AlsCpmCard d;
    d.loadSnapshotState(blobLd.data(), blobLd.size());
    CHECK(d.z80().getState().afterLdAIr);

    // The bus phase and carry the blob leaves out: a rewind frame records
    // them beside the blob and puts them back after it. Another card's
    // pacing, or a phase no bus cycle has, changes nothing.
    a.setSessionBusPhase(0.25, 0.5);
    std::vector<uint8_t> pacing;
    a.appendReplayPacing(pacing);
    AlsCpmCard c;
    c.setSessionBusPhase(0.75, 0.125);
    c.loadSnapshotState(blob.data(), blob.size());
    CHECK(c.sessionBusPos() == 0.0 && c.sessionBusCarry() == 0.0);
    c.loadReplayPacing(pacing.data(), pacing.size());
    CHECK(c.sessionBusPos() == 0.25 && c.sessionBusCarry() == 0.5);
    a.setSessionBusPhase(1.5, 0.0);
    std::vector<uint8_t> outOfRange;
    a.appendReplayPacing(outOfRange);
    c.loadReplayPacing(outOfRange.data(), outOfRange.size());
    CHECK(c.sessionBusPos() == 0.25 && c.sessionBusCarry() == 0.5);
    // A phase other than the one the foreign record carries, or taking it
    // would go unseen.
    pacing[0] ^= 0xFF;
    c.setSessionBusPhase(0.375, 0.625);
    c.loadReplayPacing(pacing.data(), pacing.size());
    CHECK(c.sessionBusPos() == 0.375 && c.sessionBusCarry() == 0.625);
}

// Speed: 6 MHz on the card's RAM (bank 0 here, no stretch); an Apple access waits for a bus-cycle
// edge and takes the whole cycle. In 1200 Apple cycles, NOPs (4 T) from
// common card RAM run 1200 / (4 × 1.0227/6) ≈ 1760 times; from Apple memory
// every fetch is a DMA cycle and the refresh T-state then misses the next
// edge, 2 cycles each: 600.
void testTiming()
{
    auto nopsIn = [](bool fromApple, int budget) {
        Memory mem;
        AlsCpmCard card;
        card.setMemory(&mem);
        card.slotRomWrite(0, 0);            // first grant: Z80 reset, bank 0
        for (int i = 0; i < 0x1000; ++i) {
            mem.memWrite(uint16_t(0x9000 + i), 0x00);   // Z80 $0000: Apple $9000
            card.pokeCardRam(uint16_t(0xE000 + i), 0x00);
        }
        pom2::Z80::State st = card.z80().getState();
        const uint16_t start = fromApple ? 0x0000 : 0xE000;
        st.pc = start;
        card.z80().setState(st);
        card.dmaRun(budget);
        return card.z80().getState().pc - start;
    };
    const int fast = nopsIn(false, 1200);
    const int slow = nopsIn(true, 1200);
    CHECK(fast >= 1755 && fast <= 1765);
    // [B] In bank 1 an opcode fetch lasts at least 4.5 T (AlsCpmCard.h, Speed;
    // [F] the exact count): kM1StretchT pins POM2's choice. Per M1, not per
    // instruction or byte: a CB opcode has two, an immediate operand none.
    // 6000 T of the card's clock = 1022.727 bus cycles.
    auto bank1 = [](std::initializer_list<uint8_t> body, double t) {
        Memory mem;
        AlsCpmCard card;
        card.setMemory(&mem);
        card.setStandardClock(1022727.0);
        card.slotRomWrite(0, 0);
        const uint8_t select[] = { 0x3E, 0x01, 0xD3, 0x00 };   // LD A,1 / OUT (0),A
        for (int i = 0; i < 4; ++i) card.pokeCardRam(uint16_t(0xE000 + i), select[i]);
        uint16_t a = 0x0000;
        while (a < 0x2000) for (uint8_t b : body) card.pokeCardRam(a++, b);
        pom2::Z80::State st = card.z80().getState();
        st.pc = 0xE000;
        card.z80().setState(st);
        card.dmaStepOne(); card.dmaStepOne();
        CHECK(card.bank() == 1);
        st = card.z80().getState();
        st.pc = 0;
        card.z80().setState(st);
        card.setSessionBusPhase(0.0, 0.0);
        card.dmaRun(1022);
        const double n = double(card.z80().getState().pc) / double(body.size());
        CHECK(std::fabs(n - 6000.0 / t) <= 2.0);
    };
    bank1({ 0x00 }, 4.5);              // NOP
    bank1({ 0x3E, 0x12 }, 7.5);        // LD A,n: one M1 and a read
    bank1({ 0xCB, 0x07 }, 9.0);        // RLC A: two M1
    bank1({ 0xDD, 0x23 }, 11.0);       // INC IX: prefix 4.5 + 6.5
    CHECK(slow >= 599 && slow <= 601);
}

struct Rig {
    Memory mem;
    M6502 cpu{&mem};
    AlsCpmCard* card = nullptr;
    SuperSerialCard* ssc = nullptr;

    void run(int64_t cycles)
    {
        for (int64_t total = 0; total < cycles;) {
            const int spent = card->dmaActive() ? card->dmaRun(4096) : cpu.run(4096);
            total += spent > 0 ? spent : 4096;
        }
    }
    void type(const char* s, int64_t seconds) { mem.pasteText(s); run(seconds * kSecond); }
    void serial(const std::string& s)
    {
        ssc->deliverRxBytes(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    }
};

std::string findFirst(std::initializer_list<const char*> c)
{
    for (const char* p : c) if (fs::is_regular_file(p)) return p;
    return {};
}

// 0 = ran (failures counted in g_fail), 77 = media missing.
int testBoot()
{
    const std::string rom    = findFirst({ "roms/apple2p.rom" });
    const std::string prom   = findFirst({ "roms/disk2.rom" });
    const std::string sscRom = findFirst({ "roms/ssc_341-0065-a.bin" });
    const std::string master = findFirst({ "disks_5.4/dsk/als_cpm3_disk1.dsk" });
    const std::string bterm  = findFirst({ "tests/data/cpm/BTERM.COM" });
    if (rom.empty() || prom.empty() || sscRom.empty() || master.empty() || bterm.empty())
        return 77;

    pom2::cpmfs::CpmDisk disk;
    std::string err;
    if (!disk.open(slurp(master), pom2::cpmfs::SectorOrder::Dos, err)
        || !disk.writeFile(0, "BTERM.COM", slurp(bterm), err)) {
        std::fprintf(stderr, "FAIL: preparing the disk: %s\n", err.c_str());
        ++g_fail;
        return 0;
    }
    const fs::path tmp = pom2test::tempDir() / "pom2_als_cpm_card.dsk";
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(disk.image().data()),
                std::streamsize(disk.image().size()));
    }

    Rig rig;
    rig.mem.setCpu(&rig.cpu);
    auto d2 = std::make_unique<DiskIICard>(6);
    auto ssc = std::make_unique<SuperSerialCard>(2);
    if (!rig.mem.loadAppleIIRom(rom.c_str()) || !d2->loadBootRom(prom)
        || !d2->insertDisk(tmp.string()) || !ssc->loadFirmware(slurp(sscRom))) {
        std::fprintf(stderr, "FAIL: machine setup\n");
        ++g_fail;
        return 0;
    }
    rig.mem.slotBus().plug(6, std::move(d2));
    ssc->setCable(SuperSerialCard::Cable::NullModem);
    rig.ssc = ssc.get();
    rig.mem.slotBus().plug(2, std::move(ssc));
    auto als = std::make_unique<AlsCpmCard>();
    als->setMemory(&rig.mem);
    als->setCpu(&rig.cpu);
    rig.card = als.get();
    rig.mem.slotBus().plug(4, std::move(als));
    rig.cpu.hardReset();
    rig.mem.slotBus().reset();

    // 1. Boot.
    rig.run(20 * kSecond);
    if (!onScreen(rig.mem, "CP/M 3.01C") || !onScreen(rig.mem, "A>")) {
        std::fprintf(stderr, "FAIL: CP/M Plus did not boot\n");
        dump(rig.mem);
        ++g_fail;
        return 0;
    }
    CHECK(onScreen(rig.mem, "ADVANCED LOGIC SYSTEMS"));
    CHECK(rig.mem.memRead(0x08FE) == 0xFF);

    // 2. BTERM P, then a byte from the remote side.
    rig.type("BTERM P\r", 6);
    CHECK(onScreen(rig.mem, " TTY:00* CRT:00  BAT:00  UC1:00"));
    rig.serial("X");
    rig.run(2 * kSecond);
    CHECK(onScreen(rig.mem, " TTY:00* CRT:00  BAT:FF  UC1:00"));
    CHECK(rig.ssc->rxQueueDepth() == 1);
    rig.type(" ", 2);
    CHECK(lastRowWith(rig.mem, "A>") > lastRowWith(rig.mem, "BAT:FF"));

    // 3. The terminal on BAT:.
    rig.type("BTERM 2\r", 6);
    CHECK(onScreen(rig.mem, "SERIAL ON CON:=BAT:"));
    rig.serial("HELLO FROM REMOTE\r\n");
    rig.run(3 * kSecond);
    CHECK(onScreen(rig.mem, "HELLO FROM REMOTE"));
    CHECK(rig.ssc->rxQueueDepth() == 0);
    rig.type("DIR", 3);
    CHECK(rig.ssc->recentTxText().find("DIR") != std::string::npos);
    rig.mem.pasteKeyStream("\x01Q", 2);   // pasteText would drop the ^A
    rig.run(4 * kSecond);
    CHECK(onScreen(rig.mem, "BYE"));
    CHECK(lastRowWith(rig.mem, "A>") > lastRowWith(rig.mem, "BYE"));

    if (g_fail) dump(rig.mem);
    return 0;
}

// ProDOS boots the first *.SYSTEM file of the root; ALS's 800K install keeps
// CPM3.SYSTEM in /CPM, to be run by hand from BASIC.SYSTEM. Give the root an
// entry that shares that file's blocks, so the volume boots straight into it.
bool aliasCpm3SystemInRoot(std::vector<uint8_t>& img)
{
    auto blk = [&](int n) { return img.data() + size_t(n) * 512; };
    auto findEntry = [&](int key, const char* name, uint8_t*& out) {
        for (int b = key; b; b = blk(b)[2] | blk(b)[3] << 8) {
            for (int i = 0; i < 13; ++i) {
                uint8_t* e = blk(b) + 4 + i * 39;
                const int len = e[0] & 15;
                if ((e[0] >> 4) && std::string(reinterpret_cast<char*>(e + 1), size_t(len)) == name) {
                    out = e;
                    return true;
                }
            }
        }
        return false;
    };
    uint8_t* dir = nullptr;
    uint8_t* sys = nullptr;
    if (!findEntry(2, "CPM", dir)) return false;
    if (!findEntry(dir[17] | dir[18] << 8, "CPM3.SYSTEM", sys)) return false;
    for (int i = 1; i < 13; ++i) {                 // root key block, entry 0 = header
        uint8_t* e = blk(2) + 4 + i * 39;
        if (e[0] >> 4) continue;
        std::memcpy(e, sys, 39);
        e[37] = 2;                                  // header pointer: the root
        e[38] = 0;
        uint8_t* hdr = blk(2) + 4;
        const int count = (hdr[0x21] | hdr[0x22] << 8) + 1;
        hdr[0x21] = uint8_t(count);
        hdr[0x22] = uint8_t(count >> 8);
        return true;
    }
    return false;
}

// A temp copy of `src` in DOS order (a .cpm image is converted), for the
// Disk II, which writes back to the file it was given.
std::string tempDosCopy(const std::string& src, const char* name)
{
    pom2::cpmfs::CpmDisk d;
    std::string err;
    if (src.empty() || !d.open(slurp(src), pom2::cpmfs::orderForPath(src), err)) return {};
    const auto dos = d.imageInOrder(pom2::cpmfs::SectorOrder::Dos);
    const fs::path p = pom2test::tempDir() / name;
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o.write(reinterpret_cast<const char*>(dos.data()), std::streamsize(dos.size()));
    return o ? p.string() : std::string();
}

// CP/M Plus 3.01C started from ProDOS on a slot-5 hard disk (ALS's 800K
// install, disks_3.5/als_cpm3_prodos_800k.po), on a 128 KB //e:
//   - A: is /CPM/SYSTEM, read by the BIOS through ProDOS MLI calls — HELLO
//     runs from it and lists the volume;
//   - D: is the RAM disk, absent until 3.01C's INITRAM builds /RAM/SYSTEM in
//     ProDOS's aux-memory /RAM, then a PIP onto it is listed back.
// INITRAM comes from the 3.01C ProDOS utilities disk (B:, CP/M-order .cpm),
// PIP from Disk 1 (C:); then the volume's own DIR lists it in full.
// ALS's BIOS picks its block numbers, 8 or 16 bits, from the size the card
// gives at $CnFC. This page gave 60 138 blocks until 2026-12-13: the volume's
// own DIR, PIP, INITRAM… loaded as garbage, which was blamed on the archiving
// tool that wrote them. With the true 1600 they run. PROFILE.SUB does not
// start HELLO by itself then; the test types it.
int testProdosHardDisk()
{
    const std::string rom    = findFirst({ "roms/apple2e_unenh.rom" });
    const std::string prom   = findFirst({ "roms/disk2.rom" });
    const std::string volume = findFirst({ "disks_3.5/als_cpm3_prodos_800k.po" });
    const std::string util   = tempDosCopy(
        findFirst({ "disks_5.4/dsk/als_cpm3_prodos_disk_301c.cpm" }), "pom2_als_util.dsk");
    const std::string disk1  = tempDosCopy(
        findFirst({ "disks_5.4/dsk/als_cpm3_disk1.dsk" }), "pom2_als_disk1.dsk");
    if (rom.empty() || prom.empty() || volume.empty() || util.empty() || disk1.empty())
        return 77;
    auto img = slurp(volume);
    if (!aliasCpm3SystemInRoot(img)) {
        std::fprintf(stderr, "FAIL: no /CPM/CPM3.SYSTEM on the volume\n");
        ++g_fail;
        return 0;
    }
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    auto d2 = std::make_unique<DiskIICard>(6);
    auto hdv = std::make_unique<ProDOSHardDiskCard>(5);
    if (!mem.loadAppleIIRom(rom.c_str()) || !d2->loadBootRom(prom)
        || !d2->insertDisk(0, util) || !d2->insertDisk(1, disk1)
        || !hdv->loadImageFromBytes(std::move(img), "als_cpm3_prodos_800k.po")) {
        std::fprintf(stderr, "FAIL: hard-disk machine setup\n");
        ++g_fail;
        return 0;
    }
    mem.slotBus().plug(6, std::move(d2));
    mem.slotBus().plug(5, std::move(hdv));
    auto als = std::make_unique<AlsCpmCard>();
    als->setMemory(&mem);
    als->setCpu(&cpu);
    AlsCpmCard* card = als.get();
    mem.slotBus().plug(4, std::move(als));
    cpu.hardReset();
    mem.slotBus().reset();
    auto run = [&](int64_t cycles) {
        for (int64_t total = 0; total < cycles;) {
            const int spent = card->dmaActive() ? card->dmaRun(4096) : cpu.run(4096);
            total += spent > 0 ? spent : 4096;
        }
    };
    auto type = [&](const char* k, int64_t seconds) {
        mem.pasteText(k);
        run(seconds * kSecond);
    };
    // The Autostart ROM scans down from slot 7 and would boot the floppy in
    // slot 6 first: let it initialise the machine, then enter slot 5.
    for (int64_t t = 0; t < 5 * kSecond; t += cpu.run(64))
        if ((cpu.getProgramCounter() & 0xFF00) == 0xC600) break;
    cpu.setProgramCounter(0xC500);
    run(20 * kSecond);
    type("HELLO\r", 8);
    const bool booted = onScreen80(mem, "CP/M PLUS 3.01C")
                     && onScreen80(mem, "A: ADUMP    CONVERT  DIR");
    CHECK(booted);
    if (!booted) { dump80(mem); return 0; }

    type("4\r", 6);                       // HELLO's menu: exit to CP/M
    type("DIR D:\r", 6);
    CHECK(onScreen80(mem, "CP/M Error On D: Invalid Drive"));
    type("B:INITRAM\r", 10);
    CHECK(onScreen80(mem, "RAM DISK INITIALIZED AND ASSIGNED"));
    type("C:PIP D:=B:QUIT.COM\r", 10);
    type("DIR D:\r", 6);
    CHECK(onScreen80(mem, "D: QUIT     COM"));
    type("DIR [FULL]\r", 14);
    CHECK(onScreen80(mem, "Directory For Drive A:"));
    if (g_fail) dump80(mem);
    return 0;
}

} // namespace

// Menu changes leave the same DMA budget and retired NOP count; the
// hardware accelerator remains in the CPU-to-slot-bus conversion — both ways:
// 0.2 is a FASTChip set to 0.20 MHz (until 2026-12-04 the ratio was clamped
// at 1 and the Z80 slowed down with the 6502). Each round restarts at $E000:
// at 0.2 the five rounds retire more NOPs than common RAM holds.
void testMachineClock()
{
    for (double stock : {1022727.0, 1015625.0})
        for (double accelerator : {1.0, 4.0, 0.2}) {
            Memory actualMemory, referenceMemory;
            AlsCpmCard actual, reference;
            actual.setMemory(&actualMemory); reference.setMemory(&referenceMemory);
            for (auto* card : {&actual, &reference}) {
                card->setStandardClock(stock);
                card->slotRomWrite(0, 0);
                for (unsigned i = 0xE000; i < 0xF000; ++i)
                    card->pokeCardRam(uint16_t(i), 0);
                auto state = card->z80().getState();
                state.pc = 0xE000;
                card->z80().setState(state);
            }
            reference.setCpuClock(stock * accelerator);
            for (double pacing : {1.0, 2.0, 4.0, 1.0, 0.5}) {
                actual.setCpuClock(stock * accelerator * pacing);
                actual.setMachineCpuClock(stock * accelerator);
                for (auto* card : {&actual, &reference}) {
                    auto state = card->z80().getState();
                    state.pc = 0xE000;
                    card->z80().setState(state);
                }
                const uint16_t before = actual.z80().getState().pc;
                const int spent = actual.dmaRun(256);
                const int referenceSpent = reference.dmaRun(256);
                CHECK(spent >= 256 && spent <= 256 + 8 * accelerator);
                CHECK(spent == referenceSpent);
                const int retired = uint16_t(actual.z80().getState().pc - before);
                const double expected = 256.0 * 6000000 / (4 * stock * accelerator);
                CHECK(retired >= int(expected) - 2 && retired <= int(expected) + 4);
                CHECK(actual.z80().getState().pc == reference.z80().getState().pc);
            }
        }
}

// A live accelerator transition preserves the time left before the next
// tick. IFF1 stays clear so the pending line is observable.
void testPendingTickClockTransition()
{
    for (double stock : {1022727.0, 1015625.0})
        for (bool accelerate : {false, true}) {
            Memory mem;
            AlsCpmCard card;
            card.setMemory(&mem);
            card.setStandardClock(stock);
            const double oldHz = stock * (accelerate ? 1 : 4);
            const double newHz = stock * (accelerate ? 4 : 1);
            card.setCpuClock(oldHz);
            card.setMachineCpuClock(oldHz);
            card.slotRomWrite(0, 0);
            for (unsigned i = 0xE000; i < 0xF000; ++i) card.pokeCardRam(uint16_t(i), 0);
            auto state = card.z80().getState();
            state.pc = 0xE000;
            card.z80().setState(state);
            const uint64_t start = mem.getCycleCounter();
            card.dmaRun(1); // schedules the first tick: 16384 bus cycles on
            const uint64_t period = uint64_t(16384.0 * oldHz / stock);
            const uint64_t now = start + period / 4;
            mem.advanceCycles(int(now - mem.getCycleCounter()));
            card.setCpuClock(newHz * 2); // controller sends paced, then machine
            card.setMachineCpuClock(newHz);
            // Repeated menu fan-out must not alter the pending deadline.
            for (double pacing : {1.0, 2.0, 4.0, 1.0, 0.5}) {
                card.setCpuClock(newHz * pacing);
                card.setMachineCpuClock(newHz);
            }
            const uint64_t deadline = now + uint64_t(std::ceil(
                static_cast<long double>(start + period - now) * newHz / oldHz));
            mem.advanceCycles(int(deadline - 32 - mem.getCycleCounter()));
            card.dmaRun(1);
            CHECK(!card.z80().getState().irqLine && "accelerator transition fired the tick early");
            mem.advanceCycles(int(deadline - mem.getCycleCounter()));
            card.dmaRun(1);
            CHECK(card.z80().getState().irqLine && "accelerator transition delayed the pending tick");
        }
}

// A card granted the bus with its Z80 at `pc`, the program in card RAM.
void startAt(AlsCpmCard& card, uint16_t pc, std::initializer_list<uint8_t> code, uint16_t at = 0xE000)
{
    uint16_t a = at;
    for (uint8_t b : code) card.pokeCardRam(a++, b);
    if (!card.dmaActive()) card.slotRomWrite(0, 0);
    auto state = card.z80().getState();
    state.pc = pc;
    card.z80().setState(state);
}

// [B] The schematic's clock: phase 1 / 16384 — 62.42 Hz on an NTSC machine,
// 61.99 Hz on a PAL one, not the 60 the BIOS counts to a second. CP/M Plus's
// clock therefore gains about 4 % on the real card, and here. In CPU cycles
// the period follows the accelerator both ways.
void testTickRate()
{
    for (double stock : {1022727.0, 1015625.0})
        for (double accelerator : {1.0, 4.0, 0.2}) {
            Memory mem;
            AlsCpmCard card;
            card.setMemory(&mem);
            card.setStandardClock(stock);
            card.setCpuClock(stock * accelerator);
            card.setMachineCpuClock(stock * accelerator);
            startAt(card, 0xE000, { 0x18, 0xFE });           // JR $ (DI: the line stays up)
            const uint64_t start = mem.getCycleCounter();
            card.dmaRun(1);                                  // arms the first tick
            const uint64_t period = uint64_t(16384.0 * accelerator);
            mem.advanceCycles(int(start + period - 64 - mem.getCycleCounter()));
            card.dmaRun(1);
            CHECK(!card.z80().getState().irqLine && "tick before 16384 bus cycles");
            mem.advanceCycles(int(start + period - mem.getCycleCounter()));
            card.dmaRun(1);
            CHECK(card.z80().getState().irqLine && "no tick after 16384 bus cycles");
        }
    // 62.42 ticks a second: 16384 cycles of a 1.0227 MHz bus.
    CHECK(std::fabs(1022727.0 / 16384 - 62.42) < 0.01);
}

// [B] /INTAK clears the tick in EVERY interrupt mode (U27 preset by /M1 OR
// /IORQ), and the card answers $F7. The BIOS puts its handler at $0030 and
// $0038 of bank 1; an IM 2 vector is read at I x 256 + $F7. Until 2026-12-04
// the request was cleared only when the Z80 landed on $0030: under IM 1 and
// IM 2 it stayed asserted and the handler ran back to back (a storm).
//   E000 3E FF  LD A,$FF     E002 D3 00  OUT ($00),A   (bank 1)
//   E004 21 00 E8  LD HL,$E800   E007 31 00 EF  LD SP,$EF00
//   E00A ED xx  IM n         E00C 3E E9  LD A,$E9      E00E ED 47  LD I,A
//   E010 FB  EI              E011 18 FE  JR $
//   0030, 0038, E100: 34 INC (HL) / FB EI / ED 4D RETI; E9F7: $E100
void testInterruptAcknowledgeEveryMode()
{
    const uint8_t imOp[3] = { 0x46, 0x56, 0x5E };
    for (int im = 0; im < 3; ++im) {
        Memory mem;
        AlsCpmCard card;
        card.setMemory(&mem);
        card.setStandardClock(1022727.0);
        startAt(card, 0xE000, { 0x3E, 0xFF, 0xD3, 0x00, 0x21, 0x00, 0xE8, 0x31, 0x00, 0xEF,
                                0xED, imOp[im], 0x3E, 0xE9, 0xED, 0x47, 0xFB, 0x18, 0xFE });
        for (uint16_t h : {uint16_t(0x0030), uint16_t(0x0038), uint16_t(0xE100)}) {
            card.pokeCardRam(h, 0x34); card.pokeCardRam(uint16_t(h + 1), 0xFB);
            card.pokeCardRam(uint16_t(h + 2), 0xED); card.pokeCardRam(uint16_t(h + 3), 0x4D);
        }
        card.pokeCardRam(0xE9F7, 0x00); card.pokeCardRam(0xE9F8, 0xE1);
        card.pokeCardRam(0xE800, 0);
        int64_t spent = 0;
        while (spent < 5 * 16384 + 1000) spent += card.dmaRun(4096);
        CHECK(card.bank() == 1);
        const int ticks = card.cardRam(0xE800);
        CHECK(ticks == 5 && "one handler run per tick");
        if (ticks != 5) std::fprintf(stderr, "  IM %d: %d handler runs in 5 ticks\n", im, ticks);
        CHECK(card.z80().getState().im == im);
    }
}

// [B] The Apple's /IRQ (edge pin 30) is ANDed onto the Z80's /INT, and every
// IN reads it on D0 ($FE asserted, $FF not). A Ctrl-Reset clears neither a
// pending tick nor the tick's phase: the CD4020's reset is grounded and the
// tick flip-flop's /CLR tied high.
//   E000 DB 00  IN A,($00)   E002 32 00 E8  LD ($E800),A   E005 18 F9  JR $E000
void testAppleIrqAndReset()
{
    Memory mem;
    M6502 cpu{&mem};
    AlsCpmCard card;
    card.setMemory(&mem);
    card.setCpu(&cpu);
    card.setStandardClock(1022727.0);
    startAt(card, 0xE000, { 0xDB, 0x00, 0x32, 0x00, 0xE8, 0x18, 0xF9 });
    card.dmaRun(200);
    CHECK(card.cardRam(0xE800) == 0xFF && !card.z80().getState().irqLine);
    cpu.setIrqLine(M6502::IRQ_SRC_SLOT2, true);           // a card in slot 2 asserts /IRQ
    card.dmaRun(200);
    CHECK(card.cardRam(0xE800) == 0xFE && card.z80().getState().irqLine);
    cpu.setIrqLine(M6502::IRQ_SRC_SLOT2, false);
    card.dmaRun(200);
    CHECK(card.cardRam(0xE800) == 0xFF && !card.z80().getState().irqLine);

    int64_t spent = 0;
    while (spent < 16384 + 100) spent += card.dmaRun(512);  // a tick, interrupts off
    CHECK(card.z80().getState().irqLine);
    card.onReset();
    CHECK(card.z80().getState().irqLine && "Ctrl-Reset cleared the tick request");
    startAt(card, 0xE000, { 0x18, 0xFE });
    card.dmaRun(1);
    CHECK(card.z80().getState().irqLine);
    card.onPowerCycle();
    startAt(card, 0xE000, { 0x18, 0xFE });
    card.dmaRun(1);
    CHECK(!card.z80().getState().irqLine);
}

// A debugger Step (`dmaStepOne`, EmulationController::stepBusMaster) is
// exactly ONE instruction: a NOP on card RAM, 0.68 of a bus cycle, is a Step
// of its own (until 2026-12-04 a Step was dmaRun(1), which ran on to a whole
// cycle: two NOPs), and a DD/FD prefix goes with its opcode.
void testStepRetiresOneInstruction()
{
    Memory mem;
    AlsCpmCard card;
    card.setMemory(&mem);
    card.setStandardClock(1022727.0);
    startAt(card, 0xE000, { 0x00, 0x00, 0x00, 0xDD, 0x21, 0x34, 0x12 });
    for (uint16_t pc : {uint16_t(0xE001), uint16_t(0xE002), uint16_t(0xE003)}) {
        card.dmaStepOne();
        CHECK(card.z80().getState().pc == pc);
    }
    card.dmaStepOne();
    CHECK(card.z80().getState().pendingPrefix == 0);
    CHECK(card.z80().getState().ix == 0x1234 && card.z80().getState().pc == 0xE007);
}

struct CountInstructions : pom2::Z80Observer {
    long n = 0;
    void onZ80Instruction(const pom2::Z80&) override { ++n; }
};

// N single Steps advance the bus by exactly the cycles one run of the same N
// instructions does — the fraction of a cycle each Step leaves is carried —
// and every Step moves the position (cycle, then dmaPhase) forward, which is
// what Step Back's replay stops on. A NOP, an Apple access (bank 0: Z80
// $0000 = Apple $9000) and an LD IX: card RAM and DMA cycles mixed.
//   E000 00  NOP   E001 3A 00 00  LD A,($0000)   E004 DD 21 34 12  LD IX,$1234
//   E008 18 F6  JR $E000
void testStepsAdvanceTheBusExactly()
{
    for (double accelerator : {1.0, 4.0, 0.2}) {
        const double stock = 1022727.0;
        Memory runMem, stepMem;
        AlsCpmCard run, steps;
        run.setMemory(&runMem); steps.setMemory(&stepMem);
        for (AlsCpmCard* card : {&run, &steps}) {
            card->setStandardClock(stock);
            card->setCpuClock(stock * accelerator);
            card->setMachineCpuClock(stock * accelerator);
            startAt(*card, 0xE000, { 0x00, 0x3A, 0x00, 0x00, 0xDD, 0x21, 0x34, 0x12, 0x18, 0xF6 });
        }
        CountInstructions counted;
        run.z80().setObserver(&counted);
        const uint64_t runStart = runMem.getCycleCounter();
        run.dmaRun(3000);
        const uint64_t stepStart = stepMem.getCycleCounter();
        int64_t sum = 0;
        uint64_t lastCycle = stepStart;
        double lastPhase = steps.dmaPhase();
        bool forward = true;
        for (long i = 0; i < counted.n; ++i) {
            sum += steps.dmaStepOne();
            const uint64_t c = stepMem.getCycleCounter();
            const double ph = steps.dmaPhase();
            if (!(c > lastCycle || (c == lastCycle && ph > lastPhase))) forward = false;
            lastCycle = c; lastPhase = ph;
        }
        CHECK(forward && "a Step left the position where it was, or moved it back");
        CHECK(stepMem.getCycleCounter() - stepStart == runMem.getCycleCounter() - runStart);
        CHECK(uint64_t(sum) == stepMem.getCycleCounter() - stepStart);
        CHECK(steps.dmaPhase() == run.dmaPhase());
        CHECK(steps.sessionBusPos() == run.sessionBusPos() && steps.sessionBusCarry() == run.sessionBusCarry());
        CHECK(steps.z80().getState().pc == run.z80().getState().pc);
        CHECK(counted.n > 300);
    }
}

int main()
{
    testTickRate();
    testInterruptAcknowledgeEveryMode();
    testAppleIrqAndReset();
    testStepRetiresOneInstruction();
    testStepsAdvanceTheBusExactly();
    testPendingTickClockTransition();
    testMachineClock();
    testWindow();
    testSnapshot();
    testTiming();
    const int hard = testProdosHardDisk();
    const int boot = testBoot();
    // After the machines are gone: the Disk II commits its image on destruction.
    std::error_code ec;
    for (const char* t : { "pom2_als_cpm_card.dsk", "pom2_als_util.dsk", "pom2_als_disk1.dsk" })
        fs::remove(pom2test::tempDir() / t, ec);
    if (g_fail) {
        std::fprintf(stderr, "als_cpm_card: %d failure(s)\n", g_fail);
        return 1;
    }
    if (boot == 77 || hard == 77) {
        std::printf("als_cpm_card: SKIP part (floppy boot %s, hard disk %s) — needs "
                    "roms/apple2p.rom, roms/apple2e_unenh.rom, roms/disk2.rom, "
                    "roms/ssc_341-0065-a.bin, disks_5.4/dsk/als_cpm3_*, "
                    "disks_3.5/als_cpm3_prodos_800k.po, tests/data/cpm/BTERM.COM\n",
                    boot == 77 ? "skipped" : "ran", hard == 77 ? "skipped" : "ran");
        return 77;
    }
    std::printf("als_cpm_card: PASS\n");
    return 0;
}

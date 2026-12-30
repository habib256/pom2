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

// dan2_card — the DAN ][ Controller (Dan2Card.h).
//
//  1. The protocol on the bus: the 8255's port C (IBF, the ROM page bit),
//     the $FF sync probe, STATUS on an empty SD slot, the snapshot.
//  2. The firmware, differentially: a //e enhanced boots ProDOS 2.4.3 off
//     SD slot A from slot 7, then a 6502 program calls the card's ProDOS
//     driver ($CnFF) to STATUS, WRITE, READ back and WRITE to a protected
//     image — once on the card's EPROM (roms/dan2_eprom.bin, the LLE
//     reference, when present) and once on POM2's page. Same results.

#include "TestTempPath.h"
#include "Dan2Card.h"
#include "M6502.h"
#include "Memory.h"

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

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    ++g_fail; } } while (0)

constexpr int64_t kSecond = 1'022'727;

std::vector<uint8_t> slurp(const std::string& p)
{
    std::ifstream f(p, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
}

void send(Dan2Card& c, std::initializer_list<uint8_t> bytes)
{
    for (uint8_t b : bytes) c.deviceSelectWrite(0, b);
}

void testProtocol()
{
    Dan2Card c(7);
    CHECK(!c.romLayoutError());
    // The ID bytes and the ProDOS tail.
    CHECK(c.slotRomRead(0x01) == 0x20 && c.slotRomRead(0x03) == 0x00
          && c.slotRomRead(0x05) == 0x03 && c.slotRomRead(0x07) == 0x3C);
    CHECK(c.slotRomRead(0xFC) == 0 && c.slotRomRead(0xFD) == 0 && c.slotRomRead(0xFE) == 0xB7);
    CHECK(c.deviceSelectRead(2) == 0x80 && "/OBF high, nothing waiting");
    // [B] FN2969 rev. 11 p. 4: the control word reads back, $9B after RESET.
    CHECK(c.deviceSelectRead(3) == 0x9B);
    // The sync probe answers $27.
    send(c, { 0xAC, 0xFF });
    CHECK(c.deviceSelectRead(2) == 0xA0);
    CHECK(c.deviceSelectRead(0) == 0x27);
    // Empty bay: STATUS, WRITE and FORMAT use do_status ($27).
    // READ obtains its error from vol_read_block ($28).
    for (uint8_t cmd : {0, 1, 2, 3}) {
        send(c, {0xAC, cmd, 0x70, 0, 8, 0, 0});
        CHECK(c.deviceSelectRead(2) == 0xA0);
        CHECK(c.deviceSelectRead(0) == (cmd == 1 ? 0x28 : 0x27));
        CHECK(c.deviceSelectRead(2) == 0x80);
    }
    // A mode set clears PC0. Verify the page on the slot bus, and that
    // polling IBF returns the low output bits without consuming the reply.
    std::vector<uint8_t> eprom(512);
    eprom[256] = 0xCC;
    CHECK(c.loadEprom(eprom));
    c.deviceSelectWrite(3, 0xFA);
    c.deviceSelectWrite(3, 0x01);
    c.deviceSelectWrite(3, 0x05);              // set PC2 as well
    CHECK(c.slotRomRead(0) == 0xCC);
    send(c, {0xAC, 0xFF});
    CHECK(c.deviceSelectRead(2) == 0xA5);
    CHECK(c.deviceSelectRead(0) == 0x27);
    CHECK(c.deviceSelectRead(2) == 0x85);
    c.deviceSelectWrite(3, 0x00);              // reset just PC0
    CHECK(c.deviceSelectRead(2) == 0x84);
    c.deviceSelectWrite(3, 0x01);
    c.deviceSelectWrite(3, 0xFA);
    CHECK(c.deviceSelectRead(2) == 0x80 && c.slotRomRead(0) == 0);
    // [B] FN2969 rev. 11, fig. 16 (p. 14): in mode 2, port C reads INTE1 on
    // D6 and INTE2 on D4, the flags the PC6 and PC4 bit set/reset words set.
    c.deviceSelectWrite(3, 0x0D);              // set INTE1 (PC6)
    c.deviceSelectWrite(3, 0x09);              // set INTE2 (PC4)
    // INTRA (D3) = INTE1 AND PC7 OR INTE2 AND PC5 (p. 12, figs. 12 and 13).
    CHECK(c.deviceSelectRead(2) == 0xD8);
    c.deviceSelectWrite(3, 0x0C);              // reset INTE1
    CHECK(c.deviceSelectRead(2) == 0x90);
    send(c, {0xAC, 0xFF});                     // a reply byte: IBF, so INTRA
    CHECK(c.deviceSelectRead(2) == 0xB8);
    CHECK(c.deviceSelectRead(0) == 0x27 && c.deviceSelectRead(2) == 0x90);
    CHECK(c.deviceSelectRead(3) == 0xFA);      // a bit word is not a mode word
    {
        std::vector<uint8_t> rec;
        c.appendSnapshotState(rec);
        CHECK(rec[5] == 0);      // an older POM2 reads any other value as "in a command"
        Dan2Card r(7);
        CHECK(r.restoreRuntime(rec.data(), rec.size()) && r.deviceSelectRead(3) == 0xFA);
        r.onReset();
        CHECK(r.deviceSelectRead(3) == 0x9B);
    }
    c.deviceSelectWrite(3, 0xFA);              // a mode set clears them
    CHECK(c.deviceSelectRead(2) == 0x80);

    // An opcode the firmware does not have is refused at once.
    for (const uint8_t opcode : {0x0C, 0x11}) {
        send(c, {0xAC, opcode});
        CHECK((c.deviceSelectRead(2) & 0x20) && c.deviceSelectRead(0) == 0x27);
        CHECK(c.deviceSelectRead(2) == 0x80);
    }

    // VERSION takes no ProDOS parameters. Check every byte up to IBF falling.
    send(c, {0xAC, 0x0B});
    for (uint8_t value : {0, 3, 4, 2, 3, 0xC0}) {
        CHECK(c.deviceSelectRead(2) & 0x20);
        CHECK(c.deviceSelectRead(0) == value);
    }
    for (int i = 5; i < 512; ++i) {
        CHECK(c.deviceSelectRead(2) & 0x20);
        CHECK(c.deviceSelectRead(0) == 0);
    }
    CHECK(c.deviceSelectRead(2) == 0x80);

    // do_set_volume and do_get_volume have three distinct reply shapes.
    for (uint8_t cmd : {4, 5, 6, 7, 8, 9}) {
        send(c, {0xAC, cmd, 0x70, 0, 8, 1, 1});
        CHECK(c.deviceSelectRead(2) & 0x20);
        CHECK(c.deviceSelectRead(0) == 0);
        if (cmd != 4 && cmd != 8) {
            for (int i = 0; i < 512; ++i) {
                CHECK(c.deviceSelectRead(2) & 0x20);
                CHECK(c.deviceSelectRead(0) == ((cmd == 5 || cmd == 9) && i < 2 ? 1 : 0));
            }
        }
        CHECK(c.deviceSelectRead(2) == 0x80);
    }
    // A reply in flight survives a snapshot round-trip.
    send(c, { 0xAC, 0xFF });
    c.deviceSelectWrite(3, 0x01);
    std::vector<uint8_t> blob;
    c.appendSnapshotState(blob);
    Dan2Card d(7);
    d.loadSnapshotState(blob.data(), blob.size());
    CHECK(d.romPage() == 1);
    CHECK(d.deviceSelectRead(0) == 0x27);
    c.onReset();
    CHECK(c.romPage() == 0 && c.deviceSelectRead(2) == 0x80);

    // Replies nobody reads do not pile up without bound (bug hunt
    // 2026-12-08): the record stays loadable and under a session's 4096.
    for (bool syncProbe : {false, true}) {
        Dan2Card q(7);
        for (int i = 0; i < 20000; ++i) {
            if (syncProbe) send(q, {0xAC, 0xFF});
            else send(q, {0xAC, 0x00, 0x70, 0x00, 0x08, 0x00, 0x00});
        }
        std::vector<uint8_t> big;
        q.appendSnapshotState(big);
        CHECK(big.size() <= 4096);
        Dan2Card r(7);
        r.loadSnapshotState(big.data(), big.size());
        std::vector<uint8_t> again;
        r.appendSnapshotState(again);
        CHECK(again == big);
        CHECK(q.deviceSelectRead(0) == 0x27);        // still a reply to read
    }
    // A record that says "collecting, 6 bytes in" or "write in flight, 512
    // bytes in" names a state the card cannot be in: refused, not loaded
    // (it wedged the parser, every later byte growing a vector).
    {
        Dan2Card fresh(7);
        std::vector<uint8_t> good;
        fresh.appendSnapshotState(good);
        std::vector<uint8_t> bad = good;
        bad[5] = 1; bad[6] = 6;                      // inCommand, n = 6
        Dan2Card t(7);
        t.deviceSelectWrite(3, 0x01);                // a mark the load would erase
        t.loadSnapshotState(bad.data(), bad.size());
        CHECK(t.romPage() == 1);
        bad = good;
        bad[13] = 1;                                 // write unit 0 in flight…
        bad[16] = 0x00; bad[17] = 0x02;              // …with 512 bytes
        bad.insert(bad.begin() + 18, 512, 0xEE);
        t.loadSnapshotState(bad.data(), bad.size());
        CHECK(t.romPage() == 1);
        bad = good;
        bad[16] = 1;                                 // bytes with no write in flight
        bad.insert(bad.begin() + 18, 1, 0xEE);
        t.loadSnapshotState(bad.data(), bad.size());
        CHECK(t.romPage() == 1);
        t.loadSnapshotState(good.data(), good.size());
        CHECK(t.romPage() == 0);                     // the honest record loads
    }
}

struct DriverResults {
    bool booted = false;
    uint8_t statusA = 0xEE, statusP = 0, writeA = 0xEE, writeP = 0, readA = 0xEE, readP = 0;
    uint8_t protA = 0xEE, protP = 0;
    bool readBack = false;
    int foreign = 0;     // DEVLST units of another slot whose driver is the card's
};

// One //e enhanced, the card in slot 7, `image` copied into SD slot A.
DriverResults runMachine(const std::string& rom, const std::string& image, bool eprom)
{
    DriverResults r;
    const fs::path tmp = pom2test::tempDir() / (eprom ? "pom2_dan2_eprom.po" : "pom2_dan2_pom2.po");
    std::error_code ec;
    fs::copy_file(image, tmp, fs::copy_options::overwrite_existing, ec);
    if (ec) { std::fprintf(stderr, "FAIL: copy %s\n", image.c_str()); ++g_fail; return r; }
    fs::permissions(tmp, fs::perms::owner_write, fs::perm_options::add, ec);

    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    auto card = std::make_unique<Dan2Card>(7);
    if (eprom) CHECK(card->loadEprom(slurp(Dan2Card::kEpromPath)));
    std::string err;
    if (!mem.loadAppleIIRom(rom.c_str()) || !card->mountBay(0, tmp.string(), err)) {
        std::fprintf(stderr, "FAIL: machine setup %s\n", err.c_str());
        ++g_fail;
        return r;
    }
    Dan2Card* dan = card.get();
    mem.slotBus().plug(7, std::move(card));
    cpu.hardReset();
    mem.slotBus().reset();
    auto run = [&](int64_t cycles) { for (int64_t t = 0; t < cycles;) t += cpu.run(4096); };

    // ProDOS up: the MLI entry at $BF00 and slot 7 drive 1 in DEVLST.
    run(8 * kSecond);
    bool inList = false;
    for (int i = 0; i <= mem.memRead(0xBF31) && i < 14; ++i)
        if ((mem.memRead(uint16_t(0xBF32 + i)) & 0xF0) == 0x70) inList = true;
    r.booted = mem.memRead(0xBF00) == 0x4C && inList;
    if (!r.booted) return r;
    // $CnFE = $B7 says four volumes (bits 5-4). ProDOS 2.x installs the
    // third and fourth under another slot's unit number, with the card's own
    // driver ($BF10 + unit / 8, the DEVADR vector).
    for (int i = 0; i <= mem.memRead(0xBF31) && i < 14; ++i) {
        const uint8_t unit = mem.memRead(uint16_t(0xBF32 + i));
        const uint16_t vec = uint16_t(0xBF10 + ((unit >> 3) & 0x1E));
        const uint16_t drv = uint16_t(mem.memRead(vec) | mem.memRead(uint16_t(vec + 1)) << 8);
        std::printf("  DEVLST %02X -> $%04X\n", unit, drv);
        if ((unit & 0x70) != 0x70 && (drv >> 8) == 0xC7) ++r.foreign;
    }

    // A driver call at $0300: parameters $42-$47, JSR $C7xx, A and P kept.
    const uint8_t entry = dan->slotRomRead(0xFF);
    auto call = [&](uint8_t cmd, uint16_t buf, uint16_t block, uint8_t& a, uint8_t& p) {
        const uint8_t prog[] = {
            0xA9, cmd, 0x85, 0x42, 0xA9, 0x70, 0x85, 0x43,
            0xA9, uint8_t(buf), 0x85, 0x44, 0xA9, uint8_t(buf >> 8), 0x85, 0x45,
            0xA9, uint8_t(block), 0x85, 0x46, 0xA9, uint8_t(block >> 8), 0x85, 0x47,
            0x20, entry, 0xC7,                       // JSR $C7xx
            0x8D, 0xF0, 0x03, 0x08, 0x68, 0x8D, 0xF1, 0x03,
            0x4C, 0x23, 0x03 };                      // JMP * ($0323)
        for (std::size_t i = 0; i < sizeof prog; ++i) mem.memWrite(uint16_t(0x0300 + i), prog[i]);
        // Taken over at a keyboard wait inside the //e's 80-column firmware,
        // which runs with INTCXROM on: give $C700 back to the card first.
        mem.memWrite(0xC006, 0);
        cpu.setProgramCounter(0x0300);
        for (int64_t t = 0; t < kSecond && cpu.getProgramCounter() != 0x0323;) t += cpu.run(64);
        a = mem.memRead(0x03F0);
        p = uint8_t(mem.memRead(0x03F1) & 0x01);     // carry
    };
    const uint16_t block = uint16_t(dan->backing(0).blockCount() - 1);
    call(0, 0x2000, 0, r.statusA, r.statusP);
    for (int i = 0; i < 512; ++i) mem.memWrite(uint16_t(0x2000 + i), uint8_t(i * 7 + 3));
    call(2, 0x2000, block, r.writeA, r.writeP);
    for (int i = 0; i < 512; ++i) mem.memWrite(uint16_t(0x4000 + i), 0);
    call(1, 0x4000, block, r.readA, r.readP);
    std::vector<uint8_t> onCard(512);
    dan->backing(0).readBlock(block, onCard.data());
    r.readBack = true;
    for (int i = 0; i < 512; ++i)
        if (mem.memRead(uint16_t(0x4000 + i)) != uint8_t(i * 7 + 3) || onCard[i] != uint8_t(i * 7 + 3))
            r.readBack = false;
    dan->setBayHostWriteProtected(0, true);
    call(2, 0x2000, block, r.protA, r.protP);
    dan->ejectBay(0);
    fs::remove(tmp, ec);
    return r;
}

void report(const char* what, const DriverResults& r)
{
    std::printf("  %-6s booted=%d status=%02X/%d write=%02X/%d read=%02X/%d back=%d protected=%02X/%d foreign=%d\n",
                what, r.booted, r.statusA, r.statusP, r.writeA, r.writeP, r.readA, r.readP,
                r.readBack, r.protA, r.protP, r.foreign);
}

} // namespace

// Another disk put in while the driver streams a block into the old one: the
// whole block, the old disk's first part included, used to land on the new.
void testSwapInTheMiddleOfAWrite()
{
    Dan2Card c(7);
    std::string err;
    const auto image = [](const char* name, uint8_t fill) {
        const fs::path p = pom2test::tempDir() / name;
        std::ofstream f(p, std::ios::binary);
        const std::string bytes(280 * 512, static_cast<char>(fill));
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return p;
    };
    const fs::path a = image("pom2_dan2_swap_a.po", 0x22), b = image("pom2_dan2_swap_b.po", 0x33);
    CHECK(c.mountBay(0, a.string(), err));
    send(c, {0xAC, 2, 0x70, 0, 0, 7, 0});
    (void)c.deviceSelectRead(0);
    for (int i = 0; i < 300; ++i) c.deviceSelectWrite(0, 0xEE);
    CHECK(c.ejectBay(0) && c.mountBay(0, b.string(), err));
    for (int i = 300; i < 512; ++i) c.deviceSelectWrite(0, 0xEE);
    CHECK(!c.backing(0).hasUnsavedChanges());
    uint8_t block[512];
    CHECK(c.backing(0).readBlock(7, block) && block[0] == 0x33 && block[511] == 0x33);
    CHECK(c.ejectBay(0));
    fs::remove(a);
    fs::remove(b);
}

int main()
{
    if (!fs::is_regular_file("roms/apple2e.rom")) {
        std::printf("dan2_card: SKIP (roms/apple2e.rom not found)\n");
        return 77;
    }
    testProtocol();
    testSwapInTheMiddleOfAWrite();
    const std::string image = "disks_5.4/dsk/ProDOS_2_4_3.po";
    if (fs::is_regular_file(image)) {
        const DriverResults own = runMachine("roms/apple2e.rom", image, false);
        report("POM2", own);
        CHECK(own.booted);
        CHECK(own.statusA == 0 && own.statusP == 0);
        CHECK(own.writeA == 0 && own.writeP == 0);
        CHECK(own.readA == 0 && own.readP == 0 && own.readBack);
        CHECK(own.protA == 0x2B && own.protP == 1);
        // $CnFE = $B7 claims four volumes, yet ProDOS 2.4.3 lists only slot 7
        // drives 1 and 2 (run 2026-12-22). Were a ProDOS to install the other
        // two under another slot's number, the card would be called with a
        // unit it serves no image for, and should answer $28.
        CHECK(own.foreign == 0);
        if (fs::is_regular_file(Dan2Card::kEpromPath)) {
            const DriverResults ref = runMachine("roms/apple2e.rom", image, true);
            report("EPROM", ref);
            CHECK(ref.booted);
            CHECK(ref.statusP == own.statusP && ref.writeA == own.writeA && ref.writeP == own.writeP);
            CHECK(ref.readA == own.readA && ref.readP == own.readP && ref.readBack == own.readBack);
            CHECK(ref.protA == own.protA && ref.protP == own.protP);
        } else {
            std::printf("  (no %s: POM2's page only)\n", Dan2Card::kEpromPath);
        }
    } else {
        std::printf("  (no %s: protocol only)\n", image.c_str());
    }
    std::printf("dan2_card: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}

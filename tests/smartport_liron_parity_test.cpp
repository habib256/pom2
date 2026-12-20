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

// The HLE SmartPortCard answers SmartPort calls the way the real Liron
// firmware (roms/liron.rom, the //c's Protocol Converter) does in front of
// a UniDisk 3.5. The oracle is that firmware itself, run by LironCard over
// the SmartPort bus to POM2's UniDisk responder (SmartPortBusDevice): the
// same calls go to both cards and A, the carry and the returned bytes must
// agree. Apple's reference is the Apple IIc Technical Reference "Calls to
// the Protocol Converter" (Brutal Deluxe scan, iwm_protocolconverter.pdf).
//
// Needs roms/apple2e.rom and roms/liron.rom (exit 77 without them).

#include "LironCard.h"
#include "M6502.h"
#include "Memory.h"
#include "ResourcePaths.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"
#include "TestTempPath.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int      kSlot     = 5;
constexpr uint16_t kCallSite = 0x0300;
constexpr uint16_t kPlist    = 0x0380;
constexpr uint16_t kBuf      = 0x2000;
constexpr uint16_t kCtl      = 0x2100;   // an empty CONTROL list: count 0

int g_failures = 0;

struct Call {
    const char*          what;
    uint8_t              cmd;
    std::vector<uint8_t> plist;
    int                  resultBytes;   // bytes of kBuf to compare
};

// Where the HLE card differs from the firmware on purpose. Each is pinned on
// both sides, so a change to either is seen.
//  * STATUS unit 0, byte 1: the Liron answers $00; the card answers $40,
//    "no interrupt pending" (TN SmartPort #2), so that an interrupt handler
//    polling the chain does not take the card for an interrupting one.
//  * INIT on a unit other than 0 is no call a program makes (the manual
//    gives unit $00 only). The firmware sends it to the drive and reports
//    the drive's answer — $7F from POM2's bus responder, which says "last
//    in chain"; the card answers $28.
//  * That INIT re-runs the firmware's chain scan, so after it the Liron's
//    bay 1 — emptied after the first scan — is no drive any more (an empty
//    bay takes no chain number, 2026-12-02): "INIT unit 2" then answers $28
//    from the firmware's own count check, the HLE card's answer, and is
//    compared as an agreement. The empty unit's DIB is asked BEFORE it.
bool knownDivergence(const char* what)
{
    const std::string w = what;
    return w == "STATUS unit 0 code 0" || w == "INIT unit 1";
}

struct Result {
    uint8_t              a = 0xEE;
    bool                 carry = false;
    bool                 returned = false;
    std::vector<uint8_t> bytes;
};

struct Machine {
    Memory mem;
    M6502  cpu{&mem};
    Machine() { mem.setCpu(&cpu); }
};

Result spCall(Machine& m, const Call& c, uint8_t startP = 0x24, uint16_t site = kCallSite)
{
    for (int i = 0; i < 0x40; ++i) m.mem.memWrite(static_cast<uint16_t>(kBuf + i), 0xA5);
    uint16_t p = kPlist;
    for (uint8_t b : c.plist) m.mem.memWrite(p++, b);
    m.mem.memWrite(0x0010, 0x00);
    p = site;
    auto w = [&](uint8_t v) { m.mem.memWrite(p++, v); };
    w(0x20); w(0x0D); w(0xC0 + kSlot);          // JSR $C50D (SmartPort entry)
    w(c.cmd); w(kPlist & 0xFF); w(kPlist >> 8);
    w(0x08);                                    // PHP
    w(0x85); w(0x11);                           // STA $11
    w(0x68); w(0x85); w(0x12);                  // PLA / STA $12
    w(0xA9); w(0x77); w(0x85); w(0x10);         // LDA #$77 / STA $10
    const uint16_t park = p;
    w(0x4C); w(park & 0xFF); w(park >> 8);
    m.cpu.setAccumulator(0xEE);
    m.cpu.setStatusRegister(startP);
    m.cpu.setStackPointer(0xF0);
    m.cpu.setProgramCounter(site);
    for (int i = 0; i < 400 && m.cpu.getProgramCounter() != park; ++i) m.cpu.run(10000);
    Result r;
    r.returned = m.mem.memRead(0x10) == 0x77;
    r.a        = m.mem.memRead(0x11);
    r.carry    = (m.mem.memRead(0x12) & 0x01) != 0;
    for (int i = 0; i < c.resultBytes; ++i)
        r.bytes.push_back(m.mem.memRead(static_cast<uint16_t>(kBuf + i)));
    return r;
}

std::string hex(const Result& r)
{
    std::string s;
    char b[8];
    std::snprintf(b, sizeof b, "A=%02X ", r.a);
    s += b;
    s += r.carry ? "C " : "c ";
    if (!r.returned) s += "(no return) ";
    for (uint8_t v : r.bytes) { std::snprintf(b, sizeof b, "%02X", v); s += b; }
    return s;
}

std::string writeImage()
{
    const fs::path p = pom2test::tempPath("smartport_liron_parity_800k.po");
    std::vector<char> img(1600u * 512u);
    for (size_t b = 0; b < 1600; ++b)
        std::memset(img.data() + b * 512, static_cast<int>(b & 0xFF), 512);
    std::ofstream(p, std::ios::binary).write(img.data(), static_cast<std::streamsize>(img.size()));
    return p.string();
}

bool loadIIe(Machine& m, const std::string& rom)
{
    m.mem.setIIEMode(true);
    m.mem.clearRam();
    m.mem.resetSoftSwitches();
    if (!m.mem.loadAppleIIRom(rom.c_str())) return false;
    m.cpu.setCpuMode(M6502::CpuMode::CMOS);
    m.cpu.hardReset();
    return true;
}

}  // namespace

int main()
{
    const std::string rom   = pom2::findResource("roms/apple2e.rom");
    const std::string liron = pom2::findResource("roms/liron.rom");
    if (rom.empty() || liron.empty()) {
        std::printf("SKIP smartport_liron_parity: needs roms/apple2e.rom and roms/liron.rom\n");
        return 77;
    }
    const std::string image = writeImage();
    // Both 800K images are removed on every exit path (a test leaves no file
    // behind: TestTempPath names them per process, so they would pile up).
    const std::string second = pom2test::tempPath("smartport_liron_parity_bay1.po");
    struct RemoveOnExit {
        std::vector<std::string> paths;
        ~RemoveOnExit() { std::error_code ec; for (const auto& p : paths) fs::remove(p, ec); }
    } removeOnExit{ { image, second } };

    // The HLE card, two units, a disk in unit 1.
    Machine hle;
    if (!loadIIe(hle, rom)) { std::printf("FAIL: //e ROM\n"); return 1; }
    {
        auto card = std::make_unique<pom2::SmartPortCard>(kSlot);
        card->setUnitCount(2);
        auto unit = std::make_unique<pom2::SmartPort35Unit>();
        if (!unit->loadImage(image)) { std::printf("FAIL: HLE mount\n"); return 1; }
        card->setUnit(0, std::move(unit));
        // Unit 2 is a drive with no disk, as the Liron's second bay is.
        card->setUnit(1, std::make_unique<pom2::SmartPort35Unit>());
        hle.mem.slotBus().plug(kSlot, std::move(card));
    }

    // The real firmware, two units, a disk in unit 1.
    //
    // A Liron bay with no disk is NO drive at the INIT scan (2026-12-02,
    // LironCard.h `ImageUnit::joinsChainAtInit`), so the Liron's "drive with
    // no disk" is made the way a real one is: a disk in bay 1 when the
    // firmware numbers the chain, ejected after. It keeps its number and
    // answers offline until the next bus reset — the HLE card's empty
    // SmartPort35Unit above. The first call below is the one that INITs.
    Machine real;
    if (!loadIIe(real, rom)) { std::printf("FAIL: //e ROM\n"); return 1; }
    std::filesystem::copy_file(image, second, std::filesystem::copy_options::overwrite_existing);
    pom2::LironCard* realLiron = nullptr;
    {
        auto card = std::make_unique<pom2::LironCard>(kSlot);
        if (!card->romLoaded()) { std::printf("FAIL: Liron ROM: %s\n", card->lastError().c_str()); return 1; }
        card->setUnitCount(2);
        std::string err;
        if (!card->mountBay(0, image, err)) { std::printf("FAIL: Liron mount: %s\n", err.c_str()); return 1; }
        if (!card->mountBay(1, second, err)) { std::printf("FAIL: Liron mount bay 1: %s\n", err.c_str()); return 1; }
        realLiron = card.get();
        real.mem.slotBus().plug(kSlot, std::move(card));
    }

    const uint8_t lo = kBuf & 0xFF, hi = kBuf >> 8;
    const uint8_t clo = kCtl & 0xFF, chi = kCtl >> 8;
    {
        const Result init = spCall(real, { "STATUS unit 0 (INIT)", 0x00, {3, 0, lo, hi, 0x00}, 8 });
        if (!init.returned || init.carry || init.bytes.empty() || init.bytes[0] != 2) {
            std::printf("FAIL: the Liron's first call did not number two drives (%s)\n", hex(init).c_str());
            return 1;
        }
        if (!realLiron->ejectBay(1) || realLiron->bayInfo(1).loaded) {
            std::printf("FAIL: eject bay 1\n");
            return 1;
        }
    }
    const std::vector<Call> calls = {
        { "STATUS unit 0 code 0",        0x00, {3, 0, lo, hi, 0x00}, 8 },
        { "STATUS unit 1 code 0",        0x00, {3, 1, lo, hi, 0x00}, 4 },
        { "STATUS unit 1 code 1 (DCB)",  0x00, {3, 1, lo, hi, 0x01}, 0 },
        { "STATUS unit 1 code 2",        0x00, {3, 1, lo, hi, 0x02}, 0 },
        { "STATUS unit 1 code 3 (DIB)",  0x00, {3, 1, lo, hi, 0x03}, 25 },
        { "STATUS unit 1 code 5",        0x00, {3, 1, lo, hi, 0x05}, 8 },
        { "STATUS unit 0 code 3",        0x00, {3, 0, lo, hi, 0x03}, 0 },
        { "STATUS unit 2 code 5",        0x00, {3, 2, lo, hi, 0x05}, 8 },
        { "STATUS unit 2 (empty)",       0x00, {3, 2, lo, hi, 0x00}, 4 },
        { "STATUS unit 2 code 3 (DIB)",  0x00, {3, 2, lo, hi, 0x03}, 25 },
        { "STATUS unit 9 (none)",        0x00, {3, 9, lo, hi, 0x00}, 0 },
        { "STATUS bad pcount",           0x00, {2, 1, lo, hi, 0x00}, 0 },
        { "READ unit 1 block 2",         0x01, {3, 1, lo, hi, 2, 0, 0}, 4 },
        { "READ unit 0",                 0x01, {3, 0, lo, hi, 2, 0, 0}, 0 },
        { "READ unit 1 block 1600",      0x01, {3, 1, lo, hi, 0x40, 0x06, 0}, 0 },
        { "READ unit 2 (empty)",         0x01, {3, 2, lo, hi, 2, 0, 0}, 0 },
        { "WRITE unit 0",                0x02, {3, 0, lo, hi, 2, 0, 0}, 0 },
        { "FORMAT unit 0",               0x03, {1, 0}, 0 },
        { "CONTROL unit 0 code 0",       0x04, {3, 0, clo, chi, 0x00}, 0 },
        { "CONTROL unit 0 code 1",       0x04, {3, 0, clo, chi, 0x01}, 0 },
        { "CONTROL unit 1 code 0",       0x04, {3, 1, clo, chi, 0x00}, 0 },
        { "CONTROL unit 1 code 1 (DCB)", 0x04, {3, 1, clo, chi, 0x01}, 0 },
        { "INIT unit 0",                 0x05, {1, 0}, 0 },
        { "INIT unit 1",                 0x05, {1, 1}, 0 },
        { "OPEN unit 1",                 0x06, {1, 1}, 0 },
        { "CLOSE unit 1",                0x07, {1, 1}, 0 },
        { "READ $08 unit 1",             0x08, {4, 1, lo, hi, 0x0C, 0x02, 2, 0, 0}, 4 },
        { "WRITE $09 unit 1",            0x09, {4, 1, lo, hi, 0x0C, 0x02, 2, 0, 0}, 0 },
        { "command $0A",                 0x0A, {3, 1, lo, hi, 0x00}, 0 },
        { "STATUS pcount 0",             0x00, {0, 1, lo, hi, 0x00}, 0 },
        { "STATUS pcount 9",             0x00, {9, 1, lo, hi, 0x00}, 0 },
        { "READ pcount 2",               0x01, {2, 1, lo, hi, 2, 0, 0}, 0 },
        { "STATUS unit 1 code 4",        0x00, {3, 1, lo, hi, 0x04}, 0 },
        { "STATUS unit 1 code 6",        0x00, {3, 1, lo, hi, 0x06}, 0 },
        { "CONTROL unit 0 code 4",       0x04, {3, 0, clo, chi, 0x04}, 0 },
        { "CONTROL unit 1 code 2",       0x04, {3, 1, clo, chi, 0x02}, 0 },
        { "CONTROL unit 1 code 3",       0x04, {3, 1, clo, chi, 0x03}, 0 },
        { "CONTROL unit 1 code 9",       0x04, {3, 1, clo, chi, 0x09}, 0 },
        { "CONTROL unit 9",              0x04, {3, 9, clo, chi, 0x00}, 0 },
        { "INIT unit 2",                 0x05, {1, 2}, 0 },
        { "OPEN unit 0",                 0x06, {1, 0}, 0 },
        { "FORMAT unit 1",               0x03, {1, 1}, 0 },
        { "command $0A unit 0",          0x0A, {3, 0, lo, hi, 0x00}, 0 },
        { "CONTROL unit 1 code 5",       0x04, {3, 1, clo, chi, 0x05}, 0 },
        { "CONTROL unit 1 code 7",       0x04, {3, 1, clo, chi, 0x07}, 0 },
        // Unit 0 with a wrong parameter count (bug hunt 2026-12-09).
        { "STATUS unit 0 pcount 2",      0x00, {2, 0, lo, hi, 0x00}, 8 },
        { "READ unit 0 pcount 2",        0x01, {2, 0, lo, hi, 2, 0, 0}, 0 },
        { "INIT unit 0 pcount 3",        0x05, {3, 0}, 0 },
    };
    for (Machine* m : { &hle, &real }) {
        m->mem.memWrite(kCtl, 0);
        m->mem.memWrite(kCtl + 1, 0);
    }

    // The slot card answers block services. The Liron bay additionally runs
    // an optional real UniDisk processor, which accepts a DOWNLOAD to its RAM.
    pom2::Disk35Image blank;
    auto processorProbe = std::make_unique<pom2::UniDiskProcessor>(blank);
    const bool driveFirmware = processorProbe->start();
    for (const Call& c : calls) {
        // Supply the address and full little-endian length. Other parity
        // calls reuse this guest RAM as their block I/O buffer.
        if (driveFirmware && std::string(c.what) == "CONTROL unit 1 code 7") {
            real.mem.memWrite(kCtl, 2);
            real.mem.memWrite(kCtl+1, 0);
            real.mem.memWrite(kCtl+2, 0);
            real.mem.memWrite(kCtl+3, 3);
            const auto address = spCall(real, {"download address", 4, {3, 1, clo, chi, 6}, 0});
            if (!address.returned || address.carry) return 1;
            real.mem.memWrite(kCtl, 1);
            real.mem.memWrite(kCtl+2, 0x60);
        }
        const Result h = spCall(hle, c);
        const Result r = spCall(real, c);
        if (c.cmd == 0 && c.plist.size() == 5 && c.plist.back() == 5 &&
            (r.carry || r.bytes != std::vector<uint8_t>{0,0,0,0,0,0,0,0xff})) {
            std::printf("FAIL: UniDisk idle status differs from SPCOMPARE\n");
            ++g_failures;
        }
        const bool same = h.a == r.a && h.carry == r.carry && h.bytes == r.bytes;
        const bool download = std::string(c.what) == "CONTROL unit 1 code 7";
        const bool known = knownDivergence(c.what) || (download && driveFirmware);
        std::printf("%-28s  real %-60s  hle %s%s\n", c.what, hex(r).c_str(),
                    hex(h).c_str(), same ? "" : known ? "   (known)" : "   <-- DIFF");
        if (!r.returned || !h.returned) {
            std::printf("FAIL: %s did not return\n", c.what);
            ++g_failures;
        } else if (download) {
            if (!h.carry || h.a != 0x21 ||
                (driveFirmware ? (r.carry || r.a != 0) : (!r.carry || r.a != 0x21))) {
                std::printf("FAIL: unexpected UniDisk DOWNLOAD result\n");
                ++g_failures;
            }
        } else if (known) {
            const std::string w = c.what;
            const bool pinned = w == "STATUS unit 0 code 0"
                ? (r.bytes == std::vector<uint8_t>{2, 0x00, 0, 0, 0, 0, 0, 0} &&
                   h.bytes == std::vector<uint8_t>{2, 0x40, 0, 0, 0, 0, 0, 0} &&
                   !r.carry && !h.carry)
                : (r.carry && r.a == 0x7F && h.carry && h.a == 0x28);
            if (!pinned) {
                std::printf("FAIL: %s moved from its pinned divergence\n", c.what);
                ++g_failures;
            }
        } else if (!same) {
            ++g_failures;
        }
    }
    // A call made in DECIMAL mode from a return address whose +3 differs in
    // BCD ($0307 + 3): both firmwares CLD before the ADC (the Liron at
    // $CBE6) and give the caller's D back (bug hunt 2026-12-09).
    {
        const Call dec{ "STATUS unit 1 code 0 (D set)", 0x00, {3, 1, lo, hi, 0x00}, 4 };
        const Result h = spCall(hle, dec, 0x2C, 0x0305);
        const Result r = spCall(real, dec, 0x2C, 0x0305);
        std::printf("%-28s  real %-60s  hle %s\n", dec.what, hex(r).c_str(), hex(h).c_str());
        if (!r.returned || !h.returned || h.a != r.a || h.carry != r.carry || h.bytes != r.bytes) {
            std::printf("FAIL: a decimal-mode call\n");
            ++g_failures;
        }
    }
    // ── A bay with NO UNIT OBJECT is no device, for EVERY command ────────
    // The two cards above both model bay 1 as a DRIVE WITH NO DISK. The other
    // state — a unit number inside `unitCount_` whose bay holds no unit object
    // at all — is the fresh-install one: a SmartPortCard comes up with 8 bays
    // and `units_` all null, so a //e with one image mounted has units 2..8 in
    // range and empty. STATUS, READ, WRITE and FORMAT all answered $28 NO
    // DEVICE there; CONTROL answered $00 SUCCESS, so a chain enumerator
    // probing with CONTROL code $00 — the cheapest presence probe, and one
    // that needs no status buffer — was told those units exist and then got
    // $28 the moment it asked them anything.
    {
        Machine bare;
        if (!loadIIe(bare, rom)) { std::printf("FAIL: //e ROM\n"); return 1; }
        auto card = std::make_unique<pom2::SmartPortCard>(kSlot);
        card->setUnitCount(2);                 // unit 2 in range, bay 1 null
        auto unit = std::make_unique<pom2::SmartPort35Unit>();
        if (!unit->loadImage(image)) { std::printf("FAIL: bare mount\n"); return 1; }
        card->setUnit(0, std::move(unit));
        bare.mem.slotBus().plug(kSlot, std::move(card));

        const Call status2{ "STATUS unit 2 (no bay)",  0x00, {3, 2, lo, hi, 0x00}, 0 };
        const Call control2{ "CONTROL unit 2 (no bay)", 0x04, {3, 2, clo, chi, 0x00}, 0 };
        const Result rs = spCall(bare, status2);
        const Result rc = spCall(bare, control2);
        std::printf("  %-26s %s\n", status2.what,  hex(rs).c_str());
        std::printf("  %-26s %s\n", control2.what, hex(rc).c_str());
        if (!rs.returned || !rc.returned) {
            std::printf("FAIL: a no-bay call did not return\n"); ++g_failures;
        }
        // The invariant: CONTROL agrees with its siblings.
        if (!(rs.carry && rs.a == 0x28)) {
            std::printf("FAIL: STATUS on a bayless unit is not $28\n"); ++g_failures;
        }
        if (!(rc.carry && rc.a == 0x28)) {
            std::printf("FAIL: CONTROL on a bayless unit is not $28 "
                        "(it reports the unit exists)\n");
            ++g_failures;
        }
        // Unit 1, which DOES have a bay, still succeeds — the fix must not
        // turn the whole command off.
        const Call control1{ "CONTROL unit 1 code 0", 0x04, {3, 1, clo, chi, 0x00}, 0 };
        const Result r1 = spCall(bare, control1);
        if (!(r1.returned && !r1.carry && r1.a == 0x00)) {
            std::printf("FAIL: CONTROL on a mounted unit stopped succeeding\n");
            ++g_failures;
        }
        // …and the controller does not count it: STATUS unit 0 said 2
        // devices, then unit 2 answered "no device" (bug hunt 2026-11-07).
        const Call status0{ "STATUS unit 0 (one drive)", 0x00, {3, 0, lo, hi, 0x00}, 8 };
        const Result r0 = spCall(bare, status0);
        if (!(r0.returned && !r0.carry && !r0.bytes.empty() && r0.bytes[0] == 1)) {
            std::printf("FAIL: STATUS unit 0 counts a bay with no drive (%s)\n",
                        hex(r0).c_str());
            ++g_failures;
        }

        // The Liron's bay with no disk is the same "no drive" (2026-12-02):
        // the real firmware's INIT finds one device, and unit 2 is refused
        // by the firmware's own count check ($CCD1) exactly as the HLE card
        // refuses its bayless unit.
        Machine bareReal;
        if (!loadIIe(bareReal, rom)) { std::printf("FAIL: //e ROM\n"); return 1; }
        auto liron2 = std::make_unique<pom2::LironCard>(kSlot);
        liron2->setUnitCount(2);
        std::string err;
        if (!liron2->mountBay(0, image, err)) { std::printf("FAIL: bare Liron mount: %s\n", err.c_str()); return 1; }
        bareReal.mem.slotBus().plug(kSlot, std::move(liron2));
        const Result l0 = spCall(bareReal, status0);
        const Result l2 = spCall(bareReal, status2);
        std::printf("  %-26s %s\n", "Liron STATUS unit 0", hex(l0).c_str());
        std::printf("  %-26s %s\n", "Liron STATUS unit 2", hex(l2).c_str());
        if (!(l0.returned && !l0.carry && !l0.bytes.empty() && l0.bytes[0] == 1)) {
            std::printf("FAIL: a Liron with one disk numbers more than one drive\n");
            ++g_failures;
        }
        if (!(l2.returned && l2.carry && l2.a == rs.a)) {
            std::printf("FAIL: the Liron's unit 2 (empty bay) is not refused as the HLE card's is\n");
            ++g_failures;
        }
    }

    // Ctrl-Reset keeps the Liron's chain numbers (2026-12-03). A disk in bay
    // 5 is unit 1; a disk put into bay 0 afterwards waits for the next scan.
    // RESET then: the firmware sends no INIT (it keeps its count), only the
    // READ for the unit 1 it holds — which must still reach bay 5. The reset
    // used to clear the numbers, the "count from 1 over the bays with a
    // disk" fallback then named bay 0, and a resident ProDOS read and wrote
    // the other disk.
    {
        const std::string other = pom2test::tempPath("smartport_liron_parity_other.po");
        removeOnExit.paths.push_back(other);
        {
            std::vector<char> img(1600u * 512u, 0x33);
            std::ofstream(other, std::ios::binary).write(img.data(), static_cast<std::streamsize>(img.size()));
        }
        Machine m;
        if (!loadIIe(m, rom)) return 1;
        auto c = std::make_unique<pom2::LironCard>(kSlot);
        pom2::LironCard* l = c.get();
        std::string err;
        const bool mounted = c->mountBay(5, image, err);
        if (mounted) m.mem.slotBus().plug(kSlot, std::move(c));
        const Call read1{ "READ unit 1 block 2", 0x01, {3, 1, lo, hi, 2, 0, 0}, 4 };
        const std::vector<uint8_t> bay5 = { 2, 2, 2, 2 };
        if (!mounted) {
            std::printf("FAIL: mount bay 5: %s\n", err.c_str()); ++g_failures;
        } else {
            const Result before = spCall(m, read1);
            const bool inserted = l->mountBay(0, other, err);
            const Result inserted1 = spCall(m, read1);
            m.mem.resetSoftSwitchesWarm();          // EmulationController::softReset's order
            m.mem.slotBus().reset();
            m.cpu.softReset();
            const Result after = spCall(m, read1);
            std::printf("  %-26s %s / %s / after Ctrl-Reset %s (unit 1 = bay %d)\n",
                        "Liron READ unit 1", hex(before).c_str(), hex(inserted1).c_str(),
                        hex(after).c_str(), l->busBayForChainNumber(1));
            if (!inserted || before.bytes != bay5 || inserted1.bytes != bay5) {
                std::printf("FAIL: unit 1 is not bay 5 before the reset\n"); ++g_failures;
            } else if (after.carry || after.bytes != bay5 || l->busBayForChainNumber(1) != 5) {
                std::printf("FAIL: after Ctrl-Reset unit 1 reached another bay's disk\n");
                ++g_failures;
            }
            // A power cycle is the drives powering up: no numbers left.
            m.mem.slotBus().reset(/*powerCycle=*/true);
            if (l->busBayForChainNumber(1) != 0) {
                std::printf("FAIL: a power cycle kept the chain numbers\n"); ++g_failures;
            }
        }
    }

    // Two independently numbered drives. An uploaded 65C02 routine reads
    // LAST on the gate array. Keep unit 1 physically present after EJECT,
    // address unit 2 through it and check the written sector after removal.
    if (driveFirmware) {
        Machine m;
        if (!loadIIe(m, rom)) return 1;
        auto card = std::make_unique<pom2::LironCard>(kSlot);
        auto* chain = card.get();
        std::string err;
        if (!card->mountBay(0, image, err) || !card->mountBay(1, second, err)) return 1;
        card->setBayWriteBack(1, true);
        m.mem.slotBus().plug(kSlot, std::move(card));
        auto control = [&](uint8_t unit, uint8_t code, const std::vector<uint8_t>& data) {
            m.mem.memWrite(kCtl, uint8_t(data.size()));
            m.mem.memWrite(kCtl + 1, 0);
            for (size_t i = 0; i < data.size(); ++i) m.mem.memWrite(kCtl + 2 + i, data[i]);
            const auto r = spCall(m, {"CONTROL", 4, {3, unit, clo, chi, code}, 0});
            return r.returned && !r.carry;
        };
        for (uint8_t unit : {1, 2}) {
            if (!control(unit, 6, {0, 3}) ||
                !control(unit, 7, {0xad, 0, 8, 0x29, 0x10, 0x60}) ||
                !control(unit, 5, {0, 0, 0, 0x20, 0, 3})) return 1;
            const auto r = spCall(m, {"drive registers", 0, {3, unit, lo, hi, 5}, 8});
            if (!r.returned || r.carry || r.bytes[3] != (unit == 2 ? 0x10 : 0)) return 1;   // A is byte 3
        }
        const auto original = spCall(m, {"original block", 1, {3, 1, lo, hi, 7, 0, 0}, 512});
        if (!original.returned || original.carry || original.bytes.size() != 512) return 1;
        if (!control(1, 4, {})) return 1;
        auto removed = chain->takeGuestEjectRequests();
        if (removed.size() != 1 || removed.front().bay != 0) return 1;
        const auto offline = spCall(m, {"offline first drive", 1, {3, 1, lo, hi, 7, 0, 0}, 0});
        if (!offline.returned || !offline.carry || offline.a != 0x2f) return 1;
        const auto replacementPath = pom2test::tempPath("liron-replacement.po");
        removeOnExit.paths.push_back(replacementPath);
        std::filesystem::copy_file(second, replacementPath);
        auto replacement = original.bytes;
        for (auto& value : replacement) value ^= 0xa5;
        {
            std::fstream fresh(replacementPath, std::ios::binary | std::ios::out | std::ios::in);
            fresh.seekp(7 * 512);
            if (!fresh.write(reinterpret_cast<const char*>(replacement.data()), 512)) return 1;
        }
        if (!chain->ejectBay(0) || !chain->mountBay(0, replacementPath, err)) return 1;
        const auto swapped = spCall(m, {"replacement block", 1, {3, 1, lo, hi, 7, 0, 0}, 512});
        if (!swapped.returned || swapped.carry || swapped.bytes != replacement) return 1;
        // spCall uses $2000 as its response buffer. Supply data at $3000.
        std::array<uint8_t, 512> expected{};
        for (size_t i = 0; i < expected.size(); ++i) {
            expected[i] = uint8_t(i ^ 0x95);
            m.mem.memWrite(0x3000+i, expected[i]);
        }
        const auto written = spCall(m, {"write second drive", 2, {3, 2, 0, 0x30, 7, 0, 0}, 0});
        if (!written.returned || written.carry || !control(2, 4, {})) return 1;
        removed = chain->takeGuestEjectRequests();
        if (removed.size() != 1 || removed.front().bay != 1 || !chain->ejectBay(1)) return 1;
        std::array<uint8_t, 512> actual{};
        std::ifstream saved(second, std::ios::binary);
        saved.seekg(7*512);
        if (!saved.read(reinterpret_cast<char*>(actual.data()), actual.size()) ||
            actual != expected) return 1;
    }

    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}

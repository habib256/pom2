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

// //c printer port → ImageWriter — regression test.
//
// The //c has no physical slots, so its built-in SSC printer port (slot 1,
// tap armed by default in plugSlotsFromSettings) is the ONLY route from a
// //c-class guest to the host ImageWriter. Nothing else can be plugged.
//
// The //c's built-in printer firmware is not the SSC card's synthetic
// `PR#n` ROM — on a //c, $C100 is internal ROM — and it gates every
// character on the 6551 status register, spinning until the masked value
// `status & (SR_DCD|SR_TDRE)` reads "carrier present, transmitter empty".
// SuperSerialCard reported DCD/DSR INACTIVE whenever no telnet client was
// attached, which is right for the modem port (MAME `mos6551.cpp:37-39`
// inits `m_dsr(1), m_dcd(1)`; AppleWin `SerialComms.cpp:864` returns
// ST_DSR|ST_DCD "when nothing is attached") but wrong at an armed printer
// tap: an ImageWriter cabled to the port IS a DCE sitting there, and a
// printer has no carrier to acquire. The guest hung inside the firmware on
// `PR#1`, and no byte ever reached the spool — on ALL THREE //c profiles,
// with no workaround, because no alternative card is pluggable.
//
// That is the regression this pins. It shipped between two dated entries:
// CHANGELOG 2026-07-28 ("The //c prints for real") was undone on
// 2026-07-30 by the DCD/DSR polarity correction — itself a legitimate fix,
// so the guard has to be the printer tap, not a revert. `deviceAttached()`
// (= telnet peer OR tapped printer) is what the pins now answer to.
//
// Why the existing ssc_acia_smoke did not catch it: it exercises the tap
// against the CARD's synthetic PR#n ROM, which only checks TDRE and is
// therefore blind to DCD. Nothing booted a //c profile and ran PR#1
// through to the spool.
//
// What this pins:
//   * status contract — an armed printer tap must read "device present"
//     with no telnet client, and an idle port must still read "nothing
//     attached" (MAME/AppleWin parity for the modem side is preserved);
//   * the firmware's poll SHAPE — a `status & $30 == $10` wait loop must
//     converge, and the character written afterwards must reach the spool;
//   * end-to-end — a real //c ROM boots DOS 3.3, `PR#1` returns instead of
//     wedging, and `PRINT` output lands in the printer spool. ROM/disk
//     gated: SKIPs (not fails) when the user-provided media is absent.

#include "DiskIICard.h"
#include "IWMDevice.h"
#include "M6502.h"
#include "Memory.h"
#include "SlotBus.h"
#include "SuperSerialCard.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {

// Slot $C0nX offsets (slot 1 = $C090-$C09F, the //c printer port).
constexpr uint8_t kRdrAddr     = 0x8;
constexpr uint8_t kStatusAddr  = 0x9;
constexpr uint8_t kCommandAddr = 0xA;

// 6551 SR_* bits (mirror SuperSerialCard.h private constants).
constexpr uint8_t SR_TDRE = 0x10;
constexpr uint8_t SR_DCD  = 0x20;
constexpr uint8_t SR_DSR  = 0x40;

std::string firstExisting(const std::vector<std::string>& candidates)
{
    namespace fs = std::filesystem;
    for (const auto& p : candidates) {
        if (fs::exists(p)) return p;
        const std::string up1 = "../" + p;    if (fs::exists(up1)) return up1;
        const std::string up2 = "../../" + p; if (fs::exists(up2)) return up2;
    }
    return {};
}

// Linearise the interleaved 24x40 text page so we can substring-search it.
std::string scrapeText(const uint8_t* ram)
{
    std::string out;
    for (int row = 0; row < 24; ++row) {
        const int base = 0x0400 + 0x80 * (row % 8) + 0x28 * (row / 8);
        for (int col = 0; col < 40; ++col) {
            const char ch = static_cast<char>(ram[base + col] & 0x7F);
            out.push_back((ch >= 0x20 && ch < 0x7F) ? ch : ' ');
        }
        out.push_back('\n');
    }
    return out;
}

// ── The status contract ──────────────────────────────────────────────────

void testArmedTapReadsAsDevicePresent()
{
    // A slot card first: nothing attached reads inactive in Auto, an armed
    // tap active.
    {
        SuperSerialCard card(1);
        assert(card.deviceSelectRead(kStatusAddr) == (SR_TDRE | SR_DCD | SR_DSR));
        card.setPrinterTap(true);
        assert(card.deviceSelectRead(kStatusAddr) == SR_TDRE);
    }
    // The //c's own ports ([B] schematic 050-0093-A sheet 4/5): DCD on a
    // pull-up, active with nothing plugged; DSR no pin of the connector —
    // inactive on port 1 (EXTINT*), active on port 2 (KSTRB).
    for (const int slot : {1, 2}) {
        const uint8_t dsr = slot == 1 ? SR_DSR : 0;
        SuperSerialCard port(slot);
        port.setBuiltInPort(true);
        assert(port.deviceSelectRead(kStatusAddr) == (SR_TDRE | dsr));
        port.setPrinterTap(true);
        assert(port.deviceSelectRead(kStatusAddr) == (SR_TDRE | dsr));
        port.setPrinterDtr(false);               // the ImageWriter goes off line
        assert(port.deviceSelectRead(kStatusAddr) == (SR_TDRE | SR_DCD | dsr));
        port.setPrinterDtr(true);
        for (const auto c : { SuperSerialCard::Cable::Nothing,
                              SuperSerialCard::Cable::NullModem }) {
            port.setCable(c);
            assert(port.deviceSelectRead(kStatusAddr) == (SR_TDRE | dsr));
        }
        port.setCable(SuperSerialCard::Cable::Modem);   // no carrier yet
        assert(port.deviceSelectRead(kStatusAddr) == (SR_TDRE | SR_DCD | dsr));
    }
    std::printf("  ok: status bits of a slot card and of both //c ports\n");
}

// ── The firmware's poll shape ────────────────────────────────────────────

void testFirmwareWaitLoopConverges()
{
    // The //c printer firmware's per-character wait is, in shape:
    //     loop: LDA $C099 / AND #$30 / CMP #$10 / BNE loop
    // i.e. spin until DCD is active (bit clear) AND TDRE is set. Model it
    // literally, with a bound: an unconverged loop is the hang.
    SuperSerialCard ssc(1);
    ssc.setBuiltInPort(true);
    ssc.setPrinterTap(true);
    ssc.deviceSelectWrite(kCommandAddr, 0x0B);   // DTR on, as firmware init does

    bool ready = false;
    for (int spins = 0; spins < 1000 && !ready; ++spins)
        ready = (ssc.deviceSelectRead(kStatusAddr) & (SR_DCD | SR_TDRE)) == SR_TDRE;
    assert(ready && "printer-port firmware wait loop never converged");

    // Having escaped the loop, the firmware writes the character. It must
    // reach the host spool the ImageWriter drains.
    ssc.deviceSelectWrite(kRdrAddr, 'A');
    assert(ssc.printerSpoolBytes() == 1);

    std::printf("  ok: firmware status wait loop converges and the byte spools\n");
}

// ── End to end on a real //c ─────────────────────────────────────────────

// Runs in slices until `done`; the budget (instructions) is only the limit.
template <typename Done>
void runUntil(M6502& cpu, long budget, const Done& done)
{
    for (; budget > 0 && !done(); budget -= 100'000)
        for (int i = 0; i < 100'000; ++i) cpu.step();
}

bool shown(const Memory& mem, const char* text)
{
    return scrapeText(mem.data()).find(text) != std::string::npos;
}

// Typed through the paste queue: a key waits while the machine is busy.
void typeLine(Memory& mem, M6502& cpu, const char* s)
{
    for (const char* p = s; *p; ++p) {
        mem.pasteKeyStream(p, 1);
        for (int k = *p == '\r' ? 300'000 : 80'000; k > 0; --k) cpu.step();
    }
}

// What reached the printer, bit 7 off (COUT sets it on every character).
std::string printed(const SuperSerialCard& tap)
{
    std::vector<uint8_t> bytes;
    tap.drainPrinterSpoolFrom(0, bytes);
    std::string text;
    for (uint8_t b : bytes) text.push_back(static_cast<char>(b & 0x7F));
    return text;
}

// Boot `romPath` with DOS 3.3 in slot 6 and an armed printer tap in slot 1,
// then type `PR#1` and `PRINT "HI"`. Returns 0 on pass/skip, 1 on failure.
int testIIcPrintsThroughPR1(const char* tag, const std::string& romPath,
                            const std::string& disk)
{
    if (romPath.empty() || disk.empty()) {
        std::printf("  SKIP [%s]: ROM or DOS 3.3 disk not present\n", tag);
        return 0;                       // user-provided media — skip, not fail
    }

    Memory mem;
    M6502  cpu(&mem);
    mem.setCpu(&cpu);
    pom2::IWMDevice iwm;
    mem.setIWM(&iwm);
    mem.setIWMAuthoritative(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    mem.setIIEMode(true);
    if (!mem.loadAppleIIRom(romPath.c_str(), /*pickLowerHalf=*/true)) {
        std::printf("FAIL [%s]: could not load %s\n", tag, romPath.c_str());
        return 1;
    }

    auto drive = std::make_unique<DiskIICard>(6);
    const std::string diskRom = firstExisting({"roms/disk2.rom"});
    if (!diskRom.empty()) drive->loadBootRom(diskRom);
    const std::string lssRom = firstExisting({"roms/diskii_p6.rom"});
    if (!lssRom.empty()) drive->loadLssRom(lssRom);
    drive->insertDisk(disk);
    drive->setIWM(&iwm);
    mem.slotBus().plug(6, std::move(drive));

    auto ssc = std::make_unique<SuperSerialCard>(1);
    ssc->setBuiltInPort(true);
    ssc->setPrinterTap(true);           // //c printer port, armed by default
    SuperSerialCard* tap = ssc.get();
    mem.slotBus().plug(1, std::move(ssc));
    mem.slotBus().reset();

    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();

    // Boot right through HELLO — the bare "]" appears transiently mid-boot,
    // so wait for the SYSTEM MASTER banner first, then for the prompt.
    bool booted = false;
    for (int i = 0; i < 120'000'000 && !booted; ++i) {
        cpu.step();
        if ((i & 0x3FFFF) == 0 &&
            scrapeText(mem.data()).find("DOS VERSION 3.3") != std::string::npos)
            booted = true;
    }
    runUntil(cpu, 20'000'000, [&] { return shown(mem, "]"); });
    if (!booted) {
        std::printf("FAIL [%s]: DOS 3.3 never reached its banner\nScreen:\n%s",
                    tag, scrapeText(mem.data()).c_str());
        return 1;
    }

    // Pre-fix this wedged inside the printer firmware and never returned:
    // the PC stopped advancing ($C2BA on the 32 KB dump) and "PR#1" was
    // not even echoed.
    typeLine(mem, cpu, "PR#1\r");
    runUntil(cpu, 20'000'000, [&] { return shown(mem, "PR#1"); });
    const uint16_t pcAfterPr = cpu.getProgramCounter();
    if (scrapeText(mem.data()).find("PR#1") == std::string::npos) {
        std::printf("FAIL [%s]: PR#1 never echoed — guest wedged in the "
                    "printer firmware at $%04X\n", tag, pcAfterPr);
        return 1;
    }

    typeLine(mem, cpu, "PRINT \"HI\"\r");
    // "HI" and its CR: the program's output, not the echoed command.
    runUntil(cpu, 20'000'000, [&] { return printed(*tap).find("HI\r") != std::string::npos; });
    // No "PC frozen" heuristic here any more. It sampled the PC at two fixed
    // instants and called equality a hang — but an idle machine sits in the
    // keyboard loop ($FD20) at BOTH instants once the command has run, so the
    // check tripped on 2026-11-01 when a Disk II timing change shifted DOS's
    // post-PR#1 schedule by a few cycles, while "HI" had reached the printer.
    // The spool below is the observable; `pcAfterPr` stays for the message.
    (void)pcAfterPr;

    const std::string text = printed(*tap);
    if (text.empty()) {
        std::printf("FAIL [%s]: PR#1 + PRINT produced no bytes at the "
                    "printer tap (PC=$%04X)\n", tag, cpu.getProgramCounter());
        return 1;
    }

    // The firmware echoes the command line and then the program's output,
    // so "HI" must be in there.
    if (text.find("HI") == std::string::npos) {
        std::printf("FAIL [%s]: spool has %zu bytes but no \"HI\": \"%s\"\n",
                    tag, text.size(), text.c_str());
        return 1;
    }

    std::printf("  ok [%s]: PR#1 + PRINT reached the printer spool "
                "(%zu bytes)\n", tag, text.size());
    return 0;
}

int testIIcPrintsThroughPort2(const char* tag, const std::string& romPath,
                              const std::string& disk)
{
    if (romPath.empty() || disk.empty()) {
        std::printf("  SKIP [%s]: ROM or DOS 3.3 disk not present\n", tag);
        return 0;                       // user-provided media — skip, not fail
    }

    Memory mem;
    M6502  cpu(&mem);
    mem.setCpu(&cpu);
    pom2::IWMDevice iwm;
    mem.setIWM(&iwm);
    mem.setIWMAuthoritative(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    mem.setIIEMode(true);
    if (!mem.loadAppleIIRom(romPath.c_str(), /*pickLowerHalf=*/true)) {
        std::printf("FAIL [%s]: could not load %s\n", tag, romPath.c_str());
        return 1;
    }

    auto drive = std::make_unique<DiskIICard>(6);
    const std::string diskRom = firstExisting({"roms/disk2.rom"});
    if (!diskRom.empty()) drive->loadBootRom(diskRom);
    const std::string lssRom = firstExisting({"roms/diskii_p6.rom"});
    if (!lssRom.empty()) drive->loadLssRom(lssRom);
    drive->insertDisk(disk);
    drive->setIWM(&iwm);
    mem.slotBus().plug(6, std::move(drive));

    // An ImageWriter on the MODEM port: port 2, tap armed, printer cable.
    auto ssc = std::make_unique<SuperSerialCard>(2);
    ssc->setBuiltInPort(true);
    ssc->setPrinterTap(true);
    ssc->setCable(SuperSerialCard::Cable::PrinterReady);
    SuperSerialCard* tap = ssc.get();
    mem.slotBus().plug(2, std::move(ssc));
    mem.slotBus().reset();

    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();

    // Boot right through HELLO — the bare "]" appears transiently mid-boot,
    // so wait for the SYSTEM MASTER banner first, then for the prompt.
    bool booted = false;
    for (int i = 0; i < 120'000'000 && !booted; ++i) {
        cpu.step();
        if ((i & 0x3FFFF) == 0 &&
            scrapeText(mem.data()).find("DOS VERSION 3.3") != std::string::npos)
            booted = true;
    }
    runUntil(cpu, 20'000'000, [&] { return shown(mem, "]"); });
    if (!booted) {
        std::printf("FAIL [%s]: DOS 3.3 never reached its banner\nScreen:\n%s",
                    tag, scrapeText(mem.data()).c_str());
        return 1;
    }

    typeLine(mem, cpu, "PR#2\r");
    typeLine(mem, cpu, "PRINT \"HI\"\r");
    runUntil(cpu, 20'000'000, [&] { return printed(*tap).find("HI\r") != std::string::npos; });
    if (printed(*tap).find("HI") == std::string::npos) {
        std::printf("FAIL [%s]: PR#2 + PRINT never reached a printer on "
                    "port 2 (PC=$%04X)\n", tag, cpu.getProgramCounter());
        return 1;
    }
    // The printer goes offline: DCD (pin 5) drops, and the port-2 firmware
    // waits on it exactly as port 1's does. BASIC is back at its prompt first.
    for (int k = 0; k < 300'000; ++k) cpu.step();
    tap->setCable(SuperSerialCard::Cable::PrinterOffline);
    typeLine(mem, cpu, "PRINT \"HO\"\r");
    // Fixed on purpose: the check below proves that nothing comes.
    for (int k = 0; k < 3'000'000; ++k) cpu.step();
    if (printed(*tap).find("HO") != std::string::npos) {
        std::printf("FAIL [%s]: port 2 printed with DCD inactive\n", tag);
        return 1;
    }
    tap->setCable(SuperSerialCard::Cable::PrinterReady);
    runUntil(cpu, 20'000'000, [&] { return printed(*tap).find("HO") != std::string::npos; });
    if (printed(*tap).find("HO") == std::string::npos) {
        std::printf("FAIL [%s]: port 2 did not resume when the printer "
                    "came back (PC=$%04X)\n", tag, cpu.getProgramCounter());
        return 1;
    }
    std::printf("  ok [%s]: a printer on port 2 prints, waits offline, "
                "resumes\n", tag);
    return 0;
}

// Port 2 with NOTHING plugged, then the firmware's keyboard type-ahead.
// `hole` is the ROM's own type-ahead pointer pair, $05F0+hole / $06F0+hole.
int testIIcPort2Unplugged(const char* tag, const std::string& romPath,
                          const std::string& disk, uint8_t hole)
{
    if (romPath.empty() || disk.empty()) {
        std::printf("  SKIP [%s]: ROM or DOS 3.3 disk not present\n", tag);
        return 0;
    }
    Memory mem;
    M6502  cpu(&mem);
    mem.setCpu(&cpu);
    pom2::IWMDevice iwm;
    mem.setIWM(&iwm);
    mem.setIWMAuthoritative(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    mem.setIIEMode(true);
    if (!mem.loadAppleIIRom(romPath.c_str(), /*pickLowerHalf=*/true)) {
        std::printf("FAIL [%s]: could not load %s\n", tag, romPath.c_str());
        return 1;
    }
    auto drive = std::make_unique<DiskIICard>(6);
    const std::string diskRom = firstExisting({"roms/disk2.rom"});
    if (!diskRom.empty()) drive->loadBootRom(diskRom);
    const std::string lssRom = firstExisting({"roms/diskii_p6.rom"});
    if (!lssRom.empty()) drive->loadLssRom(lssRom);
    drive->insertDisk(disk);
    drive->setIWM(&iwm);
    mem.slotBus().plug(6, std::move(drive));
    SuperSerialCard* port2 = nullptr;
    for (const int slot : {1, 2}) {
        auto ssc = std::make_unique<SuperSerialCard>(slot);
        ssc->setBuiltInPort(true);
        port2 = ssc.get();
        mem.slotBus().plug(slot, std::move(ssc));
    }
    mem.slotBus().reset();
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();
    const auto run = [&](long n) { while (n-- > 0) cpu.step(); };
    bool booted = false;
    for (int i = 0; i < 120'000'000 && !booted; ++i) {
        cpu.step();
        if ((i & 0x3FFFF) == 0 &&
            scrapeText(mem.data()).find("DOS VERSION 3.3") != std::string::npos)
            booted = true;
    }
    runUntil(cpu, 20'000'000, [&] { return shown(mem, "]"); });
    if (!booted) {
        std::printf("FAIL [%s]: DOS 3.3 never reached its banner\n", tag);
        return 1;
    }
    typeLine(mem, cpu, "PR#2\r");
    typeLine(mem, cpu, "PRINT 6*7\r");
    typeLine(mem, cpu, "PR#0\r");
    typeLine(mem, cpu, "PRINT 9*9*9\r");
    runUntil(cpu, 2'000'000, [&] { return shown(mem, "729"); });
    if (port2->bytesTx() == 0 ||
        scrapeText(mem.data()).find("729") == std::string::npos) {
        std::printf("FAIL [%s]: PR#2 with nothing plugged did not come back "
                    "(PC=$%04X, %llu bytes sent)\n%s", tag, cpu.getProgramCounter(),
                    static_cast<unsigned long long>(port2->bytesTx()),
                    scrapeText(mem.data()).c_str());
        return 1;
    }

    // [B] Apple IIc Technical Reference Manual (1984, 1986) App. E pp. 341-342
    // (OCR): the recipe that turns the type-ahead on, then a busy program.
    const uint8_t program[] = {
        0x78,
        // PR#2 left DTR on, so the keys typed since are a pending interrupt:
        // two status reads take both edges.
        0xAD, 0xA9, 0xC0, 0xAD, 0xA9, 0xC0,
        0xA9, 0x80, 0x8D, 0xFA, 0x05,
        0x8D, static_cast<uint8_t>(0xF0 | hole), 0x05,
        0x8D, static_cast<uint8_t>(0xF0 | hole), 0x06,
        0xAD, 0xAA, 0xC0, 0x09, 0x0F, 0x8D, 0xAA, 0xC0,
        0x58, 0xE6, 0x06, 0x4C, 0x1B, 0x03,
    };
    for (std::size_t i = 0; i < sizeof program; ++i)
        mem.memWrite(static_cast<uint16_t>(0x0300 + i), program[i]);
    cpu.setProgramCounter(0x0300);
    run(20'000);
    for (const char k : {'A', 'B', 'C'}) { mem.queueKey(k); run(60'000); }
    const std::vector<uint8_t> got(mem.auxData() + 0x0880, mem.auxData() + 0x0883);
    if (got != std::vector<uint8_t>{ 0xC1, 0xC2, 0xC3 }) {
        std::printf("FAIL [%s]: type-ahead buffer %02X %02X %02X (PC=$%04X)\n",
                    tag, got[0], got[1], got[2], cpu.getProgramCounter());
        return 1;
    }
    // Back in BASIC, type-ahead still on: the buffered keys come out, and a
    // whole paste behind them.
    cpu.setProgramCounter(0x03D0);
    run(400'000);
    const std::string lines = "\rPRINT 7*11*13\rPRINT 3*37*9\r";
    mem.pasteKeyStream(lines.data(), lines.size());
    runUntil(cpu, 12'000'000, [&] {
        return shown(mem, "]ABC") && shown(mem, "1001") && shown(mem, "999");
    });
    const std::string screen = scrapeText(mem.data());
    if (screen.find("]ABC") == std::string::npos ||
        screen.find("1001") == std::string::npos || screen.find("999") == std::string::npos) {
        std::printf("FAIL [%s]: BASIC with the type-ahead on (PC=$%04X)\n%s",
                    tag, cpu.getProgramCounter(), screen.c_str());
        return 1;
    }
    std::printf("  ok [%s]: PR#2 unplugged returns; keys are typed ahead, a paste follows\n", tag);
    return 0;
}

}  // namespace

int main()
{
    std::printf("//c printer port test\n");

    testArmedTapReadsAsDevicePresent();
    testFirmwareWaitLoopConverges();

    const std::string disk = firstExisting({"disks_5.4/dsk/dos33_master.dsk"});
    int rc = 0;
    rc |= testIIcPrintsThroughPR1(
        "//c-32k", firstExisting({"roms/apple2c-32Kv0.rom"}), disk);
    rc |= testIIcPrintsThroughPort2(
        "//c-32k port 2", firstExisting({"roms/apple2c-32Kv0.rom"}), disk);
    rc |= testIIcPrintsThroughPR1(
        "//c-16k", firstExisting({"roms/apple2c-16K.rom"}), disk);
    rc |= testIIcPrintsThroughPR1(
        "//c+", firstExisting({"roms/apple2cp.rom", "roms/apple2c-plus.rom"}),
        disk);

    rc |= testIIcPort2Unplugged(
        "//c-16k unplugged", firstExisting({"roms/apple2c-16K.rom"}), disk, 0x0F);
    rc |= testIIcPort2Unplugged(
        "//c-32k unplugged", firstExisting({"roms/apple2c-32Kv0.rom"}), disk, 0x0F);
    rc |= testIIcPort2Unplugged(
        "//c+ unplugged", firstExisting({"roms/apple2cp.rom", "roms/apple2c-plus.rom"}),
        disk, 0x0C);

    if (rc != 0) return 1;
    std::printf("PASS\n");
    return 0;
}

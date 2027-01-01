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

// Super Serial Card: Apple's EPROM (341-0065-A) and the SW1:5-6 mode switches.
//
// What this pins:
//   * the EPROM map — $Cn00 is the dump's last page, $C800 the whole 2 KB
//     (MAME `a2ssc.cpp:352-376`); anything but 2048 bytes is refused and the
//     card keeps its hand-assembled page;
//   * the mode switches at $C0n1 (DSW1 bits $03, `a2ssc.cpp:118-122`) and the
//     DSW2 re-purposing printer mode brings with it (`a2ssc.cpp:128-144`);
//   * the factory finds the dump on a slotted machine and never on a //c,
//     whose serial ports run off the system ROM;
//   * end to end — a real //e with the real firmware in slot 2: `PR#2` in
//     printer mode puts `PRINT` output on the printer tap, and in
//     communications mode on the 6551's transmit queue with the tap off —
//     but only with DSR and DCD active: the firmware waits for
//     `status & $70 == $10` ($CAF5), so with nothing on the line it waits,
//     as a real card with no modem does. POM2's hand-assembled page checks
//     TDRE alone and would print into the void.
//     ROM-gated: SKIPs when roms/apple2e.rom or the SSC dump is absent.

#include "M6502.h"
#include "Memory.h"
#include "SlotBus.h"
#include "SlotCardFactory.h"
#include "SuperSerialCard.h"
#include "SystemProfile.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

int failures = 0;

void expect(bool ok, const std::string& what)
{
    if (!ok) {
        std::printf("FAIL: %s\n", what.c_str());
        ++failures;
    }
}

std::string firstExisting(const std::vector<std::string>& candidates)
{
    namespace fs = std::filesystem;
    for (const auto& p : candidates) {
        for (const std::string prefix : { "", "../", "../../" }) {
            if (fs::exists(prefix + p)) return prefix + p;
        }
    }
    return {};
}

std::vector<uint8_t> readFile(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
}

// A synthetic 2 KB image whose every byte names its own offset's page.
std::vector<uint8_t> patternFirmware()
{
    std::vector<uint8_t> fw(SuperSerialCard::kFirmwareBytes);
    for (std::size_t i = 0; i < fw.size(); ++i)
        fw[i] = static_cast<uint8_t>((i >> 8) * 0x10 + (i & 0x0F));
    return fw;
}

void testFirmwareMap()
{
    SuperSerialCard card(2);
    const uint8_t handPage00 = card.slotRomRead(0x00);
    expect(!card.firmwareLoaded(), "a new card has no EPROM");
    expect(card.expansionRomRead(0x000) == 0xFF,
           "no EPROM: $C800 reads $FF");

    expect(!card.loadFirmware(std::vector<uint8_t>(2047, 0xAA)),
           "a 2047-byte image is refused");
    expect(!card.loadFirmware(std::vector<uint8_t>(4096, 0xAA)),
           "a 4096-byte image is refused");
    expect(!card.firmwareLoaded() && card.slotRomRead(0x00) == handPage00,
           "a refused image leaves the hand-assembled page in place");

    const auto fw = patternFirmware();
    expect(card.loadFirmware(fw), "a 2048-byte image loads");
    expect(card.slotRomRead(0x00) == fw[0x700] &&
           card.slotRomRead(0xFF) == fw[0x7FF],
           "$Cn00-$CnFF is the EPROM's last page (a2ssc.cpp:352-355)");
    expect(card.expansionRomRead(0x000) == fw[0x000] &&
           card.expansionRomRead(0x7FF) == fw[0x7FF],
           "$C800-$CFFF is the whole EPROM (a2ssc.cpp:373-376)");
    expect(card.takesC800(), "the card claims the $C800 window");
}

void testModeSwitches()
{
    using Mode = SuperSerialCard::Mode;
    SuperSerialCard card(2);
    // $C0n1: A1 low selects DSW1 alone; $C0n2: A0 low selects DSW2 alone.
    expect(card.mode() == Mode::Communications &&
           (card.deviceSelectRead(0x1) & 0x03) == 0x00,
           "the card ships in communications mode");
    expect(card.deviceSelectRead(0x2) == 0x52, "communications DSW2 is 8N1");

    card.setMode(Mode::Printer);
    expect((card.deviceSelectRead(0x1) & 0x03) == 0x02,
           "printer mode reads $02 at $C0n1 (a2ssc.cpp:121)");
    expect((card.deviceSelectRead(0x1) & 0xF0) == 0xF0,
           "the mode switches leave the baud-rate switches alone");
    const uint8_t dsw2 = card.deviceSelectRead(0x2);
    expect((dsw2 & 0x0C) == 0x08, "printer mode: 80 columns (SW2:3-4)");
    expect((dsw2 & 0x20) == 0x20, "printer mode: no delay after CR (SW2:2)");

    card.setMode(Mode::Communications);
    expect(card.deviceSelectRead(0x2) == 0x52,
           "back to communications mode restores 8N1");

    for (Mode m : { Mode::Communications, Mode::SicP8, Mode::Printer,
                    Mode::SicP8A }) {
        Mode parsed = Mode::Communications;
        expect(SuperSerialCard::parseModeKey(SuperSerialCard::modeKey(m), parsed) &&
               parsed == m, std::string("mode key round-trips: ") +
               SuperSerialCard::modeKey(m));
    }
    Mode untouched = Mode::Printer;
    expect(!SuperSerialCard::parseModeKey("bogus", untouched) &&
           untouched == Mode::Printer,
           "an unknown mode key is refused and leaves the default");
}

// The three handshake inputs, per cable, as the status register shows them.
// Bit set = line INACTIVE for DCD ($20) and DSR ($40); TDRE ($10) is masked
// while CTS is inactive (MAME `mos6551.cpp:286-289`).
void testCableLines()
{
    using Cable = SuperSerialCard::Cable;
    struct Row { Cable cable; uint8_t lineBits; };
    const Row rows[] = {
        // [B] SSC manual p. 48: 15 kΩ pull-ups on CTS/DCD/DSR — an unplugged
        // SSC reads every line ACTIVE. MAME's empty rs232 port gives $60,
        // against the manual. docs/archive/parite-a2ssc-2026-11-01.md, 1.
        { Cable::Nothing,        0x10 },   // nothing plugged: all pulled active
        { Cable::PrinterReady,   0x10 },   // all active
        { Cable::PrinterOffline, 0x70 },   // DCD, DSR inactive; CTS active
        { Cable::Modem,          0x30 },   // no telnet peer: no carrier
        { Cable::NullModem,      0x10 },
    };
    for (const Row& r : rows) {
        SuperSerialCard card(2);
        card.setCable(r.cable);
        const uint8_t st = card.deviceSelectRead(0x9);
        expect((st & 0x70) == r.lineBits,
               std::string("status lines for cable ") +
               SuperSerialCard::cableKey(r.cable));
        SuperSerialCard::Cable parsed = Cable::Auto;
        expect(SuperSerialCard::parseCableKey(SuperSerialCard::cableKey(r.cable),
                                              parsed) && parsed == r.cable,
               std::string("cable key round-trips: ") +
               SuperSerialCard::cableKey(r.cable));
    }
    {   // Auto keeps the historical answer: nothing attached, lines inactive,
        // transmitter free; the printer tap alone brings DCD + DSR up.
        SuperSerialCard card(2);
        expect((card.deviceSelectRead(0x9) & 0x70) == 0x70, "auto, idle");
        card.setPrinterTap(true);
        expect((card.deviceSelectRead(0x9) & 0x70) == 0x10, "auto, tap armed");
    }
    {   // CTS inactive parks the byte in TDR; CTS back sends it. No cable
        // in the set holds CTS off (an empty SSC connector reads all three
        // lines ACTIVE through its pull-ups), so the device driving CTS OFF
        // is stood in for by the test seam.
        SuperSerialCard card(2);
        card.setCable(Cable::NullModem);
        card.setInputLinesForTest(true, true, false);
        card.deviceSelectWrite(0xB, 0x0E);          // 9600 baud
        card.deviceSelectWrite(0xA, 0x0B);          // DTR on, no IRQs
        card.deviceSelectWrite(0x8, 'A');
        card.deviceSelectWrite(0x8, 'B');           // replaces A in TDR
        expect(card.recentTxText().empty(), "CTS inactive: nothing is sent");
        expect((card.deviceSelectRead(0x9) & 0x10) == 0,
               "CTS inactive: TDRE reads 0");
        card.clearInputLinesForTest();              // CTS back
        expect(card.recentTxText() == "B",
               "CTS back: the byte left in TDR is sent, once");
        const auto diagnostic = card.captureSerialDiagnostics();
        expect(diagnostic.lines.cts && diagnostic.baud == 9600 &&
               diagnostic.bytesTx == 1 && diagnostic.tx.size() == 1 &&
               diagnostic.tx.front().value == 'B',
               "serial diagnostics agree with the baud, CTS and delivered byte");
        expect((card.deviceSelectRead(0x9) & 0x10) != 0, "CTS back: TDRE");
        for (int i = 0; i < 260; ++i) card.deviceSelectWrite(0x8, 0xE2);
        const auto tail = card.captureSerialDiagnostics();
        expect(tail.bytesTx == 261 && tail.tx.size() == 256 &&
               tail.tx.front().value == 0xE2 && tail.tx.back().value == 0xE2 &&
               tail.tx.front().time <= tail.tx.back().time,
               "traffic snapshot retains a bounded chronological tail with raw high bits");
        expect(diagnostic.tx.size() == 1 && diagnostic.tx.front().value == 'B',
               "a captured traffic snapshot is independent of later writes");
    }
    {   // A DCD/DSR change interrupts with DTR asserted, not without.
        SuperSerialCard card(2);
        card.setCable(Cable::PrinterReady);
        (void)card.deviceSelectRead(0x9);           // clear anything pending
        card.setCable(Cable::PrinterOffline);
        expect(card.irqState() == 0, "no DTR: a line change does not interrupt");
        // [B] WDC W65C51N p. 10 (a CMOS part): a DCD/DSR edge interrupts "unless bit 1 of
        // the Command Register (IRD) is set to a 1 to disable IRQB". $0B
        // sets IRD, so it does NOT interrupt here. [B] Synertek's SY6551 sheet
        // (the SSC's part) asks for DTR alone: this pins POM2's present
        // choice, an open one (docs/dev/card-super-serial.md § Super Serial Card: ACIA, firmware, switches, line interrupts,
        // "Tied modem lines").
        card.deviceSelectWrite(0xA, 0x0B);          // DTR on, IRD SET
        card.setCable(Cable::PrinterReady);
        expect(card.irqState() == 0, "IRD set: a line change does NOT interrupt");

        card.deviceSelectWrite(0xA, 0x09);          // DTR on, IRD clear
        card.setCable(Cable::PrinterOffline);
        expect(card.irqState() != 0, "IRD clear: a line change interrupts");
        expect((card.deviceSelectRead(0x9) & 0x80) != 0, "status shows IRQ");
    }
    {   // The raw DIP banks.
        SuperSerialCard card(2);
        card.setDipSwitches(0xE2, 0x7C);
        expect(card.deviceSelectRead(0x1) == 0xE2 &&
               card.deviceSelectRead(0x2) == 0x7C &&
               card.deviceSelectRead(0x0) == (0xE2 & 0x7C) &&
               card.deviceSelectRead(0x3) == 0xFF,
               "setDipSwitches: $C0n1 / $C0n2 / $C0n0 / $C0n3");
        expect(card.mode() == SuperSerialCard::Mode::Printer,
               "mode() decodes DSW1 bits $03");
    }
}

void testFactory(const std::string& dump)
{
    pom2::SlotCardFactory factory(
        [&](std::string_view resource) -> std::string {
            return resource == "roms/ssc_341-0065-a.bin" ? dump : std::string{};
        });
    SuperSerialCard iie(2);
    expect(!factory.loadSuperSerialFirmware(iie, pom2::SystemProfile::AppleIIe).empty() &&
           iie.firmwareLoaded(), "a //e card gets the EPROM");
    SuperSerialCard iic(1);
    expect(factory.loadSuperSerialFirmware(iic, pom2::SystemProfile::AppleIIc).empty() &&
           !iic.firmwareLoaded(), "a //c port never gets a card EPROM");
}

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

// A //e with the real SSC in slot 2, booted to the BASIC prompt.
struct FirmwareRig {
    Memory mem;
    M6502  cpu{&mem};
    SuperSerialCard* card = nullptr;

    bool boot(const std::string& romPath, const std::vector<uint8_t>& fw, int slot = 2)
    {
        mem.setCpu(&cpu);
        mem.clearRam();
        mem.resetSoftSwitches();
        mem.setIIEMode(true);
        if (!mem.loadAppleIIRom(romPath.c_str(), /*pickLowerHalf=*/false)) {
            expect(false, "could not load " + romPath);
            return false;
        }
        auto ssc = std::make_unique<SuperSerialCard>(slot);
        card = ssc.get();
        // An empty image keeps POM2's hand-assembled page (no EPROM).
        if (!fw.empty()) expect(card->loadFirmware(fw), "the shipped dump loads");
        mem.slotBus().plug(slot, std::move(ssc));
        mem.slotBus().reset();
        cpu.setCpuMode(M6502::CpuMode::CMOS);
        cpu.hardReset();
        run(3'000'000);
        return true;
    }
    void run(int steps) { for (int i = 0; i < steps; ++i) cpu.step(); }
    void type(const char* s)
    {
        // The paste FIFO, not queueKey: keys typed while the firmware is
        // blocked on an offline printer must wait, not overwrite each other.
        for (const char* p = s; *p; ++p) {
            mem.pasteKeyStream(p, 1);
            run(100'000);
        }
        run(1'000'000);
    }
    std::string spooled() const
    {
        std::vector<uint8_t> bytes;
        card->drainPrinterSpoolFrom(0, bytes);
        std::string out;
        for (uint8_t b : bytes) out.push_back(static_cast<char>(b & 0x7F));
        return out;
    }
    void dump(const std::string& sent)
    {
        std::printf("  sent: \"%s\"\n  PC=$%04X\n  screen:\n%s", sent.c_str(),
                    cpu.getProgramCounter(), scrapeText(mem.data()).c_str());
    }
};

void testEndToEnd(const std::string& dump)
{
    const std::string rom = firstExisting({ "roms/apple2e.rom" });
    if (rom.empty() || dump.empty()) {
        std::printf("  SKIP: roms/apple2e.rom or the SSC dump is absent\n");
        return;
    }
    const auto fw = readFile(dump);
    using Mode = SuperSerialCard::Mode;
    using Cable = SuperSerialCard::Cable;

    {   // Printer mode, tap armed: PR#2 + PRINT reaches the ImageWriter spool.
        FirmwareRig rig;
        if (!rig.boot(rom, fw)) return;
        rig.card->setMode(Mode::Printer);
        rig.card->setPrinterTap(true);
        rig.type("PR#2\r");
        rig.type("PRINT \"HELLO\"\r");
        const std::string sent = rig.spooled();
        if (sent.find("HELLO") == std::string::npos) rig.dump(sent);
        expect(sent.find("HELLO") != std::string::npos,
               "printer mode: PR#2 + PRINT reaches the printer tap");
    }
    {   // Communications mode, lines strapped: the bytes reach the 6551.
        FirmwareRig rig;
        if (!rig.boot(rom, fw)) return;
        rig.card->setModemLinesTied(true);
        rig.type("PR#2\r");
        rig.type("PRINT \"HELLO\"\r");
        const std::string sent = rig.card->recentTxText();
        if (sent.find("HELLO") == std::string::npos) rig.dump(sent);
        expect(sent.find("HELLO") != std::string::npos,
               "communications mode, lines active: PR#2 + PRINT reaches the 6551");
    }
    {   // Apple's command interpreter programs the ACIA from Applesoft.
        FirmwareRig rig;
        if (!rig.boot(rom, fw)) return;
        rig.card->setModemLinesTied(true);
        rig.type("PR#2\r");
        rig.type("PRINT CHR$(1)\"6B\"\r");
        expect((rig.mem.memRead(0xc0ab) & 15) == 6, "firmware selected 300 baud");
        rig.type("PRINT CHR$(1)\"1D\"\r");
        expect((rig.mem.memRead(0xc0ab) & 0x60) == 0x20, "firmware selected seven data bits");
        rig.type("PRINT CHR$(1)\"3P\"\r");
        expect((rig.mem.memRead(0xc0aa) & 0xe0) == 0x60, "firmware selected even parity");
    }
    for (int slot : {2, 5}) {
        FirmwareRig rig;
        if (!rig.boot(rom, fw, slot)) return;
        rig.card->setModemLinesTied(true);
        rig.card->setRawMode(true);
        rig.type(slot == 5 ? "PR#5\r" : "PR#2\r");
        rig.type("PRINT CHR$(80);\"RINT 6*7\"\r");
        rig.type("PR#0\r");
        std::vector<uint8_t> sent;
        // The connector paces bytes against wall time. Drain it until the
        // terminating CR arrives even on hosts that execute the ROM faster.
        const std::string command = "PRINT 6*7\r";
        size_t start = std::string::npos;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (std::chrono::steady_clock::now() < deadline) {
            rig.card->drainTransportTx(sent);
            for (auto& ch : sent) ch &= 0x7f;
            start = std::string(sent.begin(), sent.end()).find(command);
            if (start != std::string::npos) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        expect(start != std::string::npos, "SSC transmitted BASIC command on connector");
        if (start != std::string::npos) {
            rig.type(slot == 5 ? "IN#5\r" : "IN#2\r");
            for (size_t i = start; i < start + command.size(); ++i) {
                rig.card->deliverRxBytes(&sent[i], 1);
                rig.run(100000);
            }
            expect(scrapeText(rig.mem.data()).find("\n42 ") != std::string::npos,
                   "BASIC executed the line returned from the SSC connector");
        }
    }
    {
        FirmwareRig rig;
        if (!rig.boot(rom, fw, 5)) return;
        rig.card->setModemLinesTied(true);
        rig.card->setRawMode(true);
        // Full binary transfer through the slot-5 ACIA. The guest receives
        // into $4000,X and transmits an independent payload from $5000,X.
        const uint8_t program[] = {
            0x78, 0xa9,0x0b, 0x8d,0xda,0xc0, 0xa9,0x1f, 0x8d,0xdb,0xc0, 0xa2,0,
            0xad,0xd9,0xc0, 0x29,8, 0xf0,0xf9, 0xad,0xd8,0xc0, 0x9d,0,0x40,
            0xbd,0,0x50, 0x8d,0xd8,0xc0, 0xe8, 0xd0,0xea, 0x4c,0x23,3
        };
        std::vector<uint8_t> expected(256), received;
        for (size_t i = 0; i < sizeof(program); ++i) rig.mem.memWrite(0x300 + i, program[i]);
        for (size_t i = 0; i < expected.size(); ++i) {
            expected[i] = uint8_t(i ^ 0xa5);
            rig.mem.memWrite(0x5000 + i, expected[i]);
        }
        rig.cpu.setProgramCounter(0x300);
        rig.run(100);
        for (size_t i = 0; i < expected.size(); ++i) {
            const uint8_t value = uint8_t(i);
            rig.card->deliverRxBytes(&value, 1);
            rig.run(1000);
        }
        expect(rig.cpu.getProgramCounter() == 0x323, "slot 5 guest completed binary transfer");
        for (size_t i = 0; i < expected.size(); ++i)
            expect(rig.mem.memRead(0x4000 + i) == i, "binary guest receive buffer matches peer");
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (received.size() < expected.size() && std::chrono::steady_clock::now() < limit) {
            rig.card->drainTransportTx(received);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        expect(received == expected, "peer received all 256 byte values through slot 5");
    }
    {   // Communications mode, nothing on the line: the firmware waits for
        // DSR + DCD and sends nothing.
        FirmwareRig rig;
        if (!rig.boot(rom, fw)) return;
        rig.type("PR#2\r");
        rig.type("PRINT \"HELLO\"\r");
        expect(rig.card->recentTxText().empty(),
               "communications mode, nothing on the line: nothing is sent");
    }
    {   // The printer goes offline in the middle of a print, then comes back:
        // the firmware waits at $CAF5 with DCD and DSR inactive, and resumes
        // where it stopped.
        FirmwareRig rig;
        if (!rig.boot(rom, fw)) return;
        rig.card->setMode(Mode::Printer);
        rig.card->setPrinterTap(true);
        rig.card->setCable(Cable::PrinterReady);
        rig.type("PR#2\r");
        rig.card->setCable(Cable::PrinterOffline);
        rig.type("PRINT \"HELLO\"\r");
        const std::string whileOff = rig.spooled();
        expect(whileOff.find("HELLO") == std::string::npos,
               "printer offline: nothing more reaches the printer");
        const uint16_t pc = rig.cpu.getProgramCounter();
        expect(pc >= 0xC800 && pc < 0xD000,
               "printer offline: the guest waits inside the SSC firmware");
        rig.card->setCable(Cable::PrinterReady);
        rig.run(2'000'000);
        const std::string after = rig.spooled();
        if (after.find("HELLO") == std::string::npos) rig.dump(after);
        expect(after.find("HELLO") != std::string::npos,
               "printer back online: the firmware resumes and HELLO prints");
    }
}

// Without the EPROM the card serves POM2's own page. The Monitor stores $Cn00
// in CSW for PR#n and in KSW for IN#n, so $Cn00 has to tell the two apart
// (binding the OUTPUT hook on an IN#n reads nothing and returns $Cn as a
// keystroke), and must not drop the first character handed to a fresh PR#2.
void testHandRom()
{
    const std::string rom = firstExisting({ "roms/apple2e.rom" });
    if (rom.empty()) {
        std::printf("  SKIP: roms/apple2e.rom is absent\n");
        return;
    }
    {   // PR#2 — every character reaches the wire, the first one included.
        FirmwareRig rig;
        if (!rig.boot(rom, {})) return;
        expect(!rig.card->firmwareLoaded(), "hand page: no EPROM loaded");
        rig.card->setPrinterTap(true);
        rig.card->setModemLinesTied(true);
        rig.type("PR#2\r");
        rig.type("PRINT \"HELLO\"\r");
        const std::string out = rig.spooled();
        expect(out.find("PRINT \"HELLO\"") != std::string::npos,
               "hand page: PR#2 sends the echoed command whole");
        expect(out.find("\rHELLO") != std::string::npos,
               "hand page: PR#2 sends the output");
        if (out.find("HELLO") == std::string::npos) rig.dump("PR#2");
    }
    {   // $C207 prints what A holds and returns; $C205 waits for a key ([B] Table A-9).
        FirmwareRig rig;
        if (!rig.boot(rom, {})) return;
        rig.card->setPrinterTap(true);
        rig.card->setModemLinesTied(true);
        // STA $C006 (the slots' pages) / LDA #$DA / JSR $C207 / JSR $C205 / STA $06 / JMP *
        const uint8_t call[] = { 0x8D, 0x06, 0xC0, 0xA9, 0xDA, 0x20, 0x07, 0xC2,
                                 0x20, 0x05, 0xC2, 0x85, 0x06, 0x4C, 0x0D, 0x03 };
        for (uint16_t i = 0; i < sizeof call; ++i) rig.mem.memWrite(uint16_t(0x300 + i), call[i]);
        rig.cpu.setProgramCounter(0x300);
        rig.run(2000);
        expect(rig.spooled() == "Z", "hand page: $C207 sends A");
        expect((rig.cpu.getProgramCounter() >> 8) == 0xC2, "hand page: $C205 waits");
        const uint8_t key = 'K';
        rig.card->deliverRxBytes(&key, 1);
        rig.run(2000);
        expect(rig.mem.data()[0x06] == 0xCB, "hand page: $C205 returns the key");
    }
    {   // IN#2 — the peer types a command and BASIC runs it.
        FirmwareRig rig;
        if (!rig.boot(rom, {})) return;
        rig.card->setModemLinesTied(true);
        rig.type("IN#2\r");
        const char* in = "PRINT 12345\r";
        rig.card->deliverRxBytes(reinterpret_cast<const uint8_t*>(in), 12);
        rig.run(3'000'000);
        const uint8_t* ram = rig.mem.data();
        expect(ram[0x39] == 0xC2 && ram[0x37] != 0xC2,
               "hand page: IN#2 binds KSW and leaves CSW alone");
        expect(rig.card->rxQueueDepth() == 0, "hand page: IN#2 reads the port");
        const std::string screen = scrapeText(ram);
        const bool ran = screen.find("\n12345") != std::string::npos ||
                         screen.find(" 12345") != std::string::npos;
        expect(ran, "hand page: IN#2 input reaches BASIC");
        if (!ran) rig.dump(in);
    }
}

}  // namespace

int main()
{
    std::printf("Super Serial Card firmware test\n");
    const std::string dump = firstExisting({ "roms/ssc_341-0065-a.bin" });

    testFirmwareMap();
    testModeSwitches();
    testCableLines();
    testHandRom();
    if (dump.empty()) {
        std::printf("  SKIP: roms/ssc_341-0065-a.bin is absent\n");
    } else {
        testFactory(dump);
        testEndToEnd(dump);
    }

    if (failures != 0) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("PASS\n");
    return 0;
}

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

// mockingboard_megaaudio — the MEGA Audio's emulated Mockingboard
// (MockingboardCard::Variant::MegaAudio, 2026-11-29), with mb-audit as the
// oracle. mb-audit (tomcw/mb-audit @ 3b6eb43f) identifies the card with
// `DetectMegaAudioCard` and then runs `testTbl_MegaAudio`, whose wrappers
// expect the card's measured values (issue #9, Andrew Roughan's card). Each
// sequence below runs on the MEGA Audio AND on the Mockingboard A/C, which
// must give the real 6522's values. ROM-free.
//
//   1. DetectMegaAudioCard: T1 one-shot at 6, CLI, `STA zp`, `STX zp` — the
//      interrupt lands after the STA on a 6522, after the STX on the MEGA
//      Audio (its IRQ is one cycle late).
//   2. T6522_A / T6522_A_MA: T1 = 7, 6, 5, 4 read 7 cycles after the arm —
//      $01 $00 $FF $04 on a 6522, $01 $00 $FF $FE on the MEGA Audio (and the
//      6522's $02 $00 $01 $00 for 3, 2, 1, 0).
//   3. T6522_B / T6522_B_MA: T1 latch $0000, ~$9301 cycles later T1CH is
//      $00/$FF on a 6522, $6C on the MEGA Audio.
//   4. The register read-backs: IER bit 7, T2 as $00FF, IRA/IRB as $00, so
//      an AY register read returns $00.
//   5. What French Touch saw: a T1-interrupt handler that de-jitters from the
//      6522's counter (as DIX's loader does) and throws PAGE2 lands EXACTLY
//      one CPU cycle — one beam column — later on the MEGA Audio.
//   6. The variant survives a snapshot round trip and keeps the card's key.

#include "M6502.h"
#include "Memory.h"
#include "Mockingboard.h"
#include "SlotConfigurationCoordinator.h"

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using Variant = MockingboardCard::Variant;

int g_failures = 0;
void check(bool ok, const std::string& what)
{
    if (!ok) { std::printf("FAIL: %s\n", what.c_str()); ++g_failures; }
}
std::string hex(unsigned v)
{
    char b[8]; std::snprintf(b, sizeof b, "$%02X", v & 0xFFu); return b;
}

/// A Memory + 65C02 with the card in slot 4, IRQs routed, the IRQ vector at
/// `handler` and `program` at $0300.
struct Rig {
    Memory mem;
    M6502  cpu{&mem};
    MockingboardCard* card = nullptr;
    explicit Rig(Variant v)
    {
        mem.setCpu(&cpu);                            // the SlotBus IRQ router
        auto c = std::make_unique<MockingboardCard>(4, v);
        c->setCpu(&cpu);
        card = c.get();
        mem.slotBus().plug(4, std::move(c));
        card->onReset();
        cpu.setCpuMode(M6502::CpuMode::CMOS);        // mb-audit's //e Enhanced
    }
    void load(uint16_t at, std::initializer_list<uint8_t> bytes)
    {
        for (uint8_t b : bytes) mem.memWrite(at++, b);
    }
    void irqVector(uint16_t handler)
    {
        mem.setTestMode(true);                       // $FFFE is ROM space
        mem.memWrite(0xFFFE, static_cast<uint8_t>(handler & 0xFF));
        mem.memWrite(0xFFFF, static_cast<uint8_t>(handler >> 8));
        mem.setTestMode(false);
    }
    /// Run from $0300 until PC sits on `stop` (a JMP to itself).
    bool runTo(uint16_t stop, int maxSteps = 20000)
    {
        cpu.hardReset();
        cpu.setProgramCounter(0x0300);
        for (int i = 0; i < maxSteps; ++i) {
            if (cpu.getProgramCounter() == stop) return true;
            cpu.step();
        }
        return false;
    }
};

// ── 1. DetectMegaAudioCard ────────────────────────────────────────────────
// chip-6522.a @ 3b6eb43f: ACR one-shot, IER T1, T1 = $0006, then
//   lda #2 / ldx #1 / cli / sta zpTmp2 / stx zpTmp2
// and the ISR copies zpTmp2: 2 on a real 6522 ("IRQ occurs after this
// 'sta zp'"), 1 on the FPGA ("IRQ deferred until after next 'stx zp'").
uint8_t detectMegaAudio(Variant v)
{
    Rig r(v);
    r.load(0x0300, {
        0x78,                         // SEI
        0xA9, 0x00, 0x8D, 0x0B, 0xC4, // LDA #0   ; STA $C40B  ACR one-shot
        0xA9, 0xC0, 0x8D, 0x0E, 0xC4, // LDA #$C0 ; STA $C40E  IER T1
        0xA9, 0xFF, 0x85, 0xF3,       // LDA #$FF ; STA $F3    zpTmp2
        0xA9, 0x00, 0x85, 0xF0,       // LDA #0   ; STA $F0    isrCopyA
        0xA9, 0x06, 0x8D, 0x04, 0xC4, // LDA #6   ; STA $C404
        0xA9, 0x00, 0x8D, 0x05, 0xC4, // LDA #0   ; STA $C405  arm
        0xA9, 0x02,                   // LDA #2
        0xA2, 0x01,                   // LDX #1
        0x58,                         // CLI
        0x85, 0xF3,                   // STA $F3
        0x86, 0xF3,                   // STX $F3
        0xEA, 0xEA, 0xEA, 0xEA,
        0x4C, 0x2A, 0x03,             // $032A: JMP $032A
    });
    r.load(0x0400, {
        0xA5, 0xF3, 0x85, 0xF0,       // LDA $F3 ; STA $F0     isrCopyA
        0xAD, 0x04, 0xC4,             // LDA $C404             ack T1
        0x40,                         // RTI
    });
    r.irqVector(0x0400);
    if (!r.runTo(0x032A)) { check(false, "the detection program did not finish"); return 0xEE; }
    return r.mem.memRead(0x00F0);
}

void testControlWindow()
{
    Rig rig(Variant::MegaAudio);
    auto& bus = rig.mem.slotBus();
    bus.slotRomRead(0xC400);
    check(bus.getActiveExpansionSlot() == -1, "no panel by default");
    std::vector<uint8_t> rom(2048, 0xEA);
    // LDA #$42 / STA $0400 / RTS
    rom[0] = 0xA9; rom[1] = 0x42; rom[2] = 0x8D; rom[3] = 0; rom[4] = 4; rom[5] = 0x60;
    rom.back() = 0xAB;
    MockingboardCard plain(5);
    check(!plain.installPanelRom(rom), "A/C never takes the panel");
    check(rig.card->installPanelRom(rom), "install test firmware");
    rig.load(0x0300, {0xAD,0xFF,0xCF, 0xAD,0x00,0xC4, 0x20,0x00,0xC8, 0x4C,0x09,0x03});
    check(rig.runTo(0x0309) && rig.mem.memRead(0x0400) == 0x42, "CPU runs panel through CFFF/C400/C800");
    uint8_t value = 0;
    check(rig.card->peekExpansionRom(2047, value) && value == 0xAB &&
          !rig.card->peekExpansionRom(2048, value) && bus.getActiveExpansionSlot() == 4,
          "debugger peek leaves the panel selected");
    check(bus.expansionRomRead(0xCFFF) == 0xAB && bus.getActiveExpansionSlot() == -1,
          "last byte read before release");
}

void testDetectMegaAudioCard()
{
    const uint8_t ac = detectMegaAudio(Variant::AC);
    const uint8_t ma = detectMegaAudio(Variant::MegaAudio);
    check(ac == 2, "DetectMegaAudioCard on the A/C: the IRQ must land after `sta zp` "
                   "(isrCopyA 2), got " + hex(ac));
    check(ma == 1, "DetectMegaAudioCard on the MEGA Audio: the IRQ must land after "
                   "`stx zp` (isrCopyA 1), got " + hex(ma));
    if (g_failures == 0) std::printf("  ok: DetectMegaAudioCard — A/C %u, MEGA Audio %u\n", ac, ma);
}

// ── 2. T6522_A / T6522_A_MA ───────────────────────────────────────────────
// Card level: arm T1 = N (one-shot), 7 cycles later read T1CL — `ldy #4`
// (2) + `lda (MBBase),y` (5), the read on its last cycle.
uint8_t t1ReadAfter(MockingboardCard& c, uint8_t n, int cycles)
{
    c.slotRomWrite(0x04, n);
    c.slotRomWrite(0x05, 0x00);
    c.advanceCycles(cycles);
    return c.slotRomRead(0x04);
}

void testT6522A()
{
    MockingboardCard ac(4), ma(4, Variant::MegaAudio);
    for (MockingboardCard* c : {&ac, &ma}) c->slotRomWrite(0x0B, 0x00);   // one-shot
    const uint8_t want6522[8] = {0x01, 0x00, 0xFF, 0x04, 0x02, 0x00, 0x01, 0x00};
    for (int i = 0; i < 8; ++i) {
        const uint8_t n = static_cast<uint8_t>(7 - i);
        const uint8_t got = t1ReadAfter(ac, n, 7);
        check(got == want6522[i], "T6522_A on the A/C, T1 = " + std::to_string(n) +
              ": want " + hex(want6522[i]) + ", got " + hex(got));
    }
    // T6522_A_MA: sub-tests 0-2 pass, sub-test 3 reads $FE (expected $04).
    const uint8_t wantMega[4] = {0x01, 0x00, 0xFF, 0xFE};
    for (int i = 0; i < 4; ++i) {
        const uint8_t n = static_cast<uint8_t>(7 - i);
        const uint8_t got = t1ReadAfter(ma, n, 7);
        check(got == wantMega[i], "T6522_A on the MEGA Audio, T1 = " + std::to_string(n) +
              ": want " + hex(wantMega[i]) + ", got " + hex(got));
    }
    if (g_failures == 0) std::printf("  ok: T6522_A — $04 on the A/C, $FE on the MEGA Audio\n");
}

// ── 3. T6522_B / T6522_B_MA ───────────────────────────────────────────────
void testT6522B()
{
    MockingboardCard ac(4), ma(4, Variant::MegaAudio);
    uint8_t hi[2];
    int k = 0;
    for (MockingboardCard* c : {&ac, &ma}) {
        c->slotRomWrite(0x0B, 0x00);
        c->slotRomWrite(0x04, 0x00);                 // T1C = T1L = $0000
        c->slotRomWrite(0x05, 0x00);
        c->advanceCycles(0x930C);                    // WAIT $9301 + the opcodes
        hi[k++] = c->slotRomRead(0x05);
    }
    check(hi[0] == 0x00 || hi[0] == 0xFF,
          "T6522_B on the A/C: T1CH must be $00 or $FF, got " + hex(hi[0]));
    check(hi[1] == 0x6C, "T6522_B_MA: the MEGA Audio counts a $0000 latch as $FFFF — "
                         "T1CH $6C expected, got " + hex(hi[1]));
    if (g_failures == 0) std::printf("  ok: T6522_B — %s on the A/C, $6C on the MEGA Audio\n",
                                     hex(hi[0]).c_str());
}

// ── 4. Register read-backs ────────────────────────────────────────────────
void testReadBacks()
{
    MockingboardCard ac(4), ma(4, Variant::MegaAudio);
    for (MockingboardCard* c : {&ac, &ma}) {
        c->slotRomWrite(0x0E, 0xC0);                 // IER: T1
        c->slotRomWrite(0x08, 0x34);                 // T2 = $1234
        c->slotRomWrite(0x09, 0x12);
        c->slotRomWrite(0x03, 0x00);                 // DDRA = inputs
        c->slotRomWrite(0x02, 0x00);                 // DDRB = inputs
    }
    check(ac.slotRomRead(0x0E) == 0xC0, "A/C: IER reads bit 7 set");
    check(ma.slotRomRead(0x0E) == 0x40, "MEGA Audio: IER reads bit 7 clear (mb-audit #9)");
    check(ac.slotRomRead(0x09) == 0x12, "A/C: T2CH reads the counter");
    check(ma.slotRomRead(0x08) == 0xFF && ma.slotRomRead(0x09) == 0x00,
          "MEGA Audio: T2 reads $00FF (mb-audit #9)");
    check(ac.slotRomRead(0x01) == 0xFF && ac.slotRomRead(0x00) == 0xFF,
          "A/C: input pins read pulled high");
    check(ma.slotRomRead(0x01) == 0x00 && ma.slotRomRead(0x00) == 0x00 &&
          ma.slotRomRead(0x0F) == 0x00,
          "MEGA Audio: IRA / IRB / ORANH read $00");
    check(ac.peekViaRegister(0, 0x0E) == 0xC0 && ma.peekViaRegister(0, 0x0E) == 0x40,
          "the panel's peek shows what the guest reads");

    // An AY register read (latch R7, DDRA in, READ, LDA ORA): the A/C's
    // AY-3-8913 answers, the MEGA Audio "just returns 00" (mb-audit #9).
    uint8_t got[2];
    int k = 0;
    for (MockingboardCard* c : {&ac, &ma}) {
        c->slotRomWrite(0x02, 0x07); c->slotRomWrite(0x03, 0xFF);
        c->slotRomWrite(0x00, 0x00); c->slotRomWrite(0x00, 0x04);   // reset, release
        c->slotRomWrite(0x01, 0x07); c->slotRomWrite(0x00, 0x07); c->slotRomWrite(0x00, 0x04);
        c->slotRomWrite(0x01, 0x2A); c->slotRomWrite(0x00, 0x06); c->slotRomWrite(0x00, 0x04);
        c->slotRomWrite(0x01, 0x07); c->slotRomWrite(0x00, 0x07); c->slotRomWrite(0x00, 0x04);
        c->slotRomWrite(0x03, 0x00);                 // DDRA = inputs
        c->slotRomWrite(0x00, 0x05);                 // READ
        got[k++] = c->slotRomRead(0x01);
        c->slotRomWrite(0x00, 0x04);
    }
    check(got[0] == 0x2A, "A/C: the AY reads R7 back, got " + hex(got[0]));
    check(got[1] == 0x00, "MEGA Audio: the AY read returns $00, got " + hex(got[1]));
    if (g_failures == 0) std::printf("  ok: IER, T2, IRA/IRB and the AY read as measured\n");
}

// ── 5. One beam column later ──────────────────────────────────────────────
// A T1 one-shot interrupts a NOP slide; the handler reads T1CL and burns
// exactly `T1CL - base` extra cycles (DIX loader.a's `.T1sync`, DEX / BPL
// pairs — sixteen here, for margin), so its STA $C055 lands at a fixed distance from the
// counter's reload whatever instruction the interrupt broke into. The MEGA
// Audio reloads one cycle later: PAGE2 is thrown one cycle later.
uint64_t page2Cycle(Variant v)
{
    Rig r(v);
    std::vector<uint8_t> prog = {
        0x78,                         // SEI
        0xA9, 0x00, 0x8D, 0x0B, 0xC4, // ACR one-shot
        0xA9, 0xC0, 0x8D, 0x0E, 0xC4, // IER T1
        0xA9, 0x40, 0x8D, 0x04, 0xC4, // T1 latch low $40
        0xA9, 0x00, 0x8D, 0x05, 0xC4, // arm
        0x58,                         // CLI
    };
    for (int i = 0; i < 120; ++i) prog.push_back(0xEA);
    const uint16_t stop = static_cast<uint16_t>(0x0300 + prog.size());
    prog.push_back(0x4C);
    prog.push_back(static_cast<uint8_t>(stop & 0xFF));
    prog.push_back(static_cast<uint8_t>(stop >> 8));
    for (size_t i = 0; i < prog.size(); ++i)
        r.mem.memWrite(static_cast<uint16_t>(0x0300 + i), prog[i]);

    std::vector<uint8_t> h = {
        0xAD, 0x04, 0xC4,             // LDA $C404   T1CL (acks IFR.T1)
        0x38,                         // SEC
        0xE9, 44,                     // SBC #44: X = 8 or 9 here
        0xAA,                         // TAX
    };
    for (int i = 0; i < 16; ++i) { h.push_back(0xCA); h.push_back(0x10); h.push_back(0x00); }
    h.insert(h.end(), {0x8D, 0x55, 0xC0,   // STA $C055   PAGE2
                       0x40});             // RTI
    for (size_t i = 0; i < h.size(); ++i)
        r.mem.memWrite(static_cast<uint16_t>(0x0400 + i), h[i]);
    r.irqVector(0x0400);

    r.mem.resetSoftSwitches();
    r.mem.beginVideoEventFrame();
    if (!r.runTo(stop)) { check(false, "the beam program did not finish"); return 0; }
    for (const auto& e : r.mem.takeVideoEvents())
        if (e.kind == Memory::VideoEventKind::Page2 && e.value) return e.emuCycle;
    check(false, "no PAGE2 event was recorded");
    return 0;
}

void testOneBeamColumnLater()
{
    const uint64_t ac = page2Cycle(Variant::AC);
    const uint64_t ma = page2Cycle(Variant::MegaAudio);
    check(ma == ac + 1, "the de-jittered PAGE2 must land exactly one cycle later on the "
                        "MEGA Audio: A/C at " + std::to_string(ac) + ", MEGA Audio at " +
                        std::to_string(ma));
    if (g_failures == 0)
        std::printf("  ok: PAGE2 at cycle %llu on the A/C, %llu on the MEGA Audio\n",
                    static_cast<unsigned long long>(ac), static_cast<unsigned long long>(ma));
}

// ── 6. Snapshot, key, 4c refusal ──────────────────────────────────────────
void testIdentity()
{
    MockingboardCard ma(4, Variant::MegaAudio);
    ma.slotRomWrite(0x0B, 0x00);
    ma.slotRomWrite(0x04, 0x02);
    ma.slotRomWrite(0x05, 0x00);
    ma.advanceCycles(5);                             // T1 on its $FFFE cycle
    std::vector<uint8_t> blob;
    ma.appendSnapshotState(blob);
    check(blob.size() > 4 && blob[4] == static_cast<uint8_t>(Variant::MegaAudio),
          "the blob's variant byte names the MEGA Audio");
    MockingboardCard back(4, Variant::MegaAudio);
    back.loadSnapshotState(blob.data(), blob.size());
    std::vector<uint8_t> again;
    back.appendSnapshotState(again);
    check(again == blob, "a MEGA Audio snapshot re-appends byte for byte");
    check(back.slotRomRead(0x05) == ma.slotRomRead(0x05),
          "the restored T1 reads as the live one");
    check(pom2::SlotConfigurationCoordinator::isMultiInstance("megaaudio"),
          "two MEGA Audio Mockingboards may be plugged");
    ma.setMockingboard4c(true);
    check(!ma.isMockingboard4c(), "a MEGA Audio is a slot card, never the //c's 4c");
    if (g_failures == 0) std::printf("  ok: snapshot, catalog key, no 4c\n");
}

}  // namespace

int main()
{
    testControlWindow();
    testDetectMegaAudioCard();
    testT6522A();
    testT6522B();
    testReadBacks();
    testOneBeamColumnLater();
    testIdentity();
    if (g_failures) {
        std::printf("mockingboard_megaaudio: %d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("mockingboard_megaaudio OK");
    return 0;
}

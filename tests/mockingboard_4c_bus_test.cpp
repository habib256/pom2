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

// mockingboard_4c_bus — the Mockingboard 4c's single 6522 (2026-11-29).
//
// The //c's Mockingboard 4c (and the //c Plus's 4c+) has ONE 6522 behind
// both halves of $C400-$C4FF, and its two AY-3-8912s share that 6522's
// port A as their data bus; A7 of the ORB store says which AY a function
// is meant for. POM2 used to seat a two-VIA Mockingboard A/C there, which
// mb-audit identifies as a "C", not an "M4C". Evidence and grades:
// `MockingboardCard::setMockingboard4c`. ROM-free: the card on its own.
//
//   1. Both halves are the same 6522 ([A] mb-audit's DDR mirror test).
//   2. One IRQ source: a T1 armed through $C404 is enabled through $C48E.
//   3. Programming the AYs one after the other reaches each (DIGIDREAM
//      v0.06's //c player, [A]).
//   4. "Open both, send both, close both" with DIFFERENT data leaves both
//      AYs with the last byte — the "mono" French Touch report for the real
//      card ([A] DIX MENU/player_fym.a; Grouik, e-mail of 2026-11-29). The
//      two-VIA card plays it in stereo.
//   5. The same sequence with the SAME data (DIX's menu player as shipped)
//      still sets both AYs — the DIX menu keeps its music on a //c.
//   6. A snapshot taken with an AY function open resumes it: the steering
//      lives in each AY's `prevCommand`, which the blob carries.

#include "Mockingboard.h"
#include "SystemProfile.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
void check(bool ok, const std::string& what)
{
    if (!ok) { std::printf("FAIL: %s\n", what.c_str()); ++g_failures; }
}

// PB0 = BC1, PB1 = BDIR, PB2 = /RESET (active low).
constexpr uint8_t kInactive = 0x04;
constexpr uint8_t kWrite    = 0x06;
constexpr uint8_t kLatch    = 0x07;

// Offsets in the $Cn page: half 0 = $Cn00 (AY1), half 1 = $Cn80 (AY2).
uint8_t orb(int half) { return static_cast<uint8_t>(half ? 0x80 : 0x00); }
uint8_t ora(int half) { return static_cast<uint8_t>(half ? 0x81 : 0x01); }

/// The set-up every driver does (DIX loader.a RESET_AY): both ports as
/// outputs, then reset and release each AY through its own half.
void init(MockingboardCard& c)
{
    c.slotRomWrite(0x03, 0xFF);  c.slotRomWrite(0x02, 0x07);
    c.slotRomWrite(0x83, 0xFF);  c.slotRomWrite(0x82, 0x07);
    for (int h = 0; h < 2; ++h) {
        c.slotRomWrite(orb(h), 0x00);          // /RESET low
        c.slotRomWrite(orb(h), kInactive);
    }
}

/// One register store, opened, written and closed through one half.
void ayWrite(MockingboardCard& c, int half, uint8_t reg, uint8_t v)
{
    c.slotRomWrite(ora(half), reg);
    c.slotRomWrite(orb(half), kLatch);
    c.slotRomWrite(orb(half), kInactive);
    c.slotRomWrite(ora(half), v);
    c.slotRomWrite(orb(half), kWrite);
    c.slotRomWrite(orb(half), kInactive);
}

/// French Touch's "both at once" store (DIX MENU/player_fym.a, literally,
/// but with a separate byte for each AY): both latched, both data bytes
/// written, both strobed, both closed.
void bothOpenWrite(MockingboardCard& c, uint8_t reg, uint8_t v1, uint8_t v2)
{
    c.slotRomWrite(0x01, reg);       c.slotRomWrite(0x81, reg);
    c.slotRomWrite(0x00, kLatch);    c.slotRomWrite(0x80, kLatch);
    c.slotRomWrite(0x00, kInactive); c.slotRomWrite(0x01, v1);
    c.slotRomWrite(0x80, kInactive); c.slotRomWrite(0x81, v2);
    c.slotRomWrite(0x00, kWrite);    c.slotRomWrite(0x80, kWrite);
    c.slotRomWrite(0x00, kInactive); c.slotRomWrite(0x80, kInactive);
}

std::unique_ptr<MockingboardCard> make4c()
{
    auto c = std::make_unique<MockingboardCard>(3);
    c->setMockingboard4c(true);
    init(*c);
    return c;
}

// [A] tomcw/mb-audit #22, comment 4534842505. Same PSG, with
// and without another address latch between the write and read.
void testCoarseReadback()
{
    auto c = make4c();
    for (bool held : {false, true}) {
        if (held) c->setAyChip(pom2::Ay3_8910::Chip::HeldCoarse);
        for (int h : {0, 1}) {
            auto read = [&]() {
                c->slotRomWrite(3, 0);
                c->slotRomWrite(orb(h), 5);
                const auto value = c->slotRomRead(ora(h));
                c->slotRomWrite(orb(h), kInactive);
                c->slotRomWrite(3, 0xFF);
                return value;
            };
            for (uint8_t r : {1, 3, 5}) {
                for (uint8_t v : {0x1F, 0x3F, 0x7F, 0xFF}) {
                    ayWrite(*c, h, r, v);
                    check(read() == (held ? v : 15), "coarse read without relatch");
                    ayWrite(*c, h, r, v);
                    c->slotRomWrite(ora(h), r);
                    c->slotRomWrite(orb(h), kLatch);
                    c->slotRomWrite(orb(h), kInactive);
                    check(read() == 15, "coarse read after relatch");
                }
            }
            ayWrite(*c, h, 6, 0xFF);
            check(read() == 31, "noise register unchanged");
        }
    }
}

void testResetEdges()
{
    auto c = make4c();
    const auto start = c->inspectAy(0).count;
    c->slotRomWrite(orb(0), 0);
    c->slotRomWrite(orb(0), 0);   // held reset
    c->slotRomWrite(orb(0), kInactive);
    c->slotRomWrite(orb(0), 0);
    c->slotRomWrite(orb(1), kInactive); // steering also releases AY1
    c->slotRomWrite(orb(0), 0);
    check(c->inspectAy(0).count == start + 3, "4c: one audio event per falling reset edge");
}

void testOneViaBehindBothHalves()
{
    auto c = make4c();
    check(c->isMockingboard4c(), "setMockingboard4c(true) did not take");
    c->slotRomWrite(0x82, 0x69);                     // DDRB through $C482
    c->slotRomWrite(0x83, 0x96);                     // DDRA through $C483
    check(c->slotRomRead(0x02) == 0x69 && c->slotRomRead(0x03) == 0x96,
          "4c: DDRB/DDRA written through $C48x must read back through $C40x "
          "(mb-audit DetectMB4CorEchoPlusorSDM)");
    check(c->peekViaRegister(1, 2) == 0x69,
          "4c: the panel's second column must show the same 6522");
    c->slotRomWrite(0x02, 0x07); c->slotRomWrite(0x03, 0xFF);

    // The two-VIA card keeps them apart.
    MockingboardCard ac(4);
    ac.slotRomWrite(0x02, 0x07);
    ac.slotRomWrite(0x82, 0x69);
    check(ac.slotRomRead(0x02) == 0x07, "Mockingboard A/C: VIA1 DDRB changed by a $Cn82 store");
    if (g_failures == 0) std::printf("  ok: one 6522 behind $C400 and $C480\n");
}

void testOneIrqSource()
{
    auto c = make4c();
    c->slotRomWrite(0x0B, 0x00);                     // ACR: T1 one-shot
    c->slotRomWrite(0x8E, 0xC0);                     // IER: T1, through $C48E
    c->slotRomWrite(0x04, 0x10);                     // T1 = $0010 through $C404
    c->slotRomWrite(0x05, 0x00);
    c->advanceCycles(40);
    check(c->isIrqAsserted(), "4c: T1 armed at $C404 with IER set at $C48E must interrupt");
    const auto diagnostics = c->captureDiagnostics();
    check(diagnostics.chip[0].viaIrq && !diagnostics.chip[1].viaIrq,
          "4c diagnostics must report the IRQ on the one physical VIA");
    check((c->slotRomRead(0x8D) & 0xC0) == 0xC0, "4c: IFR read through $C48D must show T1");
    (void)c->slotRomRead(0x84);                      // T1CL through $C484 clears it
    c->advanceCycles(1);
    check(!c->isIrqAsserted(), "4c: reading T1CL through $C484 must clear the one T1 flag");

    MockingboardCard ac(4);
    ac.slotRomWrite(0x0B, 0x00);
    ac.slotRomWrite(0x8E, 0xC0);                     // VIA2's IER
    ac.slotRomWrite(0x04, 0x10);                     // VIA1's T1
    ac.slotRomWrite(0x05, 0x00);
    ac.advanceCycles(40);
    check(!ac.isIrqAsserted(), "Mockingboard A/C: VIA1's T1 must not interrupt through VIA2's IER");
    if (g_failures == 0) std::printf("  ok: one T1, one IER, one IRQ\n");
}

void testSequentialProgrammingReachesEachAy()
{
    auto c = make4c();
    ayWrite(*c, 0, 0, 0x11);
    ayWrite(*c, 1, 0, 0x22);
    ayWrite(*c, 0, 7, 0x38);
    ayWrite(*c, 1, 7, 0x3E);
    check(c->getAyRegister(0, 0) == 0x11 && c->getAyRegister(1, 0) == 0x22,
          "4c: AY1 / AY2 programmed one after the other must each keep their own R0");
    check(c->getAyRegister(0, 7) == 0x38 && c->getAyRegister(1, 7) == 0x3E,
          "4c: AY1 / AY2 programmed one after the other must each keep their own R7");
    check(c->getAyWriteCount(0) == 2 && c->getAyWriteCount(1) == 2,
          "4c: one store per register and per AY, no stray strobe");
    c->slotRomWrite(ora(1), 9);
    c->slotRomWrite(orb(1), kLatch);
    const auto diagnostics = c->captureDiagnostics();
    check(diagnostics.chip[0].selectedAyRegister == 7 && diagnostics.chip[0].ayCommand == 0 &&
          diagnostics.chip[1].selectedAyRegister == 9 && diagnostics.chip[1].ayCommand == 3,
          "4c diagnostics must keep the register latch and command of each AY separate");
    if (g_failures == 0) std::printf("  ok: open-send-close per AY reaches each AY\n");
}

void testBothOpenWithTwoBytesIsMono()
{
    auto c = make4c();
    bothOpenWrite(*c, 0, 0x11, 0x22);
    check(c->getAyRegister(0, 0) == 0x22 && c->getAyRegister(1, 0) == 0x22,
          "4c: 'open both, send both, close both' must leave both AYs with the "
          "last byte (French Touch: mono on a real MB4c), got AY1 R0=" +
          std::to_string(c->getAyRegister(0, 0)) + " AY2 R0=" +
          std::to_string(c->getAyRegister(1, 0)));

    MockingboardCard ac(4);
    init(ac);
    bothOpenWrite(ac, 0, 0x11, 0x22);
    check(ac.getAyRegister(0, 0) == 0x11 && ac.getAyRegister(1, 0) == 0x22,
          "Mockingboard A/C: the both-open sequence must stay stereo");
    if (g_failures == 0) std::printf("  ok: both-open with two bytes is mono on a 4c, stereo on an A/C\n");
}

void testBothOpenWithOneByteStillPlays()
{
    auto c = make4c();
    for (uint8_t r = 0; r < 14; ++r) {
        const uint8_t v = static_cast<uint8_t>(0x30 + r);
        bothOpenWrite(*c, r, v, v);
    }
    bool same = true;
    for (int r = 0; r < 14; ++r)
        same = same && c->getAyRegister(0, r) == 0x30 + r &&
                       c->getAyRegister(1, r) == 0x30 + r;
    check(same, "4c: DIX's menu player (one byte for both AYs, both open) "
                "must still set every register of both AYs");
    if (g_failures == 0) std::printf("  ok: both-open with one byte sets both AYs\n");
}

void testSnapshotResumesAnOpenFunction()
{
    auto live = make4c();
    ayWrite(*live, 0, 1, 0x05);
    live->slotRomWrite(0x81, 0x01);                  // AY2: latch R1, left open
    live->slotRomWrite(0x80, kLatch);
    std::vector<uint8_t> blob;
    live->appendSnapshotState(blob);

    MockingboardCard restored(3);
    restored.setMockingboard4c(true);
    restored.loadSnapshotState(blob.data(), blob.size());
    std::vector<uint8_t> again;
    restored.appendSnapshotState(again);
    check(again == blob, "4c: a restore must re-append the same blob");

    for (MockingboardCard* c : { live.get(), &restored }) {
        c->slotRomWrite(0x80, kInactive);
        c->slotRomWrite(0x81, 0x09);
        c->slotRomWrite(0x80, kWrite);
        c->slotRomWrite(0x80, kInactive);
    }
    check(live->getAyRegister(1, 1) == 0x09 && restored.getAyRegister(1, 1) == 0x09,
          "4c: the store begun before the snapshot must land in AY2 R1 on both cards");
    check(restored.getAyRegister(0, 1) == 0x05,
          "4c: AY1 must not take AY2's byte after a restore");
    if (g_failures == 0) std::printf("  ok: a snapshot resumes an open AY function\n");
}

/// 7. Which machines seat the 4c: the //c-class internal connector — //c,
/// //c PAL and //c Plus (the 4c+, which mb-audit #39 measured), slot 3 —
/// and nothing else. Slot Config and a session restore both ask
/// pom2::isIicExpansionConnector; pom2_core_api pins the SDK's side.
void testWhichMachinesSeatThe4c()
{
    using pom2::SystemProfile;
    for (SystemProfile p : { SystemProfile::AppleIIc, SystemProfile::AppleIIcPAL,
                             SystemProfile::AppleIIcPlus }) {
        const auto& cfg = pom2::profileConfig(p);
        check(pom2::isIicExpansionConnector(cfg, 3),
              std::string(cfg.key) + ": slot 3 must be the internal connector (the 4c)");
        for (int s : {1, 2, 4, 5, 6, 7})
            check(!pom2::isIicExpansionConnector(cfg, s),
                  std::string(cfg.key) + ": only slot 3 is the internal connector");
        check(pom2::slotCardSettingKey(cfg, 3) == "iic_expansion_card",
              std::string(cfg.key) + ": the connector keeps its own settings key");
    }
    for (SystemProfile p : { SystemProfile::AppleIIPlus, SystemProfile::AppleIIe,
                             SystemProfile::AppleIIePAL }) {
        const auto& cfg = pom2::profileConfig(p);
        check(!pom2::isIicExpansionConnector(cfg, 3),
              std::string(cfg.key) + ": a slotted machine's slot 3 is a slot");
    }
    if (g_failures == 0) std::printf("  ok: //c, //c PAL and //c Plus seat the 4c, nothing else\n");
}

}  // namespace

int main()
{
    testWhichMachinesSeatThe4c();
    testCoarseReadback();
    testResetEdges();
    testOneViaBehindBothHalves();
    testOneIrqSource();
    testSequentialProgrammingReachesEachAy();
    testBothOpenWithTwoBytesIsMono();
    testBothOpenWithOneByteStillPlays();
    testSnapshotResumesAnOpenFunction();
    if (g_failures) {
        std::printf("mockingboard_4c_bus: %d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("mockingboard_4c_bus OK");
    return 0;
}

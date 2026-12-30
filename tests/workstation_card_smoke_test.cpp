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

// WorkstationCard — the card as it actually plugs, not as a harness.
//
// `scc8530_workstation_firmware` proved the SCC by driving the firmware over
// a shimmed flat bus. This is the same firmware over the card's REAL bus:
// `Memory::ForeignBus`, the card's own RAM, its `$7x00` I/O, its interval
// timer and its `$7C00` ROM banking, paced through `advanceCycles` exactly as
// the slot bus paces it in a running machine. If the map in
// `WorkstationCard.h` is wrong anywhere, this is where it shows.
//
// ROM-gated: SKIPs cleanly when roms/341-0358-A.bin is absent.

#include "M6502.h"
#include "Memory.h"
#include "SlotBus.h"
#include "SlotPeripheral.h"
#include "WorkstationCard.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

namespace {

std::string findRom()
{
    for (const char* p : { "roms/341-0358-A.bin", "../roms/341-0358-A.bin",
                           "../../roms/341-0358-A.bin", "roms/341-0358-a.bin",
                           "../roms/341-0358-a.bin", "../../roms/341-0358-a.bin" }) {
        std::ifstream f(p, std::ios::binary);
        if (f.good()) return p;
    }
    return {};
}

/// Give the card the cycle budget of `frames` PAL-ish frames, in the same
/// ~4096-cycle chunks the CPU worker hands the slot bus.
void runFrames(pom2::WorkstationCard& card, int frames)
{
    for (int f = 0; f < frames; ++f)
        for (int c = 0; c < 5; ++c)
            card.advanceCycles(4096);
}

/// Which way the firmware's reset routine went. A one-cycle budget runs at
/// most one card instruction (`cpuDebt_` absorbs the rest), so stepping
/// that way sees every PC the card passes through.
struct ResetPath { bool warm = false, cold = false, reached = false; };

ResetPath traceResetPath(pom2::WorkstationCard& card, uint16_t stopPc)
{
    ResetPath p;
    // The reset routine runs the POST (ROM checksum, RAM test, SCC
    // loopback) before $C181: a few million card cycles, one per call.
    for (long i = 0; i < 20000000L; ++i) {
        const uint16_t pc = card.cardPc();
        if (pc == pom2::WorkstationCard::kWarmStartPc) p.warm = true;
        if (pc == pom2::WorkstationCard::kColdStartPc) p.cold = true;
        if (pc == stopPc) { p.reached = true; break; }
        card.advanceCycles(1);
    }
    return p;
}

} // namespace

// An asynchronous call (InstallTimer) ends by an interrupt on the Apple II, whose
// handler calls $Cn19; without it the card's 65C02 waited at $C533 for ever.
static bool asyncCallCompletes(const std::string& romPath)
{
    Memory host;
    M6502 cpu(&host);
    host.setCpu(&cpu);
    host.clearRam();
    host.resetSoftSwitches();
    host.setIIEMode(true);
    if (!host.loadAppleIIRom("roms/apple2e.rom", false)) { std::printf("  (no //e ROM: async call not run)\n"); return true; }
    auto plugged = std::make_unique<pom2::WorkstationCard>(4);
    if (!plugged->loadRom(romPath)) return false;
    host.slotBus().plug(4, std::move(plugged));
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();
    for (int i = 0; i < 1200; ++i) host.advanceCycles(4096 * 5);
    const auto poke = [&](uint16_t a, std::initializer_list<int> b) { for (int v : b) host.writeRamUnchecked(a++, uint8_t(v)); };
    poke(0x9000, { 0x80, 0x04, 0, 0, 0x20, 0x03, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0 });
    poke(0x0320, { 0xEE, 0x40, 0x03, 0x60 });                                   // completion: INC $0340
    poke(0x0340, { 0, 0 });
    poke(0x0350, { 0xEE, 0x41, 0x03, 0x8A, 0x48, 0x98, 0x48, 0x20, 0x19, 0xC4,  // handler: JSR $C419
                   0x68, 0xA8, 0x68, 0xAA, 0xA5, 0x45, 0x40 });
    poke(0x03FE, { 0x50, 0x03 });
    poke(0x0300, { 0x20, 0x14, 0xC4, 0x42, 0x00, 0x90, 0x58, 0x4C, 0x07, 0x03 });
    cpu.setProgramCounter(0x0300);
    cpu.setStackPointer(0xF8);
    for (long i = 0; i < 6'000'000 && !host.memRead(0x0340); ++i) cpu.step();
    for (long i = 0; i < 400'000; ++i) cpu.step();
    const int done = host.memRead(0x0340), interrupts = host.memRead(0x0341);
    const bool ok = done == 1 && interrupts >= 1 && interrupts < 10 && cpu.getIrqSourceMask() == 0;
    std::printf("  %s: asynchronous call: %d completion, %d interrupts\n", ok ? "ok" : "FAIL", done, interrupts);
    return ok;
}

/// The card's 65C02 is a G65SC02: $07 and $0F, RMB0 and BBR0 on a Rockwell
/// part, are one-byte NOPs, so the INC after each of them runs.
static void cardCpuHasNoRockwellOpcodes()
{
    std::vector<uint8_t> rom(0x10000, 0xEA);
    const uint8_t code[] = {0xA9, 0xFF, 0x85, 0x10, 0x85, 0xE6,   // LDA #$FF, STA $10, STA $E6
                            0x64, 0x11, 0x64, 0x12,               // STZ $11, STZ $12
                            0x07, 0xE6, 0x11,                     // NOP, INC $11
                            0x0F, 0xE6, 0x12,                     // NOP, INC $12
                            0x80, 0xFE};                          // BRA *
    std::copy(std::begin(code), std::end(code), rom.begin() + 0xC000);
    rom[0xFFFC] = 0x00; rom[0xFFFD] = 0xC0;
    pom2::WorkstationCard card(4);
    assert(card.installRom(rom));
    card.advanceCycles(400);
    assert(card.cardRam(0x10) == 0xFF && card.cardRam(0xE6) == 0xFF);
    assert(card.cardRam(0x11) == 1 && card.cardRam(0x12) == 1);
}

int main()
{
    cardCpuHasNoRockwellOpcodes();
    const std::string romPath = findRom();
    if (romPath.empty()) {
        std::printf("workstation_card_smoke: SKIP "
                    "(roms/341-0358-A.bin not found)\n");
        return 77;   // ctest SKIP_RETURN_CODE
    }
    // The ATINIT driver-call case below needs the //e ROM too. It used to
    // probe for it in the middle of the run, print "(skipped ...)" and fall
    // through to `return 0` — a run that did NOT exercise the two-CPU
    // handshake reported PASS, which is exactly the honesty the global
    // SKIP_RETURN_CODE 77 exists to prevent. Probe it here, once, and skip
    // the whole binary the way the card ROM does.
    {
        std::ifstream f("roms/apple2e.rom", std::ios::binary);
        if (!f.good()) {
            std::printf("workstation_card_smoke: SKIP "
                        "(roms/apple2e.rom not found — the $Cn14 driver-call "
                        "case cannot run)\n");
            return 77;
        }
    }

    // ─── A card with no firmware is inert, and says so ───────────────────
    {
        pom2::WorkstationCard bare(4);
        assert(!bare.romLoaded());
        assert(bare.slotRomRead(0x00) == 0xFF);
        assert(bare.expansionRomRead(0x000) == 0xFF);
        bare.advanceCycles(4096);           // must not crash with no CPU
        std::printf("  ok: a card with no ROM is inert\n");
    }

    pom2::WorkstationCard card(4);
    assert(card.loadRom(romPath));
    assert(card.romLoaded());

    // Reset leaves the card CPU on the dump's own vector, running the upper
    // 32 KiB half.
    assert(card.cardPc() == 0xC000);
    assert(card.romHighHalf());
    std::printf("  ok: cold reset enters $C000 in the high ROM half\n");

    // Collect LLAP frames from the start: the card's node-address
    // acquisition burst happens in the first 3 s, before anything below runs
    // (node acquired at ~2.9 s since the card runs at Q3, 2026-12-17; ~5.5 s
    // when it ran at phi0).
    std::vector<std::vector<uint8_t>> frames;
    card.scc().setFrameCallback([&](int ch, const std::vector<uint8_t>& f) {
        assert(ch == pom2::Scc8530Device::CHAN_A);
        frames.push_back(f);
    });

    // ─── The firmware boots ──────────────────────────────────────────────
    // The self-test and the far-call trampoline checked further down came
    // at ~4 s and ~5.3 s when the card ran at phi0, sooner at Q3, so give it
    // 8 and leave margin either side.
    runFrames(card, 400);

    assert(!card.cardHalted() && "the card CPU executed STP — it ran off the map");
    assert(card.cardPc() != pom2::WorkstationCard::kPostHaltPc &&
           "the firmware halted at its POST error loop");
    assert(card.postErrors() == 0x00 && "the firmware reported a POST failure");
    assert(card.statusCode() != 0x04 && "$7000 holds the POST failure code");
    assert(card.postPassed());
    std::printf("  ok: the card's 65C02 completed the power-on self-test "
                "(PC=$%04X, status code $%02X)\n",
                card.cardPc(), card.statusCode());

    // ─── ...and configures the SCC for LocalTalk ─────────────────────────
    const auto& scc = card.scc();
    const int A = pom2::Scc8530Device::CHAN_A;
    assert((scc.peekWr(A, 4) & 0x30) == 0x20 && "WR4 should select SDLC");
    assert((scc.peekWr(A, 4) & 0xC0) == 0x00 && "SDLC needs the x1 clock");
    assert((scc.peekWr(A, 3) & 0x05) == 0x05 && "receiver + address search on");
    assert((scc.peekWr(A, 11) & 0x60) == 0x60 && "receive clock from the DPLL");
    assert(scc.txRate(A) == 230400 && "should end at the LocalTalk bit rate");
    std::printf("  ok: SCC left in SDLC at %u bit/s\n", scc.txRate(A));

    // ─── ...and then talks LocalTalk ─────────────────────────────────────
    // This is the end of the chain and the part no unit test could fake:
    // Apple's LAP driver, on the card's own CPU, through POM2's SDLC
    // framing, puts real LLAP frames on the wire. `0B 0B 81` is lapENQ —
    // LocalTalk node-address acquisition, where a node proposes an address
    // (here $0B) and asks whether anyone already owns it.
    assert(!frames.empty() && "the card should be transmitting LLAP frames");
    bool sawEnq = false, sawBroadcast = false;
    uint8_t node = 0;
    for (const auto& f : frames) {
        if (f.size() == 3 && f[0] == f[1] && f[2] == 0x81) { sawEnq = true; node = f[0]; }
        if (f.size() >= 3 && f[0] == 0xFF) sawBroadcast = true;
    }
    assert(sawEnq && "no lapENQ: the card is not acquiring a node address");
    assert(node != 0x00 && node != 0xFF && "a LocalTalk node ID is 1..254");
    // The SDLC address filter follows the node it chose, which is how the
    // card will only see frames meant for it.
    assert(scc.peekWr(A, 6) == node);
    assert(sawBroadcast && "the card should also broadcast once it has a node");
    std::printf("  ok: the card acquired LocalTalk node $%02X and sent %zu frames\n",
                node, frames.size());
    card.scc().setFrameCallback(nullptr);

    // ─── ...and publishes both to the Apple II ───────────────────────────
    // "ATLK" at $CnF9 is the card's identity on the bus — it is neither a
    // Pascal 1.1 device nor a ProDOS block device, so software finds it by
    // this and not by $Cn05/$Cn07. `workstation_card_cardcat` is the same
    // fact checked from outside, by real guest software.
    assert(card.signaturePublished() && "the ATLK signature is not on the bus");
    assert(card.slotRomRead(0xF9) == 'A' && card.slotRomRead(0xFA) == 'T' &&
           card.slotRomRead(0xFB) == 'L' && card.slotRomRead(0xFC) == 'K');
    // And the node it acquired is published at $CnF0, matching the SDLC
    // address filter the chip is running.
    assert(card.localTalkNode() == node);
    assert(card.slotRomRead(pom2::WorkstationCard::kPageNodeId) == node);
    std::printf("  ok: publishes \"ATLK\" at $CnF9 and node $%02X at $CnF0\n",
                card.localTalkNode());

    // ─── The ROM banking really banked ───────────────────────────────────
    // The far-call trampoline the firmware relocates to $42D1 writes $7C00,
    // and it is the only way the card reaches the other 32 KiB half. Its
    // presence in card RAM is the direct evidence, and the shape is fixed:
    // PHA / LDA $40BB / STA $7C00 / PLA / JSR $CC32.
    assert(card.cardRam(0x42D1) == 0x48 && "PHA");
    assert(card.cardRam(0x42D2) == 0xAD && "LDA abs");
    assert(card.cardRam(0x42D5) == 0x8D && "STA abs");
    assert(card.cardRam(0x42D6) == 0x00);
    assert(card.cardRam(0x42D7) == 0x7C && "…to $7C00, the bank select");
    std::printf("  ok: the RAM bank-switch trampoline is where the map says\n");

    // ─── The Apple II sees the shared page, both ways ────────────────────
    // $Cn00-$CnFF is card RAM $0200, so the firmware's own driver image is
    // what the host reads — and a host write lands in card RAM.
    bool nonZero = false;
    for (int i = 0; i < 256; ++i)
        if (card.slotRomRead(static_cast<uint8_t>(i)) != 0) { nonZero = true; break; }
    assert(nonZero && "the card should have published its driver page");
    for (int i = 0; i < 0x100; ++i)
        assert(card.slotRomRead(static_cast<uint8_t>(i)) ==
               card.cardRam(static_cast<uint16_t>(pom2::WorkstationCard::kSharedPage + i)));

    card.slotRomWrite(0xE7, 0xC4);          // what the driver does at $C80C
    assert(card.cardRam(pom2::WorkstationCard::kSharedPage + 0xE7) == 0xC4);
    std::printf("  ok: $Cn00 is a read/write window on card RAM $0200\n");

    // ─── The expansion ROM is the dump's own host-side driver ────────────
    // The `$Cn00` page enters this window with `JMP $CC00`, and $CC00 is
    // where the host-side prologue lives: CLD / PHP / SEI / LDA #$50 /
    // STA $C080,X. Getting the window's base wrong by $400 — which is what
    // it was until the driver call was actually driven — lands the host on a
    // block-copy loop instead and deadlocks the whole handshake, with no
    // symptom this test could otherwise see.
    assert(card.expansionRomRead(0x400) == 0xD8);   // CLD
    assert(card.expansionRomRead(0x401) == 0x08);   // PHP
    assert(card.expansionRomRead(0x402) == 0x78);   // SEI
    assert(card.expansionRomRead(0x403) == 0xA9);   // LDA #
    assert(card.expansionRomRead(0x404) == 0x50);   // …#$50
    assert(card.expansionRomRead(0x405) == 0x9D);   // STA abs,X
    assert(card.expansionRomRead(0x407) == 0xC0);   // …$C080,X
    std::printf("  ok: $C800-$CFFF serves the host-side driver "
                "(prologue at $CC00)\n");

    // ─── The host strobes are recorded, not invented ─────────────────────
    assert(card.hostStrobeLog().empty());
    assert(card.deviceSelectRead(0x0) == 0xFF);
    card.deviceSelectWrite(0x0, 0x71);
    assert(card.hostStrobeLog().size() == 2);
    assert(card.hostStrobeLog()[1].reg == 0x0 &&
           card.hostStrobeLog()[1].value == 0x71 &&
           card.hostStrobeLog()[1].write);
    std::printf("  ok: $C0nX accesses are logged\n");

    // ─── $C0n0 pages $C800-$CBFF, $7A00 the $Cn00 window ─────────────────
    // Below it, a window on card memory; $C0n0 is the card address >> 10.
    {
        assert(card.expansionRomRead(0x000) == card.rom()[0xC400]);   // page $31
        card.deviceSelectWrite(0x0, 0x50);                            // card $4000
        for (int i = 0; i < 0x400; ++i) {
            const uint16_t offset = static_cast<uint16_t>(i);
            const uint16_t ram = static_cast<uint16_t>(0x4000 + i);
            const uint8_t keep = card.cardRam(ram);
            uint8_t seen = 0;
            assert(card.expansionRomRead(offset) == keep);
            card.expansionRomWrite(offset, static_cast<uint8_t>(~keep));
            assert(card.cardRam(ram) == static_cast<uint8_t>(~keep));
            assert(card.peekExpansionRom(offset, seen) && seen == static_cast<uint8_t>(~keep));
            card.expansionRomWrite(offset, keep);
        }
        card.deviceSelectWrite(0x0, 0x40);                            // card $0000
        assert(card.expansionRomRead(0x2F9) == 'A' && "the ATLK of card $02F9");
        card.expansionRomWrite(0x400, 0x00);
        assert(card.expansionRomRead(0x400) == 0xD8 && "$CC00 is ROM");
        card.deviceSelectWrite(0x0, 0x71);
        card.expansionRomWrite(0x000, 0x00);
        assert(card.expansionRomRead(0x000) == card.rom()[0xC400]);
    }

    // $7A00 picks the page behind $Cn00: a small image writes 5 to it.
    {
        std::vector<uint8_t> image(pom2::WorkstationCard::kRomBytes, 0xEA);
        const uint8_t code[] = { 0xA9, 0x77, 0x8D, 0x34, 0x05,    // $0534 = $77
                                 0xA9, 0x05, 0x8D, 0x00, 0x7A,    // $7A00 = 5
                                 0x80, 0xFE };                    // BRA *
        for (std::size_t i = 0; i < sizeof code; ++i) image[0xC000 + i] = code[i];
        image[0xFFFC] = 0x00; image[0xFFFD] = 0xC0;
        pom2::WorkstationCard paged(4);
        assert(paged.installRom(std::move(image)));
        paged.slotRomWrite(0x34, 0x22);
        assert(paged.cardRam(0x0234) == 0x22 && "page 2 after a reset");
        paged.advanceCycles(4096);
        assert(paged.slotRomRead(0x34) == 0x77 && "$7A00 did not move the $Cn00 page");
    }
    std::printf("  ok: $C0n0 pages $C800-$CBFF, $7A00 moves the $Cn00 page\n");

    // ─── Snapshot round-trip ─────────────────────────────────────────────
    std::vector<uint8_t> blob;
    card.appendSnapshotState(blob);
    assert(!blob.empty());
    const uint16_t pcBefore  = card.cardPc();
    const uint8_t  ramBefore = card.cardRam(0x0200);

    const uint8_t wr4Before  = card.scc().peekWr(A, 4);
    const uint32_t rateBefore = card.scc().txRate(A);

    runFrames(card, 20);                    // move it on
    card.scc().reset();                     // and scramble the chip
    assert(card.scc().txRate(A) != rateBefore);

    // The card header and CPU/RAM can be complete while its nested SCC
    // blob is truncated or foreign. Refuse the WHOLE restore in that case.
    // Otherwise this mixes saved RAM/CPU with a reset/live serial chip.
    {
        std::vector<uint8_t> live, sccState;
        card.appendSnapshotState(live);
        card.scc().appendSnapshot(sccState);
        const auto sccOffset = live.size() - sccState.size();
        assert(live != blob);
        for (std::size_t n = sccOffset; n < blob.size(); ++n) {
            card.loadSnapshotState(blob.data(), n);
            std::vector<uint8_t> after;
            card.appendSnapshotState(after);
            assert(after == live && "truncated SCC partially restored the Workstation card");
        }
        for (std::size_t field : {sccOffset, sccOffset + 4}) {
            auto malformed = blob;
            malformed[field] = 0xFF; // SCC magic / unknown SCC version
            card.loadSnapshotState(malformed.data(), malformed.size());
            std::vector<uint8_t> after;
            card.appendSnapshotState(after);
            assert(after == live && "foreign SCC partially restored the Workstation card");
        }
    }

    card.loadSnapshotState(blob.data(), blob.size());
    assert(card.cardPc() == pcBefore);
    assert(card.cardRam(0x0200) == ramBefore);
    // The SCC's register file rides along, so a rewind does not land the
    // chip on its reset values and wait for the firmware to notice.
    assert(card.scc().peekWr(A, 4) == wr4Before);
    assert(card.scc().txRate(A) == rateBefore);

    // The pacing the blob leaves out (the CPU's debt, the clock remainder,
    // the card bus's cycle counter, the CPU's interrupt decision): a rewind frame records it beside the
    // blob and puts it back after it, exactly. Another card's is ignored.
    {
        const auto live = card.sessionPacing();
        const pom2::WorkstationCard::SessionPacing recorded{ 2, 1000, live.cardCycles + 5 };
        card.setSessionPacing(recorded);
        std::vector<uint8_t> pacing;
        card.appendReplayPacing(pacing);
        assert(pacing.size() == 4 + 4 * 8);
        card.loadSnapshotState(blob.data(), blob.size());
        assert(card.sessionPacing().cpuDebt == 0);  // a load starts the debt at zero
        card.loadReplayPacing(pacing.data(), pacing.size());
        const auto back = card.sessionPacing();
        assert(back.cpuDebt == 2 && back.cardAcc == 1000 && back.cardCycles == recorded.cardCycles);
        pacing[0] ^= 0xFF;
        card.setSessionPacing(live);
        card.loadReplayPacing(pacing.data(), pacing.size());
        assert(card.sessionPacing().cpuDebt == live.cpuDebt &&
               card.sessionPacing().cardCycles == live.cardCycles);
    }

    // A foreign blob must be ignored, not trusted: a slot can hold a
    // different card than it did when the snapshot was taken.
    std::vector<uint8_t> foreign(blob.size(), 0x5A);
    card.loadSnapshotState(foreign.data(), foreign.size());
    assert(card.cardPc() == pcBefore);
    card.loadSnapshotState(blob.data(), 8);         // truncated
    assert(card.cardPc() == pcBefore);

    // The version byte is a RANGE gate, not an equality test — the shape
    // `TranswarpCard` and `NoSlotClock` already use. A blob from a NEWER
    // build is refused (its tail is unknown); one at or below the current
    // version is read, because the fixed part has never changed shape.
    // Strict equality meant the next time the constant is bumped, every
    // blob already in the rewind ring would be dropped in silence and the
    // card would come back with stale RAM under a rewound machine.
    {
        const std::size_t kVersionByte = 4;         // right after the u32 magic
        const uint8_t     current      = blob[kVersionByte];
        assert(current >= 2 && "need a version above 1 to forge an older blob");

        // A newer blob: still refused.
        std::vector<uint8_t> newer = blob;
        newer[kVersionByte] = static_cast<uint8_t>(current + 1);
        runFrames(card, 20);
        const uint16_t movedPc = card.cardPc();
        assert(movedPc != pcBefore);
        card.loadSnapshotState(newer.data(), newer.size());
        assert(card.cardPc() == movedPc && "a newer blob must be refused");

        // Version 0 is not a version.
        std::vector<uint8_t> zero = blob;
        zero[kVersionByte] = 0;
        card.loadSnapshotState(zero.data(), zero.size());
        assert(card.cardPc() == movedPc && "version 0 must be refused");

        // An OLDER-but-readable blob restores. On the old strict-equality
        // gate this returned silently and the card kept its moved state.
        std::vector<uint8_t> older = blob;
        older[kVersionByte] = static_cast<uint8_t>(current - 1);
        card.loadSnapshotState(older.data(), older.size());
        assert(card.cardPc() == pcBefore &&
               "an older blob whose layout is unchanged must still restore");
        assert(card.cardRam(0x0200) == ramBefore);
    }
    std::printf("  ok: snapshot round-trips, rejects foreign/newer blobs, "
                "accepts older ones\n");

    // ─── Ctrl-Reset is a WARM start; power off/on is a cold one ──────────
    // [A] The bus RESET reaches the card's 65SC02 and its ROM-half latch
    // through a TL7705, and nothing reaches the SRAMs (markadev 820-0204-B
    // trace, docs/audits/reset-wiring-2026-11-29.md § 1). [C] The firmware
    // relies on it: $C0F9 tests a warm-start mark at $01FB-$01FD and jumps
    // through it at $C103, and it saves $084E / $0AE4 around its RAM test.
    // Until 2026-11-29 onReset zeroed all card RAM, so every reset was a
    // cold start ($C106) and those two bytes were lost; this case asserted
    // that wipe.
    {
        // Plant two values the firmware means to keep, the way a running
        // card would hold them. Card RAM starts at byte 5 of the blob.
        auto plant = [&](uint16_t addr, uint8_t v) {
            std::vector<uint8_t> b;
            card.appendSnapshotState(b);
            b[5 + addr] = v;
            card.loadSnapshotState(b.data(), b.size());
            assert(card.cardRam(addr) == v);
        };
        const uint8_t keep084E = card.cardRam(0x084E);
        const uint8_t keep0AE4 = card.cardRam(0x0AE4);
        plant(0x084E, 0x5A);
        plant(0x0AE4, 0xC3);

        card.onReset();
        assert(card.cardPc() == 0xC000);
        assert(card.romHighHalf());
        assert(card.cardRam(0x42D1) == 0x48 && "a bus reset must keep card RAM");
        // $C181 is just past the restore of the two saved bytes.
        const ResetPath warm = traceResetPath(card, 0xC181);
        assert(warm.reached && "the warm reset never got past the POST");
        assert(warm.warm && !warm.cold &&
               "Ctrl-Reset must take the firmware's warm path (JMP ($01FB))");
        assert(card.cardRam(0x084E) == 0x5A && card.cardRam(0x0AE4) == 0xC3 &&
               "the bytes the firmware saves across its RAM test must survive");
        plant(0x084E, keep084E);            // back to the card's own values
        plant(0x0AE4, keep0AE4);

        runFrames(card, 400);
        assert(card.postErrors() == 0x00 && "the firmware should re-pass its POST");
        assert(card.scc().txRate(A) == 230400);
        assert(card.signaturePublished());
        std::printf("  ok: Ctrl-Reset keeps card RAM and takes the warm path\n");

        plant(0x084E, 0x5A);
        card.onPowerCycle();
        assert(card.cardPc() == 0xC000);
        assert(card.romHighHalf());
        assert(card.cardRam(0x42D1) == 0x00 && "power loss clears card RAM");
        assert(card.cardRam(0x084E) == 0x00);
        const ResetPath cold = traceResetPath(card, 0xC181);
        assert(cold.reached && cold.cold && !cold.warm &&
               "a power cycle must take the firmware's cold path ($C106)");
        runFrames(card, 400);
        assert(card.postErrors() == 0x00 && "the firmware should re-pass its POST");
        assert(card.scc().txRate(A) == 230400);
        std::printf("  ok: a power cycle clears card RAM and takes the cold path\n");
    }

    // ─── It services a driver call the way AppleShare makes one ──────────
    // AppleShare's ATINIT calls the card at `$Cn14` in ProDOS-MLI style —
    // `JSR $Cn14 / .BYTE command / .WORD parameter-block` — with command
    // $42. Servicing it exercises the whole two-CPU handshake: the host
    // spins inside the shared page, the card releases it by writing `$38`
    // (`SEC`) over the `$18` (`CLC`) the host is executing, patches the
    // host's own `JMP` operands to steer it, streams bytes through `$CnEA`,
    // and finally lets the call return. Nothing here is POM2 talking to
    // itself: both sides are Apple's code.
    {
        Memory host;
        M6502  hostCpu(&host);
        host.clearRam();
        host.resetSoftSwitches();
        host.setIIEMode(true);
        // The file's presence was checked at the top (return 77); a failure
        // HERE is a real load failure, not a missing dump, so it must fail
        // the test rather than skip a case inside a passing run.
        assert(host.loadAppleIIRom("roms/apple2e.rom", false) &&
               "roms/apple2e.rom exists but would not load");
        {
            auto plugged = std::make_unique<pom2::WorkstationCard>(4);
            assert(plugged->loadRom(romPath));
            auto* live = plugged.get();
            host.slotBus().plug(4, std::move(plugged));
            hostCpu.setCpuMode(M6502::CpuMode::CMOS);
            hostCpu.hardReset();

            for (int i = 0; i < 1200; ++i) host.advanceCycles(4096 * 5);
            assert(live->postErrors() == 0x00);

            // JSR $C414 / .BYTE $42 / .WORD $9000 / JMP *
            const uint8_t stub[] = { 0x20, 0x14, 0xC4, 0x42, 0x00, 0x90,
                                     0x4C, 0x06, 0x03 };
            for (std::size_t i = 0; i < sizeof stub; ++i)
                host.writeRamUnchecked(static_cast<uint16_t>(0x300 + i), stub[i]);
            hostCpu.setProgramCounter(0x0300);
            hostCpu.setStackPointer(0xF8);

            bool returned = false;
            for (long n = 0; n < 4000000; ++n) {
                if (hostCpu.getProgramCounter() == 0x0306) { returned = true; break; }
                hostCpu.step();
            }

            assert(returned && "the driver call never returned — the handshake stalled");
            // The command byte reached the card through the shared page...
            assert(live->slotRomRead(0xDB) == 0x42);
            // ...and both rendezvous semaphores are back at rest ($18 is the
            // `CLC` opcode of the host's own spin loops).
            assert(live->slotRomRead(0x89) == 0x18);
            assert(live->slotRomRead(0xA9) == 0x18);
            // A completed transaction, not a runaway: the strobe log stays
            // far below its 4096 cap.
            assert(live->hostStrobeLog().size() < 500);
            std::printf("  ok: serviced an ATINIT-style $Cn14 call "
                        "(cmd $42, %zu strobes)\n", live->hostStrobeLog().size());

            // GetInfo (block: async 0, command 2) must bring the answers back:
            // the ROM version (dump $8000/$8001) and the node number.
            const uint8_t block[16] = { 0x00, 0x02 };
            for (std::size_t i = 0; i < sizeof block; ++i)
                host.writeRamUnchecked(static_cast<uint16_t>(0x9000 + i), block[i]);
            hostCpu.setProgramCounter(0x0300);
            hostCpu.setStackPointer(0xF8);
            for (long n = 0; n < 4000000 && hostCpu.getProgramCounter() != 0x0306; ++n)
                hostCpu.step();
            assert(hostCpu.getProgramCounter() == 0x0306 && hostCpu.getAccumulator() == 0x00);
            assert(host.memRead(0x900C) == live->rom()[0x8000] &&
                   host.memRead(0x900D) == live->rom()[0x8001]);
            assert(host.memRead(0x900E) == live->localTalkNode() && live->localTalkNode() != 0);
            std::printf("  ok: GetInfo returns the ROM version and node $%02X\n",
                        host.memRead(0x900E));

            // The driver tells the card which bank the caller reads (RAMRD)
            // through $C974, window page $50: card RAM $4174. The stub sits in page 1, which
            // RAMRD does not move.
            assert(live->cardRam(0x4174) == 0x00);
            const uint8_t aux[] = { 0x8D, 0x03, 0xC0, 0x20, 0x14, 0xC4, 0x42, 0x00,
                                    0x90, 0x8D, 0x02, 0xC0, 0x4C, 0x0C, 0x01 };
            for (std::size_t i = 0; i < sizeof aux; ++i)
                host.writeRamUnchecked(static_cast<uint16_t>(0x100 + i), aux[i]);
            hostCpu.setProgramCounter(0x0100);
            hostCpu.setStackPointer(0xF8);
            for (long n = 0; n < 4000000 && hostCpu.getProgramCounter() != 0x010C; ++n)
                hostCpu.step();
            assert(hostCpu.getProgramCounter() == 0x010C && "the RAMRD call never returned");
            assert(live->cardRam(0x4174) == 0x01 && "the card never heard about RAMRD");
            std::printf("  ok: a call made with RAMRD on says so to the card\n");
        }
    }

    // ─── Plugged into a real slot bus, seen from the Apple II ────────────
    // Everything above drove the card directly. This is the path a guest
    // takes: Memory's $Cn00 decode, the slot bus, the card. It is also the
    // only place `advanceCycles` reaches the card the way the CPU worker
    // sends it, so a wiring mistake in the bus shows up here and nowhere
    // else.
    {
        Memory mem;
        auto plugged = std::make_unique<pom2::WorkstationCard>(4);
        assert(plugged->loadRom(romPath));
        auto* live = plugged.get();
        mem.slotBus().plug(4, std::move(plugged));
        assert(mem.slotBus().hasActiveCards());

        // 8 s of card time, delivered the way Memory::advanceCycles does.
        for (int i = 0; i < 2000; ++i) mem.advanceCycles(4096);

        assert(live->postErrors() == 0x00);
        assert(live->scc().txRate(pom2::Scc8530Device::CHAN_A) == 230400);

        // The guest reads the card's driver page at $C400 for slot 4, and
        // it is the shared RAM page the card published.
        bool sawCode = false;
        for (int i = 0; i < 256; ++i) {
            const uint8_t viaBus = mem.memRead(static_cast<uint16_t>(0xC400 + i));
            assert(viaBus == live->cardRam(
                       static_cast<uint16_t>(pom2::WorkstationCard::kSharedPage + i)));
            if (viaBus != 0x00 && viaBus != 0xFF) sawCode = true;
        }
        assert(sawCode && "the $Cn00 window should carry the card's driver");
        std::printf("  ok: plugged in slot 4, the guest reads the shared page "
                    "through Memory\n");
    }

    // ─── Ctrl-Reset releases the card's /IRQ (bug hunt 2026-11-07) ───────
    // onReset cleared the timer flag but never re-published the line, and
    // hardReset keeps the source mask: a flag up at reset held /IRQ with no
    // source, and every CLI then counted spurious interrupts. Raise the flag
    // through a restored blob, then reset.
    {
        std::vector<uint8_t> b;
        card.appendSnapshotState(b);
        const std::size_t kTimerFlag = 4 + 1 + pom2::WorkstationCard::kRamBytes + 8 + 16 + 4 + 4;
        b[kTimerFlag] = 1;
        card.loadSnapshotState(b.data(), b.size());
        assert((card.cardIrqSources() & (1u << 1)) && "restored timer flag drives /IRQ");
        card.onReset();
        assert(card.cardIrqSources() == 0 && "reset leaves /IRQ held with no source");
        std::printf("  ok: Ctrl-Reset releases the card's /IRQ\n");
    }

    // ─── A host accelerator does not speed up the card ───────────────────
    // The card's 65C02 and timer run off its own crystal. Paced one card
    // cycle per HOST cycle, a 4 MHz Zip ran it ~4x fast against its SCC and
    // the POST's loopback poll failed (bug hunt 2026-10-23).
    {
        pom2::WorkstationCard fast(4);
        assert(fast.loadRom(romPath));
        fast.setStandardClock(1020000.0);
        fast.setCpuClock(4 * 1020000.0);
        runFrames(fast, 4 * 400);                  // the same 8 s of card time
        assert(fast.cardPc() != pom2::WorkstationCard::kPostHaltPc &&
               "under a 4 MHz host the card halted at its POST error loop");
        assert(fast.postPassed());
        std::printf("  ok: a 4 MHz host leaves the card on its own clock\n");
    }

    // ─── ...nor does a host far BELOW stock slow it down ─────────────────
    // A FASTChip //e set to 0.2 MHz hands the card ~10 of its cycles per
    // host cycle, so one 12-host-cycle slice is ~120 card cycles run before
    // the SCC moves: more than the 31-cycle poll iteration of the POST's
    // loopback, still a fraction of one byte time. Suspected in the bug hunt
    // of 2026-12-22, measured to pass; this keeps it so. Both grains: the
    // worker's 4096-cycle chunks and one host instruction (4 cycles).
    for (const int grain : { 4096, 4 }) {
        pom2::WorkstationCard slow(4);
        assert(slow.loadRom(romPath));
        slow.setStandardClock(1020000.0);
        slow.setCpuClock(200000.0);
        slow.setMachineCpuClock(200000.0);
        for (long host = 0; host < 8L * 200000L; host += grain)
            slow.advanceCycles(grain);             // the same 8 s of card time
        std::printf("  (0.2 MHz host, grain %d: pc=$%04X post=%d)\n", grain,
                    slow.cardPc(), slow.postPassed() ? 1 : 0);
        assert(slow.cardPc() != pom2::WorkstationCard::kPostHaltPc &&
               "under a 0.2 MHz host the card halted at its POST error loop");
        assert(slow.postPassed());
    }
    std::printf("  ok: a 0.2 MHz host leaves the card on its own clock\n");

    // ─── The card's 65C02 runs at Q3, twice Φ0 (2026-12-17) ──────────────
    // [A] the 820-0204-B trace feeds U10's Φ0IN from the bus Q3. A million
    // host cycles of the early POST (ROM checksum, RAM test) buy two million
    // card cycles, less only the SCC waits — never one for one.
    {
        static_assert(pom2::WorkstationCard::kCardCyclesPerBusCycle == 2,
                      "the card CPU is clocked from Q3");
        pom2::WorkstationCard q3(4);
        assert(q3.loadRom(romPath));
        const uint64_t before = q3.sessionPacing().cardCycles;
        for (int i = 0; i < 250; ++i) q3.advanceCycles(4000);
        const uint64_t ran = q3.sessionPacing().cardCycles - before;
        assert(ran > 1'900'000 && ran <= 2'000'000 + pom2::WorkstationCard::kMaxCpuDebt &&
               "the card's 65C02 is not running at twice the bus clock");
        std::printf("  ok: 1 M host cycles ran %llu card cycles (Q3 = 2 x phi0)\n",
                    (unsigned long long)ran);
    }

    // ─── ...and Q3 alone is too fast for the POST: the SCC wait ──────────
    // [C] The POST's SCC loopback (8000 polls, 255 characters at 19200 baud)
    // closes only below ~1.99 x phi0 on NTSC, so with no stretch at all the
    // card halts at $C174; [F] POM2's one-cycle wait per SCC access is the
    // smallest that passes, and the firmware allows up to 4
    // (`kSccAccessWaitCycles`). This is why the wait exists.
    {
        static_assert(pom2::WorkstationCard::kSccAccessWaitCycles >= 1 &&
                      pom2::WorkstationCard::kSccAccessWaitCycles <= 4,
                      "outside the bracket the firmware allows");
        pom2::WorkstationCard noWait(4);
        assert(noWait.loadRom(romPath));
        noWait.setSccAccessWaitCycles(0);
        noWait.onPowerCycle();
        runFrames(noWait, 400);
        assert(!noWait.postPassed() &&
               noWait.cardPc() == pom2::WorkstationCard::kPostHaltPc &&
               "at Q3 with no SCC wait the POST should time out");
        pom2::WorkstationCard maxWait(4);
        assert(maxWait.loadRom(romPath));
        maxWait.setSccAccessWaitCycles(4);
        maxWait.onPowerCycle();
        runFrames(maxWait, 400);
        assert(maxWait.postPassed() && "a 4-cycle SCC wait should still pass the POST");
        std::printf("  ok: with no SCC wait the POST times out; 1 and 4 pass\n");
    }

    if (!asyncCallCompletes(romPath)) return 1;

    std::printf("OK workstation_card_smoke\n");
    return 0;
}

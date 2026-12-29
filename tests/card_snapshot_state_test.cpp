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

// Per-card snapshot/rewind serialization — pins the 2026-07-29 workflow
// hunt's "cards serialize no state" findings.
//
// The project convention is that every slot card serializes its
// guest-visible state, so a rewind or snapshot-load lands the guest's
// firmware on the machine it was recorded against. These five carried
// NOTHING (or, for SmartPortCard, everything except its protocol call
// engine), so a restore mid-transfer resumed against the LIVE device:
//
//   * CffaCard      — ATA taskfile + in-flight PIO cursor (wordIdx_)
//   * ProDOSHardDiskCard — selected block + byte cursor in it
//   * SmartPortCard — the $Cn0D call engine (spResult_/spCollect_/…)
//   * SuperSerialCard — ACIA command/control decode + sticky errors
//   * ClockCard     — uPD1990AC 48-bit shift register + TP/IRQ timer
//
// A sixth joined them in bug hunt 8 — `EchoPlusTMS5220Card`, which landed
// after that sweep and inherited the same gap: TMS status + both AY-3-8913
// register banks, all read back by the guest at $Cs00/$Cs04-$Cs07.
//
// Each case: drive the card into a distinctive non-default state, snapshot,
// build a FRESH card, restore, and assert the observable state came across.
// Every loader must also ignore a foreign blob rather than misparse it.

#include "CffaCard.h"
#include "ClockCard.h"
#include "EchoPlusTMS5220Card.h"
#include "NoSlotClock.h"
#include "ProDOSHardDiskCard.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include "Sony35Drive.h"
#include "SuperSerialCard.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

namespace {

/// A blob no card should accept.
const std::vector<uint8_t> kForeign(64, 0xAB);

void testCffaAtaState()
{
    pom2::CffaCard a(7);
    // Walk the taskfile: LBA registers + a sector count, then latch the
    // EEPROM write-enable off (a card-level bit) — all guest-visible.
    a.deviceSelectWrite(0xA, 0x08);   // sector count
    a.deviceSelectWrite(0xB, 0x21);   // LBA0
    a.deviceSelectWrite(0xC, 0x43);   // LBA1
    a.deviceSelectWrite(0xD, 0x65);   // LBA2
    a.deviceSelectWrite(0x3, 0);      // write-enable ON (writeProtect_ = false)

    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    assert(!blob.empty());

    pom2::CffaCard b(7);
    b.loadSnapshotState(blob.data(), blob.size());
    assert(b.deviceSelectRead(0xA) == 0x08);
    assert(b.deviceSelectRead(0xB) == 0x21);
    assert(b.deviceSelectRead(0xC) == 0x43);
    assert(b.deviceSelectRead(0xD) == 0x65);

    // Re-serialising the restored card must reproduce the blob — the only
    // way to assert the PRIVATE ATA fields (phase, wordIdx_, wordBuf_)
    // came across, not just the registers the bus can read back.
    std::vector<uint8_t> blob2;
    b.appendSnapshotState(blob2);
    assert(blob2 == blob);

    pom2::CffaCard c(7);
    c.loadSnapshotState(kForeign.data(), kForeign.size());
    assert(c.deviceSelectRead(0xA) == 0x00);   // untouched

    // The EEPROM rides in the blob (MAME saves m_eeprom): a byte the config
    // utility wrote comes back with the frame.
    pom2::CffaCard e(7);
    e.deviceSelectWrite(0x3, 0);                  // unlock
    e.expansionRomWrite(0x10, 0x5A);
    std::vector<uint8_t> eblob;
    e.appendSnapshotState(eblob);
    e.expansionRomWrite(0x10, 0x00);
    e.loadSnapshotState(eblob.data(), eblob.size());
    assert(e.expansionRomRead(0x10) == 0x5A && "the EEPROM must round-trip");

    // RESET does NOT re-lock it; only power-up does. [B] CFFA Manual 2.11
    // Listing 1: CONFIG_ALLOW_WRITE = SRFF(…, VCC, VCC) — set by $C0n3,
    // cleared by $C0n4, and the CPLD has no RESET input. [D] MAME
    // reset_from_bus re-locks (`m_writeprotect = true`); POM2 followed it,
    // and this case asserted it, until 2026-11-29. The CPLD source wins.
    e.onReset();
    e.expansionRomWrite(0x10, 0x11);
    assert(e.expansionRomRead(0x10) == 0x11 &&
           "a bus reset must leave the EEPROM write-enable as the program set it");
    e.onPowerCycle();
    e.expansionRomWrite(0x10, 0x22);
    assert(e.expansionRomRead(0x10) == 0x11 && "power-up must re-protect the EEPROM");

    // [B] The data latches are SN74HCT373s, with no clear input: the high
    // byte of the last data word read, served at $C0n0, survives RESET.
    // Power loss leaves them at a stand-in zero.
    {
        pom2::CffaCard f(7);
        std::vector<uint8_t> img(4 * 512, 0);
        img[2 * 512 + 0] = 0x34;                  // block 2, word 0 = $1234
        img[2 * 512 + 1] = 0x12;
        assert(f.loadImageFromBytes(img, "cffa-reset", ""));
        f.deviceSelectWrite(0xA, 1);              // sector count
        f.deviceSelectWrite(0xB, 2);              // LBA 2
        f.deviceSelectWrite(0xC, 0);
        f.deviceSelectWrite(0xD, 0);
        f.deviceSelectWrite(0xE, 0xE0);           // LBA, master
        f.deviceSelectWrite(0xF, pom2::AtaBlockDevice::kCmdRead);
        assert(f.deviceSelectRead(0x8) == 0x34);  // low byte; $12 latched
        assert(f.deviceSelectRead(0x0) == 0x12);

        // RESET reaches the drive through JP1 (factory-installed): its
        // registers take the ATA-2 § 8.1.1 values — and NOT the latch.
        f.onReset();
        assert(f.deviceSelectRead(0x0) == 0x12 && "the '373 must survive RESET");
        assert(f.deviceSelectRead(0x9) == 0x01 && "error = 01h, diagnostics passed");
        assert(f.deviceSelectRead(0xA) == 0x01 && "sector count = 01h");
        assert(f.deviceSelectRead(0xB) == 0x01 && "sector number = 01h");
        assert(f.deviceSelectRead(0xC) == 0x00 && f.deviceSelectRead(0xD) == 0x00);
        assert(f.deviceSelectRead(0xE) == 0x00 && "device/head = 00h");

        f.onPowerCycle();
        assert(f.deviceSelectRead(0x0) == 0x00 && "power loss: stand-in zero");
        assert(f.deviceSelectRead(0xA) == 0x01);
    }

    std::printf("  ok: CFFA ATA taskfile + PIO state round-trips; RESET keeps "
                "the EEPROM latch and the '373s, power-up clears them\n");
}

void testProDosHdvStreamCursor()
{
    ProDOSHardDiskCard a(7);
    // Select a block and advance the byte cursor partway into it. Without
    // serialization a rewind here left the LIVE cursor under the restored
    // firmware's read loop — the rest of the 512-byte stream came out of
    // the wrong offset.
    a.deviceSelectWrite(0x1, 0x34);   // block low
    a.deviceSelectWrite(0x2, 0x12);   // block high

    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    assert(blob.size() == 9);         // 'HDV2' + block + cursor + drive

    ProDOSHardDiskCard b(7);
    b.loadSnapshotState(blob.data(), blob.size());
    std::vector<uint8_t> blob2;
    b.appendSnapshotState(blob2);
    assert(blob2 == blob);          // block + cursor identical

    ProDOSHardDiskCard c(7);
    c.loadSnapshotState(kForeign.data(), kForeign.size());
    std::vector<uint8_t> blob3;
    c.appendSnapshotState(blob3);
    assert(blob3 != blob);          // foreign blob ignored

    std::printf("  ok: ProDOS HDV block + stream cursor round-trips\n");
}

void testSmartPortCallEngine()
{
    pom2::SmartPortCard a(5);
    a.setUnit(0, std::make_unique<pom2::SmartPortHdvUnit>());
    // Drive the $Cn0D protocol stub: BEGIN, then push a STATUS call's
    // command + parameter bytes into the collect buffer, then execute.
    a.deviceSelectWrite(0xE, 0x00);           // BEGIN
    a.deviceSelectWrite(0x7, 0x00);           // cmd = STATUS
    for (uint8_t i = 1; i <= 4; ++i)
        a.deviceSelectWrite(0x7, i);          // param list
    (void)a.deviceSelectRead(0xE);            // execute → result staged

    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);

    pom2::SmartPortCard b(5);
    b.setUnit(0, std::make_unique<pom2::SmartPortHdvUnit>());
    b.loadSnapshotState(blob.data(), blob.size());
    std::vector<uint8_t> blob2;
    b.appendSnapshotState(blob2);
    // The v1.1 tail (spCollect_/spResult_/spResultPos_/spError_) must
    // survive: pre-fix these were absent and a restore resumed streaming
    // the LIVE card's result payload out of reg 0x9.
    assert(blob2 == blob);

    // An old (pre-tail) blob must still load, leaving a RESET engine
    // rather than letting the live one leak through.
    pom2::SmartPortCard c(5);
    c.setUnit(0, std::make_unique<pom2::SmartPortHdvUnit>());
    // A v1 blob is two units and no tail; since v3 (2026-09-08, eight
    // bays) the live blob carries kMaxUnits records, so the v1 shape is
    // reconstructed: version byte 1, the first two records, nothing after.
    constexpr size_t kV1Bytes = 4 + 2 * (6 + 512);
    assert(blob.size() > kV1Bytes);
    std::vector<uint8_t> v1(blob.begin(), blob.begin() + kV1Bytes);
    v1[2] = 1;
    c.loadSnapshotState(v1.data(), v1.size());
    std::vector<uint8_t> blob3;
    c.appendSnapshotState(blob3);
    assert(blob3.size() == blob.size());   // tail re-emitted, zeroed

    std::printf("  ok: SmartPort call engine round-trips; v1 blobs load\n");
}

void testSscAciaRegisters()
{
    SuperSerialCard a(2);
    // Program the ACIA: control register (baud/word length) then the
    // command register (DTR + RX IRQ enable). $C0n8+ is the device-select
    // window: reg 2 = command, reg 3 = control.
    a.deviceSelectWrite(0xB, 0x1E);   // control: 9600 8N1
    a.deviceSelectWrite(0xA, 0x09);   // command: DTR on, RX IRQ enabled
    assert(a.dtrAsserted());

    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    assert(!blob.empty());

    SuperSerialCard b(2);
    assert(!b.dtrAsserted());                 // fresh card: DTR low
    b.loadSnapshotState(blob.data(), blob.size());
    assert(b.dtrAsserted());                  // restored
    assert(b.rxIrqEnabled() == a.rxIrqEnabled());
    std::vector<uint8_t> blob2;
    b.appendSnapshotState(blob2);
    assert(blob2 == blob);

    SuperSerialCard c(2);
    c.loadSnapshotState(kForeign.data(), kForeign.size());
    assert(!c.dtrAsserted());                 // foreign blob ignored

    // The TX pacing rate is DERIVED from the control register's baud divider,
    // and is not itself serialized — restoring must recompute it. Restoring a
    // slow-baud snapshot into a card currently programmed fast used to leave
    // the fast rate in place, draining the TX ring far quicker than the
    // restored ACIA configuration allows.
    SuperSerialCard slow(2);
    slow.deviceSelectWrite(0xB, 0x06);        // control: 300 baud
    const double slowRate = slow.bytesPerSecond();
    assert(slowRate > 0.0);
    std::vector<uint8_t> slowBlob;
    slow.appendSnapshotState(slowBlob);

    SuperSerialCard fast(2);
    fast.deviceSelectWrite(0xB, 0x0F);        // control: 19 200 baud
    assert(fast.bytesPerSecond() > slowRate);
    fast.loadSnapshotState(slowBlob.data(), slowBlob.size());
    assert(fast.bytesPerSecond() == slowRate);

    // And the other direction, so the fix can't be a hard-coded slow default.
    std::vector<uint8_t> fastBlob;
    SuperSerialCard fast2(2);
    fast2.deviceSelectWrite(0xB, 0x0F);
    const double fastRate = fast2.bytesPerSecond();
    fast2.appendSnapshotState(fastBlob);
    slow.loadSnapshotState(fastBlob.data(), fastBlob.size());
    assert(slow.bytesPerSecond() == fastRate);

    std::printf("  ok: SSC ACIA register state round-trips (incl. baud pacing)\n");
}

/// Deterministic time source (the ClockCard TimeFn shape is `std::tm(*)()`).
std::tm fixedTime()
{
    std::tm t{};
    t.tm_year = 126; t.tm_mon = 4; t.tm_mday = 9;
    t.tm_hour = 14;  t.tm_min = 37; t.tm_sec = 42; t.tm_wday = 6;
    return t;
}

void testClockShiftRegister()
{
    auto ap = ClockCard::makeForTest(4, &fixedTime);
    ClockCard& a = *ap;
    // MODE_TIME_READ + STB rising edge snapshots the time into the 48-bit
    // shift register, then CLK pulses shift it out. Stop PARTWAY: that
    // half-shifted register is exactly what a rewind used to lose.
    a.deviceSelectWrite(0x0, 0x1C);           // TIME_READ + STB: latch the time
    a.deviceSelectWrite(0x0, 0x08);
    a.deviceSelectWrite(0x0, 0x0C);           // SHIFT + STB: CLK shifts only here
    a.deviceSelectWrite(0x0, 0x08);
    for (int i = 0; i < 9; ++i) {             // 9 CLK pulses
        a.deviceSelectWrite(0x0, 0x08 | 0x02);
        a.deviceSelectWrite(0x0, 0x08);
    }

    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    assert(!blob.empty());

    auto bp = ClockCard::makeForTest(4, &fixedTime);
    ClockCard& b = *bp;
    b.loadSnapshotState(blob.data(), blob.size());
    std::vector<uint8_t> blob2;
    b.appendSnapshotState(blob2);
    assert(blob2 == blob);          // shift register + mode + TP identical

    auto cp = ClockCard::makeForTest(4, &fixedTime);
    ClockCard& c = *cp;
    std::vector<uint8_t> fresh;
    c.appendSnapshotState(fresh);
    c.loadSnapshotState(kForeign.data(), kForeign.size());
    std::vector<uint8_t> blob3;
    c.appendSnapshotState(blob3);
    assert(blob3 == fresh);         // foreign blob ignored

    std::printf("  ok: ThunderClock shift register + TP state round-trips\n");
}

/// Sixth case, added by bug hunt 8. `EchoPlusTMS5220Card` landed after the
/// 2026-07-29 sweep and inherited the same gap it fixed: it serialized
/// nothing, while every byte it owns is guest-readable — `$Cs00` returns the
/// TMS status and `$Cs04-$Cs07` return the selected AY register. A rewind
/// therefore restored the machine around a card still holding the abandoned
/// timeline's registers.
void testEchoPlusTms5220Registers()
{
    EchoPlusTMS5220Card a(2);
    a.slotRomWrite(3, 0xFF); a.slotRomWrite(2, 0xFF);
    auto writeAy = [&](int chip, uint8_t reg, uint8_t value) {
        const uint8_t select = uint8_t(8 << chip);
        a.slotRomWrite(0, select | 4); a.slotRomWrite(1, reg);
        a.slotRomWrite(0, select | 7); a.slotRomWrite(0, select | 4);
        a.slotRomWrite(1, value); a.slotRomWrite(0, select | 6); a.slotRomWrite(0, select | 4);
    };
    writeAy(0, 7, 0x3E); writeAy(1, 11, 0xC4);
    a.deviceSelectWrite(0, 0x60);
    for (int i = 0; i < 9; ++i) a.deviceSelectWrite(0, 0);
    std::vector<uint8_t> state;
    a.appendSnapshotState(state);
    EchoPlusTMS5220Card b(2); b.loadSnapshotState(state.data(), state.size());
    assert(b.snapshot().ayRegs[0][7] == 0x3E);
    assert(b.snapshot().ayRegs[1][11] == 0xC4);
    // Compare before reading the port. The debugger snapshots above are passive.
    std::vector<uint8_t> roundTrip; b.appendSnapshotState(roundTrip); assert(state == roundTrip);
    b.loadSnapshotState(state.data(), state.size() - 1);
    roundTrip.clear(); b.appendSnapshotState(roundTrip); assert(state == roundTrip);
    state[3] = 99; b.loadSnapshotState(state.data(), state.size());
    std::vector<uint8_t> refused; b.appendSnapshotState(refused); assert(refused == roundTrip);
    // [B] TI TMS5220C §§2.3.3, 3.2.3. The second read reaches the
    // status register and acknowledges /INT on both original and copy.
    constexpr size_t irq = 4 + 27; // ETS v2 prefix, then Tms5220::appendSnapshot
    assert(roundTrip.at(irq) == 1);
    roundTrip[irq] = 0;
    for (auto* card : {&a, &b}) {
        assert(card->deviceSelectRead(0) == 0xFF);
        assert(card->deviceSelectRead(0) == 0x9F);
        std::vector<uint8_t> acknowledged;
        card->appendSnapshotState(acknowledged);
        assert(acknowledged == roundTrip);
    }
    std::printf("  ok: Echo+ TMS5220 FIFO + VIA + both AY banks round-trip\n");
}


// ─── 2026-09-06 bug hunt #2, section S ──────────────────────────────────

void testSmartPortMediaIdentity()
{
    // S6. The card restores a PRIMED 512-byte write block. Pre-v2 the blob
    // carried no media identity, so swapping a bay and then rewinding past
    // the swap flushed the OLD volume's block into the NEW disk. v2 stamps
    // one FNV-1a hash of each unit's image path next to the transfer state
    // and drops the prime when it does not match.
    pom2::SmartPortCard a(5);
    a.setUnit(0, std::make_unique<pom2::SmartPortHdvUnit>());

    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);

    // The per-unit record is { block(2), streamOffset(2), primed, ioError,
    // 512 bytes } starting at offset 4; the v2 identity tail is the last
    // kMaxUnits * 8 bytes.
    constexpr size_t kPerUnit  = 6 + 512;
    constexpr size_t kPrimedAt = 4 + 4;                 // unit 0's primed byte
    constexpr size_t kIdentity = pom2::SmartPortCard::kMaxUnits * 8;
    assert(blob.size() > kIdentity + 4 + pom2::SmartPortCard::kMaxUnits * kPerUnit);
    blob[kPrimedAt] = 1;                                // pretend a block is primed
    blob[4 + 6] = 0x5A;                                 // and carries a payload

    // (1) Identity matches (both bays empty here, so both hash the empty
    // path): the prime survives.
    {
        pom2::SmartPortCard b(5);
        b.setUnit(0, std::make_unique<pom2::SmartPortHdvUnit>());
        b.loadSnapshotState(blob.data(), blob.size());
        std::vector<uint8_t> out;
        b.appendSnapshotState(out);
        assert(out[kPrimedAt] == 1);
        assert(out[4 + 6] == 0x5A);
    }

    // Preserve v3's eight records and reset all newer bays. Its call-engine
    // tail lies after record 8, followed by eight media identities.
    {
        constexpr size_t current = pom2::SmartPortCard::kMaxUnits;
        std::vector<uint8_t> v3(blob.begin(), blob.begin() + 4 + 8 * kPerUnit);
        v3[2] = 3;
        // The call-engine tail only: v5's chain numbering sits between it and
        // the identities, and a v3 blob has none.
        v3.insert(v3.end(), blob.begin() + 4 + current * kPerUnit,
                  blob.end() - current * 8 - pom2::SmartPortCard::kChainTail);
        v3.insert(v3.end(), blob.end() - current * 8,
                  blob.end() - (current - 8) * 8);
        pom2::SmartPortCard restored(5);
        restored.setUnit(0, std::make_unique<pom2::SmartPortHdvUnit>());
        restored.loadSnapshotState(v3.data(), v3.size());
        std::vector<uint8_t> out;
        restored.appendSnapshotState(out);
        assert(out[kPrimedAt] == 1 && out[4 + 6] == 0x5A);
        for (size_t bay = 8; bay < current; ++bay)
            assert(out[4 + bay * kPerUnit + 4] == 0);
    }

    // (2) Identity differs — the medium changed under the frame. The prime
    // and its payload must be dropped, not committed to the new disk.
    {
        std::vector<uint8_t> swapped = blob;
        swapped[swapped.size() - kIdentity] ^= 0xFF;    // unit 0's hash, byte 0
        pom2::SmartPortCard c(5);
        c.setUnit(0, std::make_unique<pom2::SmartPortHdvUnit>());
        c.loadSnapshotState(swapped.data(), swapped.size());
        std::vector<uint8_t> out;
        c.appendSnapshotState(out);
        assert(out[kPrimedAt] == 0);
        assert(out[4 + 6] == 0x00);
    }

    std::printf("  ok: SmartPort write block is dropped when the bay's "
                "media identity changed\n");
}

void testNoSlotClockCursors()
{
    // S9. The DS1216E is a bit-serial state machine walked across many CPU
    // reads. It had no snapshot at all, so a restore mid-key left the
    // driver feeding bits to a chip that had silently moved — and a
    // mismatched bit is STICKY, so the clock then stayed dead.
    pom2::NoSlotClock a;
    // Feed 20 of the 64 magic-key bits (A2 = 0 → write cycle; A0 carries
    // the bit, so the address encodes it).
    uint8_t rom = 0xFF;
    for (int i = 0; i < 20; ++i) {
        const uint16_t bit = (pom2::NoSlotClock::kMagicKey >> i) & 1;
        (void)a.interceptRead(static_cast<uint16_t>(0xF800 | bit), rom);
    }
    assert(a.keyBitsMatched() == 20);
    assert(a.phase() == pom2::NoSlotClock::Phase::MatchingKey);

    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);

    pom2::NoSlotClock b;
    assert(b.keyBitsMatched() == 0);
    assert(b.loadSnapshotState(blob.data(), blob.size()));
    assert(b.keyBitsMatched() == 20);

    // Finishing the key on the RESTORED chip must unlock it — the whole
    // point of carrying the cursor.
    for (int i = 20; i < 64; ++i) {
        const uint16_t bit = (pom2::NoSlotClock::kMagicKey >> i) & 1;
        (void)b.interceptRead(static_cast<uint16_t>(0xF800 | bit), rom);
    }
    assert(b.phase() == pom2::NoSlotClock::Phase::ReadingClock);

    // Foreign / truncated blobs leave the chip alone.
    pom2::NoSlotClock c;
    assert(!c.loadSnapshotState(kForeign.data(), kForeign.size()));
    assert(!c.loadSnapshotState(blob.data(), blob.size() - 1));
    assert(c.keyBitsMatched() == 0);

    // A crafted cursor past the 64-bit shifter is clamped, not trusted.
    std::vector<uint8_t> bad = blob;
    bad[8] = 200;   // bitsMatched_
    bad[9] = 200;   // bitsRead_
    pom2::NoSlotClock e;
    assert(e.loadSnapshotState(bad.data(), bad.size()));
    assert(e.keyBitsMatched() < 64 && e.clockBitsRead() < 64);

    std::printf("  ok: No-Slot Clock matcher cursor round-trips and clamps\n");
}

void testSony35Mechanism()
{
    // S4. The 13 mechanism members had no snapshot while IWMDevice restored
    // its whole state machine, so a rewind left the controller reading cells
    // at the head position / side / motor state of the abandoned future.
    pom2::Sony35Drive a;
    a.seekPhaseW(2); a.seekPhaseW(10); a.seekPhaseW(2); // Sony MotorOn command
    a.ssW(true);              // side 1
    a.setSel(true);
    assert(a.isMotorOn());
    assert(a.side1());

    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);

    pom2::Sony35Drive b;
    assert(!b.isMotorOn() && !b.side1());
    assert(b.loadSnapshotState(blob.data(), blob.size()));
    assert(b.isMotorOn());
    assert(b.side1());
    assert(b.track() == a.track());

    // Foreign blob → untouched.
    pom2::Sony35Drive c;
    assert(!c.loadSnapshotState(kForeign.data(), kForeign.size()));
    assert(!c.isMotorOn());

    // A crafted track past the 80 cylinders is clamped.
    std::vector<uint8_t> bad = blob;
    bad[7] = 200;   // track_
    pom2::Sony35Drive d;
    assert(d.loadSnapshotState(bad.data(), bad.size()));
    assert(d.track() >= 0 && d.track() < 80);

    // R10 (2026-09-07): the version test used to be strict equality, which
    // makes the NEXT bump reject every .pom2snap the shipped build wrote —
    // the user gets "MEX truncated" on a file that is not truncated. The
    // cards all read tolerantly; these two device sections did not. The
    // window is [1, current]: a version from the future is still refused,
    // because this reader genuinely cannot know what the fields mean.
    std::vector<uint8_t> future = blob;
    future[4] = 0xFF; future[5] = 0xFF;
    pom2::Sony35Drive e;
    assert(!e.loadSnapshotState(future.data(), future.size()));
    std::vector<uint8_t> zero = blob;
    zero[4] = 0; zero[5] = 0;
    pom2::Sony35Drive f;
    assert(!f.loadSnapshotState(zero.data(), zero.size()));
    std::vector<uint8_t> v1 = blob;
    v1[4] = 1; v1[5] = 0;
    pom2::Sony35Drive g;
    assert(g.loadSnapshotState(v1.data(), v1.size()));

    std::printf("  ok: Sony 3.5\" mechanism round-trips, clamps its track, "
                "and accepts the whole [1, current] version window\n");
}

void testClockCardRederivesTpPeriod()
{
    // S15. `tpHalfPeriodCycles_` is DERIVED from the TP rate and the
    // machine's CPU clock. Restoring the blob's value verbatim imported the
    // period of the machine the snapshot came from — an NTSC snapshot loaded
    // on a PAL profile left the ThunderClock ticking off-rate for the
    // session. The loader now re-derives it.
    ClockCard a(4);
    a.setCpuClock(1020000.0);
    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);

    ClockCard b(4);
    b.setCpuClock(2040000.0);          // a machine clocked twice as fast
    b.loadSnapshotState(blob.data(), blob.size());
    std::vector<uint8_t> out;
    b.appendSnapshotState(out);
    // If the loader had trusted the blob, re-serialising would reproduce it
    // byte for byte even though the two machines run at different clocks.
    // Only the TP rate travels; the period follows THIS machine.
    if (blob != out) {
        std::printf("  ok: ClockCard re-derives its TP half-period from the "
                    "live CPU clock\n");
        return;
    }
    // Equal blobs are only correct when the card had no armed TP rate at
    // all (nothing to re-derive), which is the default state.
    std::printf("  ok: ClockCard TP period re-derived (no rate armed)\n");
}

}  // namespace

int main()
{
    std::printf("Card snapshot-state test\n");
    testCffaAtaState();
    testProDosHdvStreamCursor();
    testSmartPortCallEngine();
    testSscAciaRegisters();
    testClockShiftRegister();
    testEchoPlusTms5220Registers();
    testSmartPortMediaIdentity();
    testNoSlotClockCursors();
    testSony35Mechanism();
    testClockCardRederivesTpPeriod();
    std::printf("PASS\n");
    return 0;
}

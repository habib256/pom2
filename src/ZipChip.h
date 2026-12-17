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

// ZipChip — Zip Technologies' Zip Chip, the 6502-socket accelerator.
// [B] ZIP Technology, *ZIP CHIP Instruction Manual* (1987), Table 2 pp. 18-20
//     and the register descriptions pp. 20-24 (asimov `hardware/accelerators/
//     zip_instruction_manual.pdf`; PDF text layer, OCR-quality, the pages
//     cited for bits 5/6 and the annunciators read on the page image by the
//     2026-12-10 research pass) — $C05A $A5 lock / four $5A unlock / any other
//     value while unlocked = indefinite synchronous sequence; $C05B write
//     enables; $C05C bit 0 speaker, bits 1-7 slots; $C05E write bit 7 =
//     "Disable and Reset Delay"; $C05F bit 7 = LC cache off, bit 6 = paddle
//     delay. Where the manual and MAME part, the manual wins and says so.
// The rest as MAME models it in `src/mame/apple/apple2e.cpp` (the "4 MHz Zip Chip" CPU
// type of `apple2_sysconfig_accel`, :3862-3872 — the same code that runs
// the //c Plus's licensed built-in Zip). Line numbers below are [D]
// mamedev/mame master as fetched 2026-10-16; re-checked 2026-11-06 at master
// `b2a182f0b7` (2026-10-29), where :1315, :1537-1538, :2237-2244 and
// :2562-2632 still fall. They do NOT fall on tag mame0287.
//
// ─── Register interface ($C05A-$C05F) ───────────────────────────────────
//
// Writes (apple2e.cpp:2562-2632, write side of c000_w):
//   $C05A  $5A ×4 in a row     unlock. Any OTHER write between the four
//                              cancels (MAME installs a write tap on the
//                              whole address space, :2570-2590)
//          $A5                 lock
//          anything else       (unlocked) disable acceleration
//   $C05B  any                 (unlocked) enable acceleration
//   $C05C  slot/speaker mask   (unlocked) bit n = slow down on slot n's
//                              $C0nX, bit 0 = slow down on the speaker
//   $C05E  bit 7               (unlocked) 1 = disable the slow-down delays
//   $C05F  game I/O flags      (unlocked) bit 6 = paddle delay
//   Every write ALSO reaches the motherboard (`do_io(offset)` on each), so
//   AN0-AN3 keep their meaning whether the chip is locked or not.
//   [B] The manual, p. 24, reads otherwise: "When ZIP CHIP registers are
//   accessed with ZIP CHIP unlocked, the Annunciators and Double HIRES
//   switches are not affected provided that the code accessing the ZIP CHIP
//   registers is executing entirely from cache. When unlocking the ZIP CHIP,
//   the first four writes to $C05A do affect Annunciator 2." "Accessed"
//   covers writes. POM2 keeps MAME's writes for now: its proxy for "from
//   cache" is `fast_`, and the //c Plus ROM writes $C05E/$C05F/$C05D while
//   unlocked from its reset path ($FE54-$FE76, bank 1), code the cache has
//   not seen yet — so the proxy would drop writes the manual says still act.
//   Settled by: a modelled cache, or a real Zip with AN3 on a scope while
//   uncached and cached code write $C05E unlocked. (Owner's decision.)
//
// Reads while UNLOCKED (apple2e.cpp:2237-2281): $C058 = $C0, $C059 = $20,
// $C05A = $C05D = $C05F = $00, $C05B = status (bit 7 PH0/1024 tap, bit 5
// paddle delay on, bit 4 Zip disabled, bit 3 delay active, bits 0-1 cache
// size = 64 KB; bit 6 "cache updated by data read" reads 0, no cache is
// modelled), $C05C = the slot/speaker mask, $C05E = a STATEREG-like
// paging summary. The annunciator side effect of the read is SKIPPED when
// unlocked AND fast ("executes from cache", which MAME approximates by
// m_accel_fast; :2237-2244). Locked, $C058-$C05F are plain annunciators.
//
// ─── Speed and slow-downs ───────────────────────────────────────────────
//
// Fast = 4 MHz (MAME `m_accel_speed = 4000000`, :1315), stock otherwise
// (:1515-1525). Temporary 1 MHz windows (accel_temp_delay, :1547-1556):
// 52 ms after a $C0nX access to a slot whose mask bit is set (accel_slot,
// :1565-1569, called from c080_r/w :2898/:2934), 5 ms after a speaker
// toggle if mask bit 0 is set (:1914), 5 ms after PTRIG $C070 if game-I/O
// bit 6 is set (:2044). Reset (accel_reset, :1527-1545): locked, mask $E4
// (slots 7, 6, 5, 2), game-I/O $40, delays enabled, and fast iff "Bootup
// speed" says so.
//
// ─── POM2 divergences, stated ───────────────────────────────────────────
//
// * MAME cancels an unlock on ANY intervening write. POM2 sees writes
//   to $C000-$C0FF only — the others below it never leave the fast path,
//   and watching them would put a branch there (PERFORMANCE §§ 8.2/8.5).
//   An intervening write to the I/O page still cancels; a write to RAM does
//   not. Real unlock code (four consecutive `STA $C05A`) is unaffected.
// * The multiplier is read at each CPU slice, and a change of speed ends the
//   slice (Memory::requestSliceEnd), as for the TransWarp.
// * The "Bootup speed" default is FAST here (MAME's config defaults to
//   Standard). MAME says the real chip's own firmware decides at power-up
//   from the Esc/space keys and that its config is an approximation (:1537-
//   1538); the chip boots accelerated unless told otherwise, and a user who
//   installs one expects it to accelerate. `setBootFast(false)` gives MAME's
//   default.
// * $C05B bit 5 is the PADDLE delay flag ($C05F bit 6), not MAME's "LC
//   cache off" ($C05F bit 7): [B] manual p. 22, "Bit five indicates whether
//   or not a paddle softswitch access will cause a synchronous sequence"
//   (Table 2 p. 19: "bit 5 - Paddle fast/normal"). [D] MAME master
//   b2a182f0b7 apple2e.cpp:2266-2275 reads it from bit 7. Pinned zip_chip.
// * POM2 runs at 4 MHz or stock and ignores $C05D. [B] ZIP CHIP manual,
//   pp. 22-23, Table 3 (printed scan): 19 register patterns select 18
//   distinct cache speeds. 1.3333 MHz occurs twice. 000000XX selects
//   4.0000 MHz and 000001XX selects 2.6667 MHz. No row covers 100000XX
//   ($80-$83). A hardware measurement is needed for those four values.
//
// Present on //e-class machines with slots, and seated by the //c Plus profile
// as its built-in accelerator (EmulationController::installSocketAccelerator;
// Memory::activeAccel gates both).

#ifndef POM2_ZIP_CHIP_H
#define POM2_ZIP_CHIP_H

#include "CpuSocketAccelerator.h"
#include "CpuClock.h"

namespace pom2 {

class ZipChip final : public CpuSocketAccelerator
{
public:
    static constexpr double  kFastHz        = 4000000.0;   // apple2e.cpp:1315
    static constexpr uint8_t kResetSlotSpk  = 0xE4;        // :1533
    static constexpr uint8_t kResetGameIo   = 0x40;        // :1534
    // [B] manual p. 21 — a slot $C0nX access: "a 52 to 54 millisecond
    // period" at Apple speed; speaker or paddle: "a delay of 5 milliseconds".
    static constexpr int     kSlotDelayMs   = 52;          // :1568
    static constexpr int     kShortDelayMs  = 5;           // :1914, :2044

    ReadResult ioRead(uint8_t low, uint64_t now, uint8_t stateByte, uint64_t stockNow) override;
    void   ioWrite(uint8_t low, uint8_t value, uint64_t now) override;
    double cpuSpeedMultiplier(uint64_t now) const override;
    uint64_t stockCyclesBetween(uint64_t from, uint64_t to) const override;
    /// The window's end whether or not the chip is enabled: a `$C05B`
    /// written inside a window opened while it was disabled makes no change
    /// of speed at that instruction (1.0 before and after), so nothing else
    /// ended the slice where the speed came back — it came back wherever the
    /// host's tick fell (bug hunt 2026-12-17). A slice ended for nothing costs
    /// nothing.
    uint64_t speedChangeAt(uint64_t now) const override
    { return now < slowUntil_ ? slowUntil_ : kNoChange; }
    void   onReset(uint64_t now) override;
    void   appendSnapshotState(std::vector<uint8_t>& out) const override;
    bool   loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// A slow-down past one second of stock time is no window this chip
    /// opens (its longest is tens of milliseconds): it ends now.
    void   boundRestoredDeadline(uint64_t now) override
    {
        if (slowUntil_ > now + static_cast<uint64_t>(stockHz_)) slowUntil_ = now;
    }
    bool   validateSnapshotState(const uint8_t* data, std::size_t len) const override;

    /// The machine's stock clock (NTSC 1.0227 / PAL 1.0156 MHz): the 4 MHz
    /// multiplier and the millisecond delays are derived from it.
    void   setStockClockHz(double hz) { if (hz > 0) stockHz_ = hz; }
    void   setBootFast(bool on) { bootFast_ = on; }
    /// The //c Plus's soldered CGGA rather than a socket Zip: it always
    /// boots fast, so a blob whose boot-fast byte is 0 came from the user's
    /// //e Zip (a //c Plus snapshot saved before 2026-10-21) and is not this
    /// chip's state — the restore takes the reset state the ROM leaves.
    void   setSoldered(bool on) { soldered_ = on; }
    bool   bootFast() const { return bootFast_; }

    // Diagnostics / tests.
    bool    unlocked() const { return unlocked_; }
    bool    fast() const { return fast_; }
    uint8_t slotSpeakerMask() const { return slotSpk_; }
    uint8_t gameIo() const { return gameIo_; }
    bool    delayActive(uint64_t now) const { return now < slowUntil_; }

private:
    void tempDelay(int ms, bool condition, uint64_t now);

    double   stockHz_   = static_cast<double>(POM2_CPU_CLOCK_HZ);
    bool     bootFast_  = true;
    bool     soldered_  = false;
    bool     unlocked_  = false;
    int      stage_     = 0;       // MAME m_accel_stage: $5A writes seen
    bool     fast_      = true;
    bool     disableDelay_ = false;
    uint8_t  slotSpk_   = kResetSlotSpk;
    uint8_t  gameIo_    = kResetGameIo;
    uint64_t slowUntil_ = 0;       // MAME m_acceltimer, as an emuCycles deadline
};

} // namespace pom2

#endif // POM2_ZIP_CHIP_H

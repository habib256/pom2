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

#include "NoSlotClock.h"

#include "ByteIO.h"

#include "HostClock.h"

#include <algorithm>
#include <ctime>
#include <utility>

namespace pom2 {

std::tm NoSlotClock::defaultTimeFn()
{
    // HostClock.h: the host's local time, or a recording's own clock.
    return hostLocalTimeNow();
}

NoSlotClock::NoSlotClock() : timeFn_(&NoSlotClock::defaultTimeFn), centi_(&hostCentisecondsNow) {}

NoSlotClock::NoSlotClock(TimeFn fn, std::function<bool()> zoneless, std::function<int()> centi)
    : timeFn_(fn ? std::move(fn) : TimeFn(&NoSlotClock::defaultTimeFn)), zoneless_(std::move(zoneless)),
      centi_(std::move(centi)) {}

std::tm NoSlotClock::sampleTime(int& centi) const
{
    // The second may turn between the two calls: take a pair that did not.
    for (;;) {
        const int before = centi_ ? centi_() : 0;
        const std::tm tm = timeFn_();
        centi = centi_ ? centi_() : 0;
        if (centi >= before) return tm;
    }
}

void NoSlotClock::onReset()
{
    // SmartWatch hardware reset (per AppleWin's CNoSlotClock::Reset): the
    // comparison register restarts at the top of the magic key, writes
    // are re-enabled, and any half-shifted clock readout is dropped.
    writeEnabled_ = true;
    readingClock_ = false;
    bitsMatched_  = 0;
    bitsRead_     = 0;
}

NoSlotClock::Phase NoSlotClock::phase() const
{
    if (!enabled_)        return Phase::Idle;
    if (readingClock_)    return Phase::ReadingClock;
    if (bitsMatched_ > 0) return Phase::MatchingKey;
    return Phase::Idle;
}

std::time_t NoSlotClock::toTime(std::tm& tm, bool zoned) const
{
    if (zoneless_ && zoneless_()) return pom2::utcToTime(tm);
    return zoned ? pom2::hostClockToTime(tm) : pom2::hostClockInstant(tm);
}

std::tm NoSlotClock::addSeconds(std::tm tm, int64_t seconds) const
{
    if (!set_) return tm;
    // The chip's counters are in no zone ([B] DS1215 sheet): the offset gives their
    // fields as UTC. Through the host's zone, a time set across its daylight-saving
    // change moved by an hour (bug hunt 2026-12-30).
    // `tm` came from localtime (a zoneless source's goes through no zone at
    // all): its tm_isdst already says which of a
    // repeated autumn hour it is. Forcing -1 let mktime pick summer time for
    // the second one, so a set clock read 01:00 twice an hour apart and then
    // jumped ([B] DS1216E: the chip counts elapsed time; bug hunt 2026-11-17).
    // While a recording of host input runs, its clock is not the host's local
    // time and is converted without the host's zone (HostClock.h).
    std::time_t t = toTime(tm, zoned_);
    if (t == static_cast<std::time_t>(-1)) return tm;
    t += static_cast<std::time_t>(seconds);
    return zoned_ && !(zoneless_ && zoneless_()) ? pom2::hostClockFromTime(t) : pom2::utcTime(t);
}

namespace {
int fromBcd(uint8_t v) { return (v >> 4) * 10 + (v & 0x0F); }
}  // namespace

// The 64th bit of a data transfer: a transfer that wrote anything sets the
// clock — kept as an offset from host time, as MAME's ds1215 `set_time`.
// Reserved bits read 0 ([B] p. 5-23; [D] MAME ds1215.cpp:246-252 @ mame0289): sec/min bit 7,
// hours bit 6 (24-hour mode), date bits 7-6, month bits 7-5. Bit 7 of the
// hours register is NOT reserved — it is the 12/24-hour mode select, decoded
// in `hourFromRegister` below.
//
// [B] Register map and bit meanings are Dallas's own, from the `DS1216E
// SmartWatch ROM 64/256K` data sheet in the `1992 Dallas Semiconductor
// Product Data Book`, pp. 5-22..5-25 (fetched 2026-11-01 from bitsavers,
// components/dallasSemiconductor/_dataBooks). The same pages confirm, for
// the record, what POM2 already did: the 64-bit comparison pattern is
// C5 3A A3 5C C5 3A A3 5C sent "LSB to MSB" (Figure 1 — note the prose
// NOTE under that figure drops a byte, the table is the authority); a
// mismatch means "the pointer does not advance and all subsequent write
// cycles are ignored" (the sticky disable); "if a read cycle occurs at any
// time during pattern recognition, the present sequence is aborted and the
// comparison register pointer is reset"; and the eight registers are
// 0.01 s / seconds / minutes / hour / day / date / month / year, stepped
// "starting with bit 0 of register 0 and ending with bit 7 of register 7".
//
// NOT modelled, and stated rather than guessed ([B] p. 5-23): bits 4 and 5 of the DAY
// register are the RESET-pin enable and the oscillator control ("when set
// to logic 1, the oscillator is turned off"), and the data sheet says both
// ship as 1. POM2 reads them back as 0 — which is the state of a running
// clock whose RESET pin is live — and ignores them on a write, so a guest
// cannot stop POM2's clock the way it could stop the chip's. Honouring the
// oscillator bit would mean a driver that writes the day register with bit 5
// set freezes the host clock, and no Apple II NSC driver POM2 has been able
// to read does that deliberately; the risk of freezing a user's clock
// outweighs the fidelity until one is found that needs it.

namespace {
/// The hours register, [B] DS1216E data sheet p. 5-23, "AM-PM/12-24 MODE":
/// "Bit 7 ... is the 12- or 24-hour mode select bit. When high, the 12-hour
/// mode is selected. In the 12-hour mode, bit 5 is the AM/PM bit with logic
/// high being PM. In the 24-hour mode, bit 5 is the second 10-hour bit
/// (20-23 hours)." Returns the hour in the 0-23 the C library wants.
int hourFromRegister(uint8_t reg)
{
    if ((reg & 0x80) == 0) return fromBcd(reg & 0x3F);   // 24-hour, 00-23
    int h = fromBcd(static_cast<uint8_t>(reg & 0x1F));   // 12-hour, 01-12
    if (h == 12) h = 0;                                  // 12 AM is midnight
    if (reg & 0x20) h += 12;                             // PM
    return h;
}
}  // namespace

void NoSlotClock::endTransfer()
{
    if (written_) {
        auto byte = [&](int n) { return static_cast<uint8_t>(writeShift_ >> (8 * n)); };
        std::tm set{};
        set.tm_sec  = fromBcd(byte(1) & 0x7F);
        set.tm_min  = fromBcd(byte(2) & 0x7F);
        set.tm_hour = hourFromRegister(byte(3));
        set.tm_mday = fromBcd(byte(5) & 0x3F);
        set.tm_mon  = fromBcd(byte(6) & 0x1F) - 1;
        int nowCenti = 0;
        const std::tm now = sampleTime(nowCenti);
        // The chip keeps a two-digit year ([B] p. 5-24, Figure 2: register 7,
        // 00-99). POM2 puts it in the HOST's century: a guest that writes 96
        // in 2026 gets 2096, and reads 96 back. Year 00 is a leap year, as
        // 2000 is: [B] Maxim/Dallas DS1216 data sheet, REV 031704, p. 1 (page
        // image), "Leap-Year Compensation Valid Up to 2100".
        set.tm_year = (now.tm_year / 100) * 100 + fromBcd(byte(7));   // same century
        set.tm_isdst = -1;
        std::tm host = now;   // its tm_isdst as resolved (see addSeconds)
        // Without the host's zone while a recording's clock is in place
        // (HostClock.h): the offset must not depend on where it replays.
        const std::time_t a = pom2::utcToTime(set), b = toTime(host, false);
        if (a != static_cast<std::time_t>(-1) && b != static_cast<std::time_t>(-1)) {
            offsetSec_ = static_cast<int64_t>(a) - static_cast<int64_t>(b);
            // [B] SMT manual pp. 28-29 (register 0, "1/100", 00-99): written too.
            const int centi = centi_ ? std::min<int>(fromBcd(byte(0)), 99) - nowCenti : 0;
            offsetSec_  -= centi < 0 ? 1 : 0;
            offsetCenti_ = static_cast<uint8_t>(centi < 0 ? centi + 100 : centi);
            set_ = true;
            zoned_ = false;
            // DAY counts on its own (Figure 2, 01-07): keep the written value
            // as an offset from the date's weekday. Out of range: derived.
            const int day = fromBcd(byte(4) & 0x07);
            const int wday = pom2::utcTime(a).tm_wday;
            dowAdjust_ = (day >= 1 && day <= 7)
                ? static_cast<uint8_t>((day - 1 - wday + 14) % 7) : 0;
        }
        twelveHour_ = (byte(3) & 0x80) != 0;   // the mode is stored (p. 5-23)
    }
    written_      = false;
    readingClock_ = false;
    bitsRead_     = 0;
    // AppleWin: exiting the transfer does NOT auto-restart pattern
    // matching; the host has to re-issue 64 key bits.
    writeEnabled_ = true;
    bitsMatched_  = 0;
}

void NoSlotClock::loadClockSnapshot()
{
    int centisecond = 0;
    const std::tm host = sampleTime(centisecond);
    centisecond += offsetCenti_;
    const std::tm tm = addSeconds(host, offsetSec_ + centisecond / 100);
    centisecond %= 100;
    auto packBcd = [](int lsb, int msb) -> uint8_t {
        lsb = std::clamp(lsb, 0, 9);
        msb = std::clamp(msb, 0, 9);
        // The chip shifts out LSB-first per byte (D0 of byte 0 first),
        // so we pack the low BCD nibble in bits 0-3 and the high BCD
        // nibble in bits 4-7. Mirrors AppleWin's WriteNibble(low) then
        // WriteNibble(high) sequence per field.
        return static_cast<uint8_t>((msb << 4) | lsb);
    };

    // Field-by-field, per `CNoSlotClock::PopulateClockRegister`:
    //   byte 0 : centi-seconds   (BCD, 00-99)
    //   byte 1 : seconds         (BCD, 00-59)
    //   byte 2 : minutes         (BCD, 00-59)
    //   byte 3 : hours           (BCD, 00-23; 12-hour: bit 7, PM = bit 5)
    //   byte 4 : day-of-week     (1-7; AppleWin convention 1=Sunday,
    //                             shifted by the day the guest wrote)
    //   byte 5 : date            (BCD, 01-31)
    //   byte 6 : month           (BCD, 01-12)
    //   byte 7 : year            (BCD, 00-99)
    // Hundredths: [B] Dallas DS1215 sheet, Figure 5, 00-99.
    // [B] DS1216E data sheet (Dallas 1992 Product Data Book) p. 5-24,
    // Figure 2 (page image): register 1 holds BCD 00-59.
    // Represent a host leap second by repeating the final second.
    const int sec = std::clamp(tm.tm_sec, 0, 59);
    const int min = tm.tm_min;
    const int hr  = tm.tm_hour;
    // [B] 1 = Sunday: SMT, No-Slot Clock Utilities Disk text (04/21/91), v1.4: "A 1
    // represents Sunday, a 2 Monday, ... up to a 7 for Saturday". Against it, [B] SMT's
    // Users Manual p. 29 (page image): "01 = Monday, 07 = Sunday". The chip only counts
    // 1-7; a day the guest writes is kept (dowAdjust_). [D] AppleWin @ d3c98bae: Sunday.
    const int dow = (tm.tm_wday + dowAdjust_) % 7 + 1;
    // [B] p. 5-23 / p. 5-24 Figure 2: in 12-hour mode bit 7 is set, bit 5 is
    // PM and the hour runs 01-12. [D] MAME ds1215.cpp:152-166 @ mame0289.
    const int hr12 = hr % 12 == 0 ? 12 : hr % 12;
    const uint8_t hoursReg = twelveHour_
        ? static_cast<uint8_t>(0x80 | (hr >= 12 ? 0x20 : 0) | packBcd(hr12 % 10, hr12 / 10))
        : packBcd(hr % 10, hr / 10);
    const int dom = tm.tm_mday;
    const int mon = tm.tm_mon + 1;             // 1-12
    const int yr  = tm.tm_year % 100;          // 00-99

    uint64_t r = 0;
    r |= static_cast<uint64_t>(packBcd(centisecond % 10, centisecond / 10)) <<  0;
    r |= static_cast<uint64_t>(packBcd(sec % 10, sec / 10))                 <<  8;
    r |= static_cast<uint64_t>(packBcd(min % 10, min / 10))                 << 16;
    r |= static_cast<uint64_t>(hoursReg)                                    << 24;
    r |= static_cast<uint64_t>(packBcd(dow % 10, dow / 10))                 << 32;
    r |= static_cast<uint64_t>(packBcd(dom % 10, dom / 10))                 << 40;
    r |= static_cast<uint64_t>(packBcd(mon % 10, mon / 10))                 << 48;
    r |= static_cast<uint64_t>(packBcd(yr  % 10, yr  / 10))                 << 56;
    clockShift_ = r;
    writeShift_ = r;
    written_    = false;
    bitsRead_   = 0;
}

uint8_t NoSlotClock::interceptRead(uint16_t addr, uint8_t romByte)
{
    if (!enabled_) return romByte;

    // The DS1216E's behaviour pivots on A2 of the read address.
    // AppleWin's `CNoSlotClock::Read`:
    //   if (address & 0x04) → ClockRead   (D0 returns next clock bit)
    //   else                → ClockWrite  (A0 feeds next key bit)
    const bool isClockRead = (addr & 0x04) != 0;

    if (isClockRead) {
        // ── Read cycle (A2 = 1) ──────────────────────────────────────
        if (!readingClock_) {
            // [B] DS1216E p. 5-23: an A2=1 read while the matcher is still in
            // pattern-recognition phase RESETS the matcher and re-
            // enables writes. (This is how a misfired sequence
            // recovers without a system reset.)
            writeEnabled_ = true;
            bitsMatched_  = 0;
            return romByte;
        }
        // Clock-readout phase: shift one bit onto D0. [B] DS1216E p. 5-22
        // (page image): "All pins pass through … except pin 20 (CE), which is
        // inhibited during the transfer of time information" — the ROM is
        // deselected, so nothing drives D1..D7. [F] POM2 hands back the ROM
        // byte's D1..D7 (as AppleWin does); what the Apple's bus shows there
        // is unmeasured (likely the floating bus). Drivers use D0 only.
        const uint8_t bit = static_cast<uint8_t>(clockShift_ & 1);
        clockShift_ >>= 1;
        ++bitsRead_;
        if (bitsRead_ >= 64) {
            endTransfer();
        }
        return static_cast<uint8_t>((romByte & 0xFE) | bit);
    }

    // ── Write cycle (A2 = 0): pattern-match phase ────────────────────
    // After a single bad bit the chip is "wedged" — writes are sticky-
    // disabled until an A2=1 read clears them. Pass-through still
    // returns the ROM byte verbatim; the chip is just no longer
    // listening to A0.
    if (!writeEnabled_) return romByte;

    if (readingClock_) {
        // AppleWin: during clock-readout, even A2=0 writes count
        // against the 64-bit shift (the host is expected to read
        // from A2=1 addresses, but any read in the range progresses
        // the shift register). Simulate that progression so a
        // misbehaving caller doesn't desync the chip.
        //
        //   void CNoSlotClock::ClockWrite(int address) {
        //       ...
        //       else if (m_ClockRegister.NextBit())
        //           m_bClockRegisterEnabled = false;
        //   }
        //
        // NextBit advances the SHARED ring position that ClockRead's
        // ReadBit reads from, so the bit is consumed, not merely
        // counted. Shifting the counter without shifting the register
        // (what this did) desynced the two: the next A2=1 read handed
        // back the bit this access had already burned, every following
        // bit came out one position late, and the last one was lost when
        // the counter hit 64 — a driver that interleaves a stray write
        // into its read loop got a garbled date rather than a shifted
        // one.
        // ...and it WRITES: A0 is the data bit, into the register bit this
        // cycle transfers ([B] DS1216E data sheet p. 5-23: after the 64-bit
        // match it will "either receive data on Data In (A0) or transmit data
        // on Data Out (DQ0), depending on the level of READ/WRITE (A2)";
        // [D] MAME ds1216e). AppleWin drops
        // it — so a SET-TIME utility's clock reverted to host time.
        const uint64_t mask = uint64_t(1) << bitsRead_;
        writeShift_ = (addr & 1) ? (writeShift_ | mask) : (writeShift_ & ~mask);
        written_ = true;
        clockShift_ >>= 1;
        ++bitsRead_;
        if (bitsRead_ >= 64) endTransfer();
        return romByte;
    }

    const uint8_t got      = static_cast<uint8_t>(addr & 1);
    const uint8_t expected = static_cast<uint8_t>((kMagicKey >> bitsMatched_) & 1);
    if (got == expected) {
        ++bitsMatched_;
        if (bitsMatched_ >= 64) {
            // 64 key bits matched — latch a fresh time snapshot and
            // enter clock-readout phase.
            loadClockSnapshot();
            readingClock_ = true;
        }
    } else {
        // Sticky mismatch — disable further writes per Dallas spec.
        writeEnabled_ = false;
    }
    return romByte;
}

// ─── Snapshot / rewind ──────────────────────────────────────────────────
// See the header for why the bit cursors have to travel. Fixed layout per
// version (v1 18 bytes, v2 35, v3 37, v4 38), self-identifying, tolerant of a
// foreign blob and refusing a truncated one.

namespace {
constexpr uint32_t kNscSnapMagic   = 0x43534E32u;   // '2NSC'
constexpr uint16_t kNscSnapVersion = 4;   // v2: + the set-time offset and transfer
                                          // v4: a set clock's offset gives UTC fields,
                                          //     + its hundredths
                                          // v3: + 12-hour mode, day offset
/// Highest version this reader understands. TOLERANT on purpose — see the
/// same constant in `Sony35Drive.cpp`: a strict equality test turns the next
/// format bump into "every .pom2snap the shipped build wrote is unloadable".
constexpr uint16_t kNscSnapVersionMax = kNscSnapVersion;
}  // namespace

void NoSlotClock::appendSnapshotState(std::vector<uint8_t>& out) const
{
    byteio::putU32(out, kNscSnapMagic);
    byteio::putU16(out, set_ && !zoned_ ? kNscSnapVersion : uint16_t{3});   // v3 reads in older builds
    out.push_back(writeEnabled_ ? 1 : 0);
    out.push_back(readingClock_ ? 1 : 0);
    out.push_back(bitsMatched_);
    out.push_back(bitsRead_);
    byteio::putU64(out, clockShift_);
    byteio::putU64(out, writeShift_);                       // v2
    out.push_back(written_ ? 1 : 0);
    byteio::putU64(out, static_cast<uint64_t>(offsetSec_));
    out.push_back(twelveHour_ ? 1 : 0);                     // v3
    out.push_back(dowAdjust_);
    if (set_ && !zoned_) out.push_back(offsetCenti_);       // v4
}

std::size_t NoSlotClock::snapshotSize(const uint8_t* data, std::size_t len)
{
    byteio::Reader r(data, len);
    if (!r.has(6) || r.u32() != kNscSnapMagic) return 0;
    const uint16_t version = r.u16();
    return 6 + 4 + 8 + (version >= 2 ? 8 + 1 + 8 : 0) + (version >= 3 ? 2 : 0) + (version >= 4 ? 1 : 0);
}

bool NoSlotClock::loadSnapshotState(const uint8_t* data, std::size_t len, bool commit)
{
    if (!data) return false;
    byteio::Reader r(data, len);
    if (!r.has(4 + 2 + 4 + 8)) return false;
    if (r.u32() != kNscSnapMagic) return false;
    const uint16_t version = r.u16();
    if (version == 0 || version > kNscSnapVersionMax) return false;
    // v2 carries the write path (shifter + written flag + offset): a v2 blob
    // without it is truncated, not a v1 one, and must be refused whole.
    if (!r.has(4 + 8 + (version >= 2 ? 8 + 1 + 8 : 0) + (version >= 3 ? 2 : 0) + (version >= 4 ? 1 : 0))) return false;
    if (!commit) return true;

    writeEnabled_ = r.u8() != 0;
    readingClock_ = r.u8() != 0;
    // Clamp, not mask: both cursors index a 64-bit shifter and are compared
    // with `>= 64` only AFTER an increment, so a crafted 200 would run the
    // matcher off the end of the key for good. `& 63` did bound them, but it
    // also REWROTE the one legal value it could not represent: `bitsMatched_`
    // rests at exactly 64 for the whole clock-readout phase (it is not zeroed
    // when the key completes), and masking sent that state back to 0 — a
    // rewind taken mid-readout came back with the matcher at the top of the
    // key. `min` keeps 64 and still rejects everything above it.
    // The two cursors have DIFFERENT resting ranges, which is why one mask
    // could not serve both: `bitsMatched_` legitimately sits at 64 for the
    // whole readout, `bitsRead_` is zeroed the instant it reaches 64 and so
    // never rests above 63.
    bitsMatched_  = static_cast<uint8_t>(std::min<int>(r.u8(), 64));
    bitsRead_     = static_cast<uint8_t>(std::min<int>(r.u8(), 63));
    // `kMagicKey >> bitsMatched_` is undefined at 64, and the matcher arm
    // only runs while `readingClock_` is false — a pairing every state this
    // chip can reach honours (64 matched ⇒ readout). A blob that says
    // otherwise is inconsistent, so restart the matcher rather than shift.
    if (!readingClock_ && bitsMatched_ >= 64) bitsMatched_ = 0;
    clockShift_   = r.u64();
    if (version >= 2) {
        writeShift_ = r.u64();
        written_    = r.u8() != 0;
        offsetSec_  = static_cast<int64_t>(r.u64());
        // A set clock stays within its century of the host's; an offset
        // near INT64_MAX overflowed addSeconds (signed, undefined).
        constexpr int64_t kMaxOffset = 400LL * 366 * 24 * 60 * 60;
        if (offsetSec_ > kMaxOffset || offsetSec_ < -kMaxOffset) offsetSec_ = 0;
    } else {
        writeShift_ = clockShift_; written_ = false; offsetSec_ = 0;
    }
    set_ = version >= 4 || offsetSec_ != 0;
    zoned_ = version < 4 && set_;   // it counts in the host's zone until the next set
    // v3: an older record predates both and reads back 24-hour, day derived.
    twelveHour_ = false;
    dowAdjust_  = 0;
    if (version >= 3) {
        twelveHour_ = r.u8() != 0;
        const uint8_t adj = r.u8();
        dowAdjust_ = adj <= 6 ? adj : 0;   // a crafted value is not trusted
    }
    offsetCenti_ = version >= 4 ? static_cast<uint8_t>(std::min<int>(r.u8(), 99)) : uint8_t{0};
    return true;
}

}  // namespace pom2

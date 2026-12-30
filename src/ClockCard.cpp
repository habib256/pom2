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

#include "ClockCard.h"

#include "CpuClock.h"
#include "HostClock.h"
#include "Logger.h"
#include "ResourcePaths.h"
#include "SlotRomAsm.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstring>
#include <cstddef>
#include <ctime>
#include <fstream>
#include <iterator>
#include <vector>

namespace {

// uPD1990AC mode codes carried on C0/C1/C2 (bits 3,4,5 of the $C0n0
// write). [D] MAME upd1990a.h:76-91 @ mame0289 defines the full 16-entry table; the
// parallel uPD1990AC's 3-bit C field reaches codes 0..7 only, so the
// interval timers (MODE_TP_*_INT, enum 8..11) are uPD4990A-serial-only
// and unreachable here.
//
// Code 7 is NOT "TP 4096 Hz". [D] MAME upd1990a.cpp:198-205 @ mame0289 (`stb_w`):
//
//     if (is_serial_mode())  m_c = m_shift_reg[6];
//     else { m_c = m_c_unlatched; if (m_c == 7) m_c = MODE_TEST; }
//
// and `is_serial_mode()` (`:63-67 @ mame0289`) is `m_variant == TYPE_4990A &&
// m_c_unlatched == 7`. `a2thunderclock.cpp:94 @ mame0289` instantiates a plain
// `UPD1990A(config, m_upd1990ac, 32.768_kHz_XTAL)`, so on THIS card the
// parallel branch always runs and C=7 always means MODE_TEST (enum 15).
// MODE_TP_4096HZ (enum 7) is reachable only through the serial command
// byte of a uPD4990A, which the ThunderClock+ does not have. The shipped
// firmware never writes 7 either — it offers 64/256/2048 Hz only.
// [B] NEC uPD1990AC data sheet (1983 NEC ICs for Consumer Use) p. 796,
// COMMAND SPECIFICATIONS (page image): C2 C1 C0 = 000 Hold, 001 Shift,
// 010 Time Set, 011 Time Read, 100/101/110 TP 64/256/2048 Hz, 111 TEST.
constexpr uint8_t kModeRegisterHold = 0x00;
constexpr uint8_t kModeShift        = 0x01;
constexpr uint8_t kModeTimeSet      = 0x02;
constexpr uint8_t kModeTimeRead     = 0x03;
constexpr uint8_t kModeTp64Hz       = 0x04;
constexpr uint8_t kModeTp256Hz      = 0x05;
constexpr uint8_t kModeTp2048Hz     = 0x06;
constexpr uint8_t kModeTest         = 0x07;   // MAME MODE_TEST, not TP 4096 Hz

// $C0n0 write-side bit positions.
constexpr uint8_t kBitDataIn    = 0x01;
constexpr uint8_t kBitClk       = 0x02;
constexpr uint8_t kBitStb       = 0x04;
constexpr uint8_t kBitIrqEnable = 0x40;   // bit 6 — [B] ThunderClock Plus manual
                                          // p. 5-1: INTERRUPT CONTROL REGISTER

// uPD1990AC crystal — 32.768 kHz: [B] NEC uPD1990AC data sheet (1983 NEC
// Integrated Circuits for Consumer Use p. 792, page image): "employs the oscillation
// of a 32.768 kHz crystal as a reference". ([D] MAME a2thunderclock.cpp:94 @ mame0289.) TP rates are
// derived as XTAL / divider; see programTpTimer().
constexpr int kChipXtalHz = 32768;

uint8_t toBcd(int n)
{
    if (n < 0) n = 0;
    if (n > 99) n = 99;
    return static_cast<uint8_t>(((n / 10) << 4) | (n % 10));
}

int bcdToInt(uint8_t b)
{
    return ((b >> 4) & 0x0F) * 10 + (b & 0x0F);
}

std::tm hostLocalTime()
{
    return pom2::hostLocalTimeNow();   // HostClock.h: or a recording's own clock
}

}  // namespace

ClockCard::ClockCard(int slotNum) : ClockCard(slotNum, &hostLocalTime) {}

ClockCard::ClockCard(int slotNum, TimeFn fn, bool probeDump)
    : slot(slotNum), timeFn(fn)
{
    buildRom();
    if (probeDump) tryLoadDump();
    onReset();
    // [D] MAME upd1990a.cpp:85, 222-228 @ mame0289 — the latched mode starts as
    // REGISTER_HOLD (device_start: `m_c = 0`), and REGISTER_HOLD is a 64 Hz TP
    // mode, so TP runs. MAME only arms the timer at the first STB,
    // which leaves a freshly started chip with TP off in a mode that drives
    // it. A real card's chip is battery-backed (two 1.5 V N cells, [B] manual
    // App. B) and has been ticking since they went in; A2osX's ThunderClock IRQ setup relies on that:
    // it writes $60 (enable + C2) with no STB and waits for 64 Hz ticks that
    // POM2 never produced, so every task that sleeps never woke (2026-10-23).
    setTpRate(kChipXtalHz / 512);
}

std::unique_ptr<ClockCard> ClockCard::makeForTest(int slotNum, TimeFn fn,
                                                  bool probeDump)
{
    return std::unique_ptr<ClockCard>(new ClockCard(slotNum, fn, probeDump));
}

void ClockCard::onReset()
{
    // The bus RESET reaches the CARD, not the chip.
    // [B] NEC uPD1990AC data sheet (1983 NEC ICs for Consumer Use) p. 802,
    //     NEC's example supply: VDD held up by a battery behind a power-down
    //     protection circuit (VDD = 2.0-5.5 V, p. 793) — and the chip has no
    //     reset pin. So nothing inside it changes at a RESET, nor at a power
    //     cycle of the Apple: the time counter, the TP rate, a Time Set in
    //     progress (userOffset*, counterHeld_), and — since 2026-11-29 — the
    //     shift register, the latched command, test mode and a data-out in
    //     progress. Until then this function zeroed those four while its own
    //     comment said the chip had no reset: a program that latched TIME
    //     READ, took a Ctrl-Reset and shifted the time out read zeros.
    // [D] MAME upd1990a.cpp:89 @ mame0289 sets `m_testmode = false` in
    //     device_start (power applied to the EMULATED device), which is this
    //     object's construction here, not a bus reset.
    // [F] The chip's state when its battery is first connected: the data
    //     sheet gives none for the command latch. POM2's constructor values
    //     stand in for it.
    prevWrite          = 0;
    // RESET disables the CARD's interrupt hardware ([B] ThunderClock Plus
    // manual 5-2 point 2). It does not stop TP (see above): stopping it left
    // a guest that enables interrupts after a reset with no tick at all.
    irqEnabled_        = false;
    // [B] The schematic: /RES presets the hold-clear flip-flop. The dummy read
    // of STA $C080,Y releases it, which is why the manual (p. 5-2) forbids
    // absolute addressing for this register.
    clearIrqRequest();
    irqHeldClear_ = true;
}

std::tm ClockCard::effectiveTime() const
{
    // A Time Set holds the counter until the next group-0 command (NEC
    // p. 797, see ClockCard.h): it reads the set instant, not one that ran.
    if (counterHeld_) return zoned_ ? pom2::hostClockFromTime(heldTime_) : pom2::utcTime(heldTime_);
    std::tm host = timeFn();
    if (!userOffsetActive) return host;
    // Compose `host + offset` via std::mktime / localtime_r so the
    // BCD bytes that come out the shift register reflect the user's
    // set time + elapsed real seconds since the counter was released.
    // (Without the host's zone while a recording of host input runs:
    // pom2::hostClockToTime, HostClock.h.)
    std::time_t hostT = zoned_ ? pom2::hostClockToTime(host) : pom2::hostClockInstant(host);
    if (hostT == static_cast<std::time_t>(-1)) return host;
    hostT += userOffsetSeconds;
    return zoned_ ? pom2::hostClockFromTime(hostT) : pom2::utcTime(hostT);
}

void ClockCard::latchTimeToShiftReg()
{
    const std::tm lt = effectiveTime();
    // tm_wday: 0=Sun..6=Sat — matches uPD1990AC's day-of-week field
    // layout (ThunderClock manual p. 2-10: "0=SUN"). ProDOS DOES consult
    // it: [C] the ProDOS 8 v2.4.3 ThunderClock driver derives the YEAR from
    // the day of week against the date (audit parite-upd1990a constat 2),
    // which is why a Time Set keeps the weekday it was given.
    const int dow   = (lt.tm_wday >= 0 && lt.tm_wday <= 6) ? lt.tm_wday : 0;
    const int month = lt.tm_mon + 1;        // tm_mon is 0..11
    shiftReg[0] = toBcd(lt.tm_sec);
    shiftReg[1] = toBcd(lt.tm_min);
    shiftReg[2] = toBcd(lt.tm_hour);
    shiftReg[3] = toBcd(lt.tm_mday);
    // shiftReg[4]: high nibble = month (4-bit binary, NOT BCD), low
    // nibble = day-of-week. Months 1..12 all fit in 4 bits. [D] MAME
    // upd1990a.cpp:124 @ mame0289 does the same; [B] NEC says why in its own words —
    // `uPD1990AC Serial I/O Calendar & Clock CMOS LSI`, pp. 792-805 of the
    // `1983 NEC Integrated Circuits for Consumer Use` data book (fetched
    // 2026-11-01 from bitsavers, components/nec/_dataBooks):
    //
    //   FUNCTION SPECIFICATIONS / Data format:
    //     "Binary Coded Decimal (except 'Month' which is Hexa-Decimal Code)"
    //   Fig. 1, the register map, MSB→LSB:
    //     Month (hex) | Day of Week | Ten's of days | Unit of days |
    //     Ten's of hours | Unit of hours | Ten's of minutes |
    //     Unit of minutes | Ten's of seconds | Unit of seconds
    //     — ten nibbles, and "DATA of 40 Bit Shift Register appears on
    //     DATA OUT terminal from LSB of Second."
    //   Data: "'Hours' 24 hour form", "Automatic adjustment of long and
    //     short months", and under Leap year: "the correction for length
    //     of the month is automatically performed and leap year is not
    //     automatically performed. But it is possible to set calendar
    //     FEB. 29, and the day after, it will be Mar. 1."
    //
    // [B] The command table on p. 796 is the one POM2's mode decode follows,
    // and it matches MAME's enum exactly: C2 C1 C0 = 000 Register Hold
    // (DATA OUT = 1 Hz, TEST MODE released), 001 Register Shift (DATA OUT
    // = LSB), 010 Time Set & Counter Hold (DATA OUT = LSB), 011 Time Read
    // (DATA OUT = 0.5 Hz), 100/101/110 TP = 64 / 256 / 2048 Hz (each
    // releasing TEST MODE), 111 TEST MODE. The data sheet also states the
    // group rule POM2 models: "Groups '0' and '1' hold their functions
    // independently" — a group-0 command cannot change the TP rate, nor a
    // group-1 command the register mode. Under TEST, SHIFT / TIME SET /
    // TIME READ show TP at 32 Hz (p. 798, page image).
    //
    // KNOWN DIVERGENCE, in POM2's favour and stated so it is not mistaken
    // for fidelity: POM2 synthesises these nibbles from the HOST clock on
    // every read, so its RUNNING calendar is Gregorian. The chip's is not —
    // it corrects month lengths but "leap year is not automatically
    // performed" ([B] p. 795), so a real ThunderClock+ goes from 28 February to 1 March
    // even in a leap year, where POM2 shows the 29th. Modelling that would
    // mean carrying the chip's own counter instead of the host's, which is
    // the one thing that makes POM2's clock survive a rewind. What a Time
    // Set WRITES is kept, though — a set 29 February and a set weekday read
    // back as written (commitTimeSetFromShiftReg).
    //
    // [F] the TP rate a chip comes up in: NEC documents no power-on default
    // for group 1. POM2 takes [D] MAME's (upd1990a.cpp:85, 222-228 @ mame0289:
    // m_c = 0, the REGISTER_HOLD divider); a guest that cares must latch a TP
    // command of its own. To settle: a scope on TP of a real uPD1990AC just
    // after its battery is connected.
    shiftReg[4] = static_cast<uint8_t>((month << 4) | (dow & 0x0F));
    // No year byte: the uPD1990A(C) has no year counter and the
    // ThunderClock firmware never clocks a 6th byte (see the 40-bit note
    // in the CLK handler). shiftReg[5] stays out of the shift path.
    shiftReg[5] = 0;
}

namespace {

// The chip has no year, and both its day of week and its day of month are
// counters of their own: [B] NEC p. 792, "This IC counts independently the
// month, date, day of the week, hour, minute and second"; p. 795, "it is
// possible to set calendar FEB. 29". POM2 keeps its time as an offset to the
// host clock, so it needs SOME year to turn the written fields into an
// instant — and since the guest never sees that year, pick the one nearest
// the host's in which the written date exists AND falls on the written
// weekday. Both then read back as written and keep counting together. The
// host year with `mktime` (the old code) replaced the weekday with the host
// year's and normalised a 29 February into 1 March; the ProDOS driver then
// dated files in the wrong year (audit parite-upd1990a constat 2). Past
// years are tried first at equal distance; 28 years cover every
// (date, weekday) pair of the Gregorian calendar between 1901 and 2099.
// A field the calendar cannot hold in any year (31 April, month 13 —
// malformed input the firmware never produces) falls back to the host
// year and mktime's normalisation, as before.
// The fields are the chip's counters, in no time zone ([B] NEC p. 795): counted
// as UTC. Through the host's zone, a time set across its daylight-saving change
// moved by an hour (bug hunt 2026-12-30).
std::time_t chipFieldsToTime(std::tm desired, int dow, int hostYear)
{
    const int mon = desired.tm_mon, mday = desired.tm_mday;
    for (int k = 0; k <= 28; ++k) {
        for (int sign : { -1, +1 }) {
            if (k == 0 && sign > 0) continue;
            std::tm t = desired;
            t.tm_year  = hostYear + sign * k;
            t.tm_isdst = -1;
            const std::time_t r = pom2::utcToTime(t);
            if (r == static_cast<std::time_t>(-1)) continue;
            if (t.tm_mon != mon || t.tm_mday != mday) continue;   // no such date
            if (dow >= 0 && dow <= 6 && t.tm_wday != dow) continue;
            return r;
        }
    }
    desired.tm_year  = hostYear;
    desired.tm_isdst = -1;
    return pom2::utcToTime(desired);
}

}  // namespace

void ClockCard::commitTimeSetFromShiftReg()
{
    // MODE_TIME_SET: the 40 bits go into the time counter as they are
    // ([D] MAME upd1990a.cpp:257-259 @ mame0289). POM2 has no separate
    // time counter (we synthesise BCD bytes from `timeFn()` each read), so
    // we decode shiftReg → time_t and HOLD it (NEC p. 797); the delta to
    // the host clock is taken at release (releaseHeldCounter).
    std::tm desired{};
    desired.tm_sec  = bcdToInt(shiftReg[0]);
    desired.tm_min  = bcdToInt(shiftReg[1]);
    desired.tm_hour = bcdToInt(shiftReg[2]);
    desired.tm_mday = bcdToInt(shiftReg[3]);
    desired.tm_mon  = ((shiftReg[4] >> 4) & 0x0F) - 1;     // 1..12 → 0..11
    const int dow   = shiftReg[4] & 0x0F;                  // 0=SUN..6=SAT

    const std::time_t desiredT =
        chipFieldsToTime(desired, dow, timeFn().tm_year);
    if (desiredT == static_cast<std::time_t>(-1)) {
        // Malformed input — leave the clock alone so a botched
        // TIME_SET doesn't poison subsequent reads.
        return;
    }
    heldTime_    = desiredT;
    zoned_       = false;
    counterHeld_ = true;
}

void ClockCard::releaseHeldCounter()
{
    if (!counterHeld_) return;
    std::tm hostTm = timeFn();
    const std::time_t hostT = zoned_ ? pom2::hostClockToTime(hostTm) : pom2::hostClockInstant(hostTm);
    if (hostT == static_cast<std::time_t>(-1)) return;
    userOffsetSeconds = heldTime_ - hostT;
    userOffsetActive  = true;
    counterHeld_      = false;
    dataOutCycles_    = 0;   // NEC p. 797: a Time Set resets the divider too
}

uint8_t ClockCard::deviceSelectRead(uint8_t low4)
{
    // Bit 7 = DATA OUT, bit 6 = TP, bit 5 = the interrupt request; the other
    // bits read 0. No offset decode but A3.
    // [A] Schematic traced from a real rev. 880-02 board (M. Aikens, markadev/
    //     AppleII-RevEng @ c98d14e8), page image: each status read latches A3.
    //     A3 = 1 clears the request and holds it clear; A3 = 0 re-arms the
    //     card and clears nothing. One person's trace, one board revision.
    // [B] ThunderClock Plus manual (a re-typed PDF, text) listing C-2 lines
    //     97-98: LDA $C088,Y then LDA $C080,Y clears a request. The example on
    //     p. 5-4 prints the two reads the other way round, which on that board
    //     leaves interrupts held off.
    // [D] MAME a2thunderclock.cpp:144-147 @ mame0289 answers DATA OUT alone,
    //     at every offset.
    const uint8_t out = static_cast<uint8_t>(
        (dataOut()   ? 0x80 : 0x00) |
        (tpLevel_    ? 0x40 : 0x00) |
        (irqPending_ ? 0x20 : 0x00));
    irqHeldClear_ = (low4 & 0x08) != 0;
    if (irqHeldClear_) clearIrqRequest();
    return out;
}

void ClockCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    // [A] Same schematic: a write lands at any $C0nX, loads the enable from
    // D6 and never clears a pending request — disabling only stops new ones.
    (void)low4;

    // $C0n0 bit 6 is the INTERRUPT CONTROL REGISTER enable latch: writing
    // $40 enables interrupts, any write with bit 6 clear disables them
    // ([B] ThunderClock Plus manual p. 5-1 / 5-2). The clock-read/write driver
    // always issues bit-6-clear writes, which is why "interrupts would be left
    // disabled after you read or wrote the THUNDERCLOCK" (p. 5-3). Enable is
    // independent of STB, so a bare $40 write arms IRQs without disturbing
    // the latched chip mode / TP rate.
    irqEnabled_ = (v & kBitIrqEnable) != 0;

    const bool clkPrev = (prevWrite & kBitClk) != 0;
    const bool clkNow  = (v         & kBitClk) != 0;
    const bool stbPrev = (prevWrite & kBitStb) != 0;
    const bool stbNow  = (v         & kBitStb) != 0;
    const uint8_t mode = static_cast<uint8_t>((v >> 3) & 0x07);

    // STB rising edge — latch the mode on C0/C1/C2.
    //   MODE_TIME_READ: load host time (+ optional user offset) into
    //                   shiftReg so the next 40 CLK pulses serialise it.
    //   MODE_TIME_SET : commit the shift register (loaded by the prior
    //                   40 CLK pulses in MODE_SHIFT) as the user-set
    //                   time. [D] MAME upd1990a.cpp:246-311 @ mame0289.
    //                   (40, not 48: NEC's own data sheet calls it a
    //                   "40 Bit Shift Register" — see latchTimeToShiftReg.
    //                   The CLK handler and the generated firmware both
    //                   always used 40; only these two lines said 48.)
    //   MODE_SHIFT / MODE_REGISTER_HOLD: no per-edge action — the chip
    //                   just remembers the mode.
    if (stbNow && !stbPrev) {
        // [B] NEC application note p. 1116 (page image, figure): Hold's 1 Hz is
        // the divider output that clocks the time counter, duty 50 %, so a
        // Hold strobe does not move it. [D] MAME `:223-224 @ mame0289` toggles
        // the pin on entry: not followed. [F] Which half is high (POM2: the
        // second). TIME_READ sets its own level below.
        if (mode == kModeRegisterHold && lastMode != kModeRegisterHold)
            dataOutStart_ = false;
        // Any other group-0 command ends a Time Set's counter hold — NEC
        // p. 797, and the application note p. 1117: "by setting another
        // Register Control command, such as Register Hold, Register Shift
        // or Time Read commands, the Time Counter will be started". Before
        // the TIME_READ latch below, so that read returns the set instant.
        if (mode == kModeRegisterHold || mode == kModeShift ||
            mode == kModeTimeRead)
            releaseHeldCounter();
        // Two latches, one per group ([B] NEC p. 796, page image: "Groups "0"
        // and "1" hold their functions independently"): a TP or TEST command
        // leaves the register mode, so DATA OUT and CLK go on as they were.
        // [D] MAME @ mame0289 has one latch, as POM2 had until 2026-12-23: a
        // TP command after SHIFT stopped the register. A record written then
        // can hold 4-7 here; it loads and acts as it did, until the next
        // group-0 command.
        if (mode < kModeTp64Hz) lastMode = mode;
        if (mode == kModeTimeRead) {
            latchTimeToShiftReg();
            // [B] NEC p. 797 and application note p. 1117 (page images): in
            // Time Read the pin is "LSB of the units of seconds (0.5 Hz)"
            // through the shift register — the seconds' parity, starting at
            // the latched LSB. [D] MAME upd1990a.cpp:296-304 @ mame0289
            // inverts the pin on entry instead (POM2's rule until 2026-12-22).
            // [F] The chip changes it at each second of its counter, which
            // also keeps reloading the register; POM2 latched the host time
            // once at a whole second, so it flips one second after the STB.
            dataOutStart_  = (shiftReg[0] & 0x01) != 0;
            dataOutCycles_ = 0;
        } else if (mode == kModeTimeSet) {
            commitTimeSetFromShiftReg();
        }
        // (Re)program the TP timer for the freshly-latched mode. The chip
        // reprograms TP on STB just like the read/set/shift functions
        // ([D] MAME upd1990a.cpp:187-366 @ mame0289).
        programTpTimer(mode);
    }

    // CLK rising edge — shift the 40-bit register right by one bit, in
    // MODE_SHIFT only ([D] MAME upd1990a.cpp:393 @ mame0289 gates on `m_c == MODE_SHIFT`;
    // in the other modes CLK does nothing to the register). Each byte
    // shifts towards LSB, the next byte's LSB sliding into its MSB, and
    // DATA_IN enters the MSB of the last one. POM2 used to shift in every
    // mode on the belief that ProDOS clocks the bits out in TIME_READ; the
    // card's firmware it calls does not — [C] `$C951` strobes TIME_READ ($18)
    // to latch the time, then SHIFT ($08), before its first CLK.
    if (clkNow && !clkPrev && lastMode == kModeShift) {
        // 40-BIT register, not 48. [D] MAME upd1990a.cpp:396 @ mame0289 shifts
        // `max_shift = is_serial_mode() ? 6 : 5` bytes, and `is_serial_mode()`
        // (:63-67) requires TYPE_4990A — a plain UPD1990A (what
        // a2thunderclock.cpp:94 instantiates) is ALWAYS 5 bytes. Confirmed by
        // the shipped firmware: [C] roms/thunderclock_u9_v1.3.bin's
        // nibble routine at $CACF emits 4 CLK pulses and the time-read
        // path calls it 10× = 40 pulses over sec/min/hour/day/month+dow —
        // there is no year field on this card. Shifting 48 bits made
        // MODE_TIME_SET land one byte out of alignment (every field slid:
        // a set of 23:58:59 Dec-31 read back as 00:59:58 day 23), and the
        // clock committed the garbage silently.
        const uint8_t dataIn = (v & kBitDataIn) ? 1 : 0;
        for (int i = 0; i < 4; ++i) {
            shiftReg[i] = static_cast<uint8_t>(
                (shiftReg[i] >> 1) | ((shiftReg[i + 1] & 0x01) << 7));
        }
        shiftReg[4] = static_cast<uint8_t>(
            (shiftReg[4] >> 1) | (dataIn << 7));
    }

    prevWrite = v;
}

void ClockCard::programTpTimer(uint8_t mode)
{
    // [D] MAME upd1990a.cpp:209-218 @ mame0289, run before the mode switch: REGISTER_HOLD
    // and the TP-rate modes re-enable the time counter and LEAVE test mode;
    // SHIFT / TIME_SET / TIME_READ leave the flag alone, which is what makes
    // a TEST → SHIFT sequence give a 32 Hz TP instead of the previous rate.
    const bool wasTest = testMode_;
    const bool pin = dataOut();
    if (mode == kModeRegisterHold ||
        (mode >= kModeTp64Hz && mode < kModeTest))
        testMode_ = false;
    else if (mode == kModeTest)
        testMode_ = true;
    // TIME READ's pulse is 0.5 Hz, 512 Hz under TEST: a change of rate starts
    // from the level on the pin. [F] The phase; NEC gives none.
    if (testMode_ != wasTest && lastMode == kModeTimeRead) {
        dataOutStart_  = pin;
        dataOutCycles_ = 0;
    }

    // [B] ThunderClock Plus p. 5-4 and ProDOS guide, RATE (PDF p. 10):
    // 64/256/2048 Hz. TUT restricts the choice to the first two.
    // [D] MAME upd1990a.cpp:313-323 @ mame0289 uses crystal divisors
    // 512/128/16. Normal time commands preserve TP. The 64 Hz after
    // setting time through '!' is a firmware effect [C] U9 v1.3.
    switch (mode) {
    case kModeRegisterHold:
        // A group-0 command does not touch TP — [B] NEC p. 796: "Groups "0"
        // and "1" hold their functions independently, in other word, the
        // command of the group "0" ("1") can change the group "0" ("1")
        // function mode only" — save the one exception p. 797 writes down:
        // "When TEST MODE is released by Register Hold MODE [000], TP
        // terminal is 64 Hz output." [D] MAME upd1990a.cpp:222-228 @
        // mame0289 sets 64 Hz on EVERY Hold; master 5cc9a8d408:260-264 does
        // what NEC says. Audit parite-upd1990a constat 3.
        if (wasTest) setTpRate(kChipXtalHz / 512);                   // 64 Hz
        break;
    case kModeTp64Hz:       setTpRate(kChipXtalHz / 512); break;   // 64 Hz
    case kModeTp256Hz:      setTpRate(kChipXtalHz / 128); break;   // 256 Hz
    case kModeTp2048Hz:     setTpRate(kChipXtalHz / 16);  break;   // 2048 Hz
    case kModeTest:
        // MAME `:344-359 @ mame0289` `case MODE_TEST`: stop the time counter, stop the
        // data-out pulse, arm the internal 1024 Hz test tick — and never
        // touch `m_timer_tp`. [B] against it: NEC 1983 data book, application
        // note p. 1112 (page image), "In this mode, TP terminal is the 32 Hz
        // output." Its p. 1118 (text layer) also says TEST cannot be entered
        // from Register Hold; not modelled. Nothing shipped latches this code.
        setTpRate(kChipXtalHz / 1024);   // 32 Hz
        break;
    case kModeShift:
    case kModeTimeSet:
    case kModeTimeRead:
        // [B] NEC p. 798 (page image): under TEST, SHIFT, TIME SET and TIME
        // READ all give TP = 32 Hz. [D] MAME `:240-242` (MODE_SHIFT) and
        // `:307-309 @ mame0289` (MODE_TIME_READ) program XTAL/1024 = 32 Hz
        // for the two; its TIME_SET does not. Outside test mode they leave TP
        // alone, which is what the `default:` below does.
        if (testMode_) setTpRate(kChipXtalHz / 1024);   // 32 Hz
        break;
    default:                /* TP rate unchanged */        break;
    }
}

void ClockCard::setTpRate(int hz)
{
    // [B] NEC 1983 data book p. 793, block diagram (page image): the rates are
    // taps of one 15-stage divider behind a multiplexer, so the same command
    // again changes nothing on the pin. It used to restart the half-period: a
    // guest repeating "64 Hz" faster than 7.8 ms never saw TP move. [F] A change
    // of rate starts a fresh half-period here, not at the divider's phase.
    if (hz == tpRateHz_ && tpHalfPeriodQ8_ != 0) return;
    tpRateHz_   = hz;
    tpAccumQ8_  = 0;
    if (hz <= 0) {
        tpHalfPeriodQ8_ = 0;
        tpLevel_        = false;
        return;
    }
    // The chip toggles TP at 2× the labelled rate, so a half-period (one
    // toggle) is CPU_HZ / (2·hz) emulated cycles. A full period (one rising
    // edge) is the IRQ-worthy event → `hz` IRQs/s.
    //
    // Held in 1/256ths of a cycle: the exact value is fractional (249.69 at
    // 2048 Hz) and rounding it to a whole cycle biased every toggle the same
    // way, so 2048 Hz came out at 2045.45. See the field's comment.
    tpHalfPeriodQ8_ = tpHalfPeriodQ8For(hz);
}

int ClockCard::tpHalfPeriodQ8For(int hz) const
{
    if (hz <= 0) return 0;
    const double q8 = timebaseHz() * 256.0 / (2.0 * hz);
    // Never zero: a 0 period would make advanceCycles' `while` never end.
    return q8 < 1.0 ? 1 : static_cast<int>(q8 + 0.5);
}

void ClockCard::setCpuClock(double hz)
{
    if (!machineClockSet_) applyMachineClock(hz);
}

void ClockCard::setMachineCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    machineClockSet_ = true;
    applyMachineClock(hz);
}

void ClockCard::applyMachineClock(double hz)
{
    if (!(hz > 0.0) || hz == cpuClockHz_) return;
    // A menu pacing notification never reaches here once machine time is set.
    const double oldTimebase = timebaseHz();
    cpuClockHz_ = hz;
    retime(oldTimebase);
}

void ClockCard::setStandardClock(double hz)
{
    if (!(hz > 0.0) || hz == standardClockHz_) return;
    const double oldTimebase = timebaseHz();
    standardClockHz_ = hz;
    retime(oldTimebase);
}

void ClockCard::retime(double oldTimebase)
{
    // An accelerator only changes how many standard cycles a CPU cycle is
    // worth: the phases, counted in standard cycles, stand. 1.0 exactly when
    // the two clocks are one — a stock machine converts nothing.
    const double timebase = timebaseHz();
    toStandard_ = timebase / cpuClockHz_;
    if (toStandard_ == 1.0) standardCarry_ = 0.0;
    if (timebase == oldTimebase) return;
    // The timebase itself moved (a standard change, or the CPU clock of a
    // card no standard clock was given): keep the oscillators' elapsed phase.
    dataOutCycles_ = static_cast<uint64_t>(
        static_cast<long double>(dataOutCycles_) * timebase / oldTimebase + 0.5L);
    const int oldHalfPeriod = tpHalfPeriodQ8_;
    // Re-derive DIRECTLY from the cached rate, not by replaying
    // programTpTimer(lastMode): that function's `default:` leaves the rate
    // untouched, so if the last latched mode was SHIFT / TIME_SET /
    // TIME_READ the armed timer kept its stale NTSC-derived period —
    // exactly contradicting this function's contract.
    if (tpRateHz_ > 0) {
        tpHalfPeriodQ8_ = tpHalfPeriodQ8For(tpRateHz_);
        if (oldHalfPeriod > 0)
            tpAccumQ8_ = std::min(tpHalfPeriodQ8_ - 1, static_cast<int>(
                static_cast<long double>(tpAccumQ8_) * tpHalfPeriodQ8_ /
                oldHalfPeriod + 0.5L));
    }
}

void ClockCard::clearIrqRequest()
{
    // Drop the request flip-flop and release the slot IRQ contribution.
    // The enable latch is intentionally left intact so a periodic TP
    // source re-asserts on the next rising edge once a read with A3 = 0 has
    // re-armed the card.
    if (irqPending_) {
        irqPending_ = false;
        assertIrq(false);
    }
}

bool ClockCard::dataOut() const
{
    // [D] MAME upd1990a.cpp:222-310 @ mame0289: SHIFT and TIME_SET put the register's
    // LSB on the pin; REGISTER_HOLD drives a 1 Hz square wave and TIME_READ
    // a 0.5 Hz one on a uPD1990A (512 Hz in test mode). `lastMode` is the
    // group-0 command, so a TP or TEST command changes none of this (4-7
    // come from an older record only and read as the register's LSB).
    double halfPeriod = 0.0;
    if (lastMode == kModeRegisterHold)  halfPeriod = timebaseHz() / 2.0;
    else if (lastMode == kModeTimeRead) halfPeriod = testMode_ ? timebaseHz() / 1024.0
                                                               : timebaseHz();
    if (halfPeriod <= 0.0) return (shiftReg[0] & 0x01) != 0;
    const auto toggles = static_cast<uint64_t>(static_cast<double>(dataOutCycles_) / halfPeriod);
    return dataOutStart_ != ((toggles & 1) != 0);
}

void ClockCard::advanceCycles(int cycles)
{
    if (cycles <= 0) return;
    // CPU cycles to the timebase's (identity on a stock machine; under an
    // accelerator the carried fraction keeps the sum exact).
    uint64_t standard = static_cast<uint64_t>(cycles);
    if (toStandard_ != 1.0) {
        const double t = static_cast<double>(cycles) * toStandard_ + standardCarry_;
        standard = static_cast<uint64_t>(t);
        standardCarry_ = t - static_cast<double>(standard);
    }
    dataOutCycles_ += standard;
    if (tpHalfPeriodQ8_ <= 0) return;
    // int64 for the running sum only: `cycles` can be a whole emulated second
    // in a test harness, and 1022727 × 256 already needs 28 bits before the
    // accumulator is added. The residue left after the loop is < one
    // half-period (≤ ~4.1 M in Q8, at 32 Hz), so the int32 member is safe.
    long long acc = static_cast<long long>(tpAccumQ8_) +
                    static_cast<long long>(standard) * 256;
    while (acc >= tpHalfPeriodQ8_) {
        acc -= tpHalfPeriodQ8_;
        const bool rising = !tpLevel_;     // level is about to go 0 → 1
        tpLevel_ = !tpLevel_;
        // The ThunderClock+ clocks its interrupt-request FF on the TP
        // rising edge; the FF drives the wire-OR'd slot IRQ while the
        // $C0n0 enable latch is set. assertIrq() is idempotent, so holding
        // the level across repeated edges (until a read with A3 = 1 clears it)
        // costs nothing.
        if (rising && irqEnabled_ && !irqHeldClear_) {
            irqPending_ = true;
            assertIrq(true);
        }
    }
    tpAccumQ8_ = static_cast<int>(acc);
}

void ClockCard::buildRom()
{
    rom.fill(0x00);

    // The fallback when roms/thunderclock_u9_v1.3.bin is absent. ProDOS
    // finds the card by the bytes at even offsets 0/2/4/6, copies its own
    // clock driver into the global page, and that driver CALLS THE CARD:
    // `LDA #$A3 / JSR $Cn0B / JSR $Cn08`, then parses $200 ([B] Apple II
    // Technical Note ProDOS #1, on clock cards: the card "deposits an ASCII
    // string in the GETLN input buffer in the form 07,04,14,22,46,57" —
    // month, day of week, date, hour, minute, second). The bytes were read
    // out of the ProDOS kernel on packaging/disks/CHROMABREAK.po. Until
    // 2026-10-20 this page held the signature and an RTS at $Cn08, so a
    // card without its dump read no time at all and $Cn0B ran into the
    // padding.
    //
    // Same entry convention as the Thunderware EPROM ([C] v1.3, +$08/+$0B): $Cn08 = SEC (read a
    // string), $Cn0B = CLC (write a character). [B] ThunderClock Plus
    // ch. IV and pp. 5-4–5: numeric reads and three TP rate selectors.
    // The full text formats and time-setting parser require the EPROM.
    // The read talks to the emulated uPD1990AC exactly as a
    // program would: TIME_READ with an STB pulse loads the time into the
    // shift register, SHIFT mode, then 40 CLK pulses, LSB first —
    // seconds, minutes, hours, date (BCD), then month (binary, high
    // nibble) and day of week. The slot's screen holes $0478+n / $04F8+n
    // hold the byte being assembled and the output position. Ends in
    // REGISTER_HOLD with interrupts off, as the manual says a read leaves
    // the card ([B] p. 5-2, 5-3).
    const auto dev   = static_cast<uint8_t>(0x80 + 16 * slot);    // $C0n0
    const auto tmp   = static_cast<uint8_t>(0x78 + slot);         // $0478+n
    const auto pos   = static_cast<uint8_t>(0xF8 + slot);         // $04F8+n
    const auto modeRead  = static_cast<uint8_t>(kModeTimeRead << 3);
    const auto modeShift = static_cast<uint8_t>(kModeShift << 3);

    pom2::SlotRomAsm a(rom, slot, "ThunderClock fallback");
    a.region("signature", 0x00, 0x08)
     .emit({ 0x08,               // PHP        — signature
             0xD8,               // CLD
             0x28,               // PLP        — signature
             0xD8,               // CLD
             0x58,               // CLI        — signature
             0x78,               // SEI
             0x70, 0x00 });      // BVS +0     — signature; falls into $Cn08
    a.region("entries", 0x08, 0x10)
     .emit({ 0x38 })             // $Cn08 SEC  — read
     .branch(0xB0, "read")       //       BCS read
     .emit({ 0x18 })             // $Cn0B CLC  — write a character
     .jmp("write");
    a.region("read", 0x10, 0xC0)
     .emit({ 0x98, 0x48,                        // TYA PHA
             0xA9, modeRead,                    // LDA #TIME_READ
             0x8D, dev, 0xC0,                   // STA $C0n0
             0x09, kBitStb,                     // ORA #STB
             0x8D, dev, 0xC0,                   // STA $C0n0 — load the time
             0xA9, modeShift,                   // LDA #SHIFT
             0x8D, dev, 0xC0,                   // STA $C0n0
             0x09, kBitStb,                     // ORA #STB
             0x8D, dev, 0xC0,                   // STA $C0n0
             0xA9, modeShift,                   // LDA #SHIFT
             0x8D, dev, 0xC0,                   // STA $C0n0 — STB low
             0xA9, 15,                          // LDA #15   — seconds go last
             0x8D, pos, 0x04 })                 // STA pos
     .label("byte")
     .emit({ 0xA2, 0x08 })                      // LDX #8
     .label("bit")
     .emit({ 0xAD, dev, 0xC0,                   // LDA $C0n0 — DATA_OUT in bit 7
             0x0A,                              // ASL A
             0x6E, tmp, 0x04,                   // ROR tmp
             0xA9, static_cast<uint8_t>(modeShift | kBitClk),
             0x8D, dev, 0xC0,                   // STA $C0n0 — CLK rising
             0xA9, modeShift,
             0x8D, dev, 0xC0,                   // STA $C0n0 — CLK low
             0xCA })                            // DEX
     .branch(0xD0, "bit")                       // BNE bit
     .emit({ 0xAC, pos, 0x04,                   // LDY pos
             0xA9, 0xAC,                        // LDA #','
             0x99, 0xFF, 0x01,                  // STA $01FF,Y — comma before
             0xC0, 0x03 })                      // CPY #3
     .branch(0xF0, "last")                      // BEQ last  — month + weekday
     .emit({ 0xAD, tmp, 0x04,                   // LDA tmp   — a BCD byte
             0x4A, 0x4A, 0x4A, 0x4A,            // LSR ×4
             0x09, 0xB0,                        // ORA #'0'
             0x99, 0x00, 0x02,                  // STA $0200,Y
             0xAD, tmp, 0x04,                   // LDA tmp
             0x29, 0x0F,                        // AND #$0F
             0x09, 0xB0,                        // ORA #'0'
             0x99, 0x01, 0x02,                  // STA $0201,Y
             0x88, 0x88, 0x88,                  // DEY ×3
             0x8C, pos, 0x04 })                 // STY pos
     .branch(0xD0, "byte")                      // BNE byte  — Y ≥ 3 here
     .label("last")
     .emit({ 0xAD, tmp, 0x04,                   // LDA tmp
             0x29, 0x0F,                        // AND #$0F  — weekday 0..6
             0x09, 0xB0,                        // ORA #'0'
             0x8D, 0x04, 0x02,                  // STA $0204
             0xA9, 0xB0,                        // LDA #'0'
             0x8D, 0x03, 0x02,                  // STA $0203
             0xAD, tmp, 0x04,                   // LDA tmp
             0x4A, 0x4A, 0x4A, 0x4A,            // LSR ×4    — month 1..12
             0xA2, 0xB0,                        // LDX #'0'
             0xC9, 0x0A })                      // CMP #10
     .branch(0x90, "units")                     // BCC units
     .emit({ 0xE9, 0x0A,                        // SBC #10   — carry is set
             0xA2, 0xB1 })                      // LDX #'1'
     .label("units")
     .emit({ 0x09, 0xB0,                        // ORA #'0'
             0x8D, 0x01, 0x02,                  // STA $0201
             0x8E, 0x00, 0x02,                  // STX $0200
             0xA9, 0x8D,                        // LDA #CR
             0x8D, 0x11, 0x02,                  // STA $0211
             // REGISTER_HOLD only latches on an STB edge (see writeControl):
             // without the pulse the chip stayed in SHIFT, DATA_OUT kept the
             // shift register's bit instead of the 1 Hz wave, and a Time
             // Set's hold was never released (bug hunt 2026-11-17).
             0xA9, kBitStb,                     // LDA #REGISTER_HOLD|STB
             0x8D, dev, 0xC0,                   // STA $C0n0 — STB high
             0xA9, 0x00,                        // LDA #REGISTER_HOLD
             0x8D, dev, 0xC0,                   // STA $C0n0 — latched; IRQs off too
             // [B] ch. IV, [C] U9 v1.3: X excludes CR, A holds CR.
             0x68, 0xA8,                        // PLA TAY
             0xA2, 0x11,                        // LDX #17
             0xA9, 0x8D,                        // LDA #CR
             0x60 });                           // RTS

    // [C] U9 v1.3 accepts either ASCII convention and preserves A/X/Y.
    // Only a rate selector pulses STB. A format selection such as '#'
    // leaves the interrupt enable alone until the actual read.
    a.region("rate", 0xC0, 0xF8)
     .label("write")
     .emit({ 0x48, 0x29, 0x7F,                  // PHA / AND #$7F
             0xC9, ',' }).branch(0xF0, "rate64")
     .emit({ 0xC9, '.' }).branch(0xF0, "rate256")
     .emit({ 0xC9, '/' }).branch(0xD0, "done")
     .emit({ 0xA9, kModeTp2048Hz << 3 }).branch(0xD0, "pulse")
     .label("rate64")
     .emit({ 0xA9, kModeTp64Hz << 3 }).branch(0xD0, "pulse")
     .label("rate256")
     .emit({ 0xA9, kModeTp256Hz << 3 })
     .label("pulse")
     .emit({ 0x8D, dev, 0xC0,                   // STA $C0n0 — STB low
             0x09, kBitStb,                     // ORA #STB
             0x8D, dev, 0xC0,                   // latch the TP mode
             0x49, kBitStb,                     // EOR #STB
             0x8D, dev, 0xC0 })
     .label("done")
     .emit({ 0x68, 0x60 });                     // PLA RTS
    romLayoutError_ = !a.finish();
}

void ClockCard::tryLoadDump()
{
    // Probe order: prefer the explicit Rev 1.3 dump from
    // markadev/AppleII-RevEng/Thunderware-Thunderclock-Plus/
    // Thunderware_REV_1.3_ROM_U9.bin; accept a few common aliases so users
    // who renamed by chip number or revision still drop the file in roms/.
    static const char* kCandidates[] = {
        "roms/thunderclock_u9_v1.3.bin",
        "roms/thunderclock_u9.bin",
        "roms/thunderclock.rom",
        "roms/Thunderware_REV_1.3_ROM_U9.bin",
    };
    std::string resolved;
    for (const char* c : kCandidates) {
        std::string r = pom2::findResource(c);
        if (!r.empty()) { resolved = std::move(r); break; }
    }
    if (resolved.empty()) return;

    std::ifstream f(pom2::fsPath(resolved), std::ios::binary);
    if (!f) return;
    std::vector<uint8_t> bytes(0x801);
    f.read(reinterpret_cast<char*>(bytes.data()),
           static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<size_t>(f.gcount()));

    // Accept 256 B (slot ROM only) or 2 KB (slot ROM + $C800 expansion).
    // Anything else is almost certainly the wrong file — reject so a
    // mis-named dump can't silently break ProDOS detection.
    if (bytes.size() != 256 && bytes.size() != 0x800) {
        pom2::log().warn("Clock",
            "ThunderClock ROM " + resolved + " has unexpected size " +
            std::to_string(bytes.size()) +
            " B (expected 256 or 2048) — using synthetic ROM");
        return;
    }

    // Sanity-check the ProDOS detection signature at offsets 0/2/4/6.
    // Without these the card is invisible to ProDOS regardless of source,
    // so a dump that lacks them is a poor substitute for the synth ROM.
    if (bytes[0] != 0x08 || bytes[2] != 0x28 ||
        bytes[4] != 0x58 || bytes[6] != 0x70) {
        pom2::log().warn("Clock",
            "ThunderClock ROM " + resolved +
            " missing $08/$28/$58/$70 ProDOS signature — using synthetic ROM");
        return;
    }

    std::copy_n(bytes.begin(), 256, rom.begin());
    if (bytes.size() == 0x800) {
        // [D] MAME a2thunderclock.cpp:181-194 @ mame0289 — the same 2 KB chip is decoded into BOTH
        // the slot ROM window ($CnXX = first 256 B of the chip) AND the
        // shared expansion-ROM window ($C800-$CFFF = the entire 2 KB).
        // Mirroring the full chip into expansionRom_ keeps the firmware's
        // own JMP $C8nn continuations working — they expect to find their
        // own slot-ROM bytes at $C800-$C8FF.
        std::copy(bytes.begin(), bytes.end(), expansionRom_.begin());
        expansionRomLoaded_ = true;
    }
    romFromDump_ = true;
    romSource_   = resolved;
    pom2::log().debug("Clock", "Loaded ThunderClock+ ROM dump: " + resolved);
}

uint8_t ClockCard::expansionRomRead(uint16_t offset)
{
    uint8_t v = 0xFF;
    return peekExpansionRom(offset, v) ? v : openBus();
}

bool ClockCard::peekExpansionRom(uint16_t offset, uint8_t& out) const
{
    out = (expansionRomLoaded_ && offset < expansionRom_.size())
        ? expansionRom_[offset] : 0xFF;
    // Past the 1 KB the card decodes, no answer; `out` still holds the dump's
    // byte, which a session's identity records (SessionSnapshot.cpp).
    return !expansionRomLoaded_ || offset < 0x400;
}

// ── Snapshot / rewind ─────────────────────────────────────────────────────

namespace {
constexpr uint8_t kClkSnapMagic[4] = { 'C', 'L', 'K', '1' };
constexpr size_t  kClkSnapBytes    = 4 + 6 + 2 + 1 + 8 + 4 + 4 + 4 + 1 + 2;
}

void ClockCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    auto put32 = [&](int32_t v) {
        for (int i = 0; i < 4; ++i)
            out.push_back(static_cast<uint8_t>(static_cast<uint32_t>(v) >> (8 * i)));
    };
    // 'CLK2' once a guest has set the clock: the times are UTC fields.
    out.insert(out.end(), kClkSnapMagic, kClkSnapMagic + 3);
    out.push_back((userOffsetActive || counterHeld_) && !zoned_ ? '2' : '1');
    out.insert(out.end(), shiftReg.begin(), shiftReg.end());
    out.push_back(prevWrite);
    out.push_back(lastMode);
    out.push_back(userOffsetActive ? 1 : 0);
    const uint64_t off = static_cast<uint64_t>(userOffsetSeconds);
    for (int i = 0; i < 8; ++i)
        out.push_back(static_cast<uint8_t>(off >> (8 * i)));
    put32(tpRateHz_);
    put32(tpHalfPeriodQ8_);
    put32(tpAccumQ8_);
    out.push_back(tpLevel_ ? 1 : 0);
    out.push_back(irqEnabled_ ? 1 : 0);
    // 1 = pending. Else 0 is the usual state, held clear while interrupts are
    // off (as RESET leaves it) and armed while they are on, and 2 the other
    // one: a value of the byte that was there, so no length changes, a cut
    // record stays refused, and 1.3.3 reads the records that need no 2.
    out.push_back(irqPending_ ? 1 : irqHeldClear_ == irqEnabled_ ? 2 : 0);
    // Optional tail (after the fixed 'CLK1' record, so an older reader that
    // checks only `len >= kClkSnapBytes` still loads the head): a Time Set
    // whose counter hold has not been released yet.
    out.push_back(counterHeld_ ? 1 : 0);
    const uint64_t held = static_cast<uint64_t>(heldTime_);
    for (int i = 0; i < 8; ++i)
        out.push_back(static_cast<uint8_t>(held >> (8 * i)));
    // Second optional tail (2026-11-07): DATA_OUT's free-running pulse — its
    // level at mode entry and the cycles since. Without it a rewind or a
    // session restarted the 1 Hz / 0.5 Hz square wave at the restore, and a
    // guest polling DATA_OUT in REGISTER_HOLD saw another timeline than the
    // one recorded (bug hunt 2026-11-01 round 4).
    out.push_back(dataOutStart_ ? 1 : 0);
    for (int i = 0; i < 8; ++i)
        out.push_back(static_cast<uint8_t>(dataOutCycles_ >> (8 * i)));
    // Third optional tail (2026-11-30), only while it is not zero — under an
    // accelerator: the fraction of a timebase cycle not yet counted (an IEEE
    // double, 0 <= x < 1). Every record of a stock machine keeps its length.
    if (standardCarry_ != 0.0) {
        uint64_t bits = 0;
        std::memcpy(&bits, &standardCarry_, sizeof bits);
        for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>(bits >> (8 * i)));
    }
}

void ClockCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (data == nullptr || len < kClkSnapBytes ||
        std::memcmp(data, kClkSnapMagic, 3) != 0 || (data[3] != '1' && data[3] != '2'))
        return;   // foreign blob — a different card sat in this slot
    // Four formats, by exact length: 36, 45 (+hold tail), 54 (+DATA_OUT
    // phase), 62 (+the timebase carry); a length between 54 and 62, or past
    // 62, is a 54 or a 62 with junk behind. A length between 36 and 54 that
    // is not 45 is a torn blob, refused whole — read as the shorter format
    // it mixed its head with the live tail (card_snapshot_contract P3).
    if (len != kClkSnapBytes && len != kClkSnapBytes + 9 && len < kClkSnapBytes + 18)
        return;
    size_t p = 4;
    auto get32 = [&]() -> int32_t {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(data[p++]) << (8 * i);
        return static_cast<int32_t>(v);
    };
    std::memcpy(shiftReg.data(), data + p, shiftReg.size()); p += shiftReg.size();
    prevWrite        = data[p++];
    lastMode         = data[p++];
    userOffsetActive = data[p++] != 0;
    uint64_t off = 0;
    for (int i = 0; i < 8; ++i) off |= static_cast<uint64_t>(data[p++]) << (8 * i);
    userOffsetSeconds   = static_cast<std::time_t>(off);
    // Untrusted too: `effectiveTime` adds the offset to the host's time and
    // `releaseHeldCounter` subtracts it, both signed — a crafted value
    // overflowed them (undefined behaviour). A set clock is never more than
    // a few decades off (`chipFieldsToTime` searches ±28 years); the bound
    // is the No-Slot Clock's, ±400 years (bug hunt 2026-12-17).
    constexpr int64_t kMaxOffset = 400LL * 366 * 24 * 60 * 60;
    const auto offBeyond = [](int64_t v, int64_t lim) { return v > lim || v < -lim; };
    if (offBeyond(static_cast<int64_t>(userOffsetSeconds), kMaxOffset)) {
        userOffsetSeconds = 0;
        userOffsetActive  = false;
    }
    // A 'CLK1' record of a set clock counts in the host's zone, and goes on so
    // until the next Time Set: the session is written back as it was read.
    zoned_ = data[3] == '1';
    tpRateHz_       = get32();
    tpHalfPeriodQ8_ = get32();
    tpAccumQ8_      = get32();
    // Untrusted blob: advanceCycles loops `while (accum >= half)`, so a
    // crafted accum near INT_MAX with half == 1 would spin ~2^31 times.
    // Clamp both to the sane range this card can actually produce.
    // 2048, not 4096: the parallel C field cannot select MODE_TP_4096HZ (see
    // the mode-code note at the top of this file), so the fastest rate this
    // card can produce is 2048 Hz.
    if (tpRateHz_ < 0 || tpRateHz_ > 2048) tpRateHz_ = 0;
    // `testMode_` is not a blob field (the 'CLK1' record is fixed-size and
    // predates it). Derive it from the mode the blob DOES carry: a snapshot
    // taken while the chip sat in MODE_TEST comes back in test mode. The one
    // case this loses is TEST followed by a SHIFT/TIME_SET/TIME_READ latch,
    // which leaves the flag up on real silicon ([D] MAME :209-218 @ mame0289 only clears
    // it for REGISTER_HOLD and the TP modes) — unreachable from the shipped
    // ThunderClock+ firmware, which never writes code 7 at all.
    testMode_ = (lastMode == kModeTest);
    if (tpHalfPeriodQ8_ < 0) tpHalfPeriodQ8_ = 0;
    // The half-period is DERIVED (rate + the timebase clock), not
    // independent state — `setCpuClock` re-derives it for exactly this
    // reason. Taking the blob's value verbatim imported the period of the
    // machine the snapshot came from: a snapshot saved on an NTSC profile
    // and loaded on a PAL one (or a rewind frame recorded before a profile
    // switch) left the ThunderClock ticking ~0.7 % off for the session, and
    // a corrupt blob could pair a live 2048 Hz rate with a 1-cycle period.
    // Same derivation as setTpRate/setCpuClock.
    tpHalfPeriodQ8_ = tpHalfPeriodQ8For(tpRateHz_);
    if (tpAccumQ8_ < 0 ||
        (tpHalfPeriodQ8_ > 0 && tpAccumQ8_ > tpHalfPeriodQ8_))
        tpAccumQ8_ = 0;
    tpLevel_            = data[p++] != 0;
    irqEnabled_         = data[p++] != 0;
    // 0 or 1 in a 1.3.3 record: with interrupts on it comes back armed, as it
    // ran; with them off, STA $C080,Y arms the card when it enables them.
    irqPending_         = data[p] == 1;
    irqHeldClear_       = !irqPending_ && (data[p] == 2) == irqEnabled_;
    ++p;
    counterHeld_ = false;
    heldTime_    = 0;
    if (len >= kClkSnapBytes + 9) {           // optional hold tail
        counterHeld_ = data[p++] != 0;
        uint64_t held = 0;
        for (int i = 0; i < 8; ++i) held |= static_cast<uint64_t>(data[p++]) << (8 * i);
        heldTime_ = static_cast<std::time_t>(held);
        // An absolute time: bounded as the offset above, around the epoch
        // with room for any host clock of the next centuries.
        if (offBeyond(static_cast<int64_t>(heldTime_), 2 * kMaxOffset)) {
            heldTime_    = 0;
            counterHeld_ = false;
        }
    }
    dataOutStart_  = false;
    dataOutCycles_ = 0;
    if (len >= kClkSnapBytes + 18) {          // optional DATA_OUT phase tail
        dataOutStart_ = data[p++] != 0;
        uint64_t cyc = 0;
        for (int i = 0; i < 8; ++i) cyc |= static_cast<uint64_t>(data[p++]) << (8 * i);
        dataOutCycles_ = cyc;
    }
    standardCarry_ = 0.0;
    if (len >= kClkSnapBytes + 26) {          // optional timebase carry tail
        uint64_t bits = 0;
        for (int i = 0; i < 8; ++i) bits |= static_cast<uint64_t>(data[p++]) << (8 * i);
        double carry = 0.0;
        std::memcpy(&carry, &bits, sizeof carry);
        // Out of range (a NaN too) is not a carry this card makes: none, and
        // a session's canonical round trip then refuses the record.
        if (carry > 0.0 && carry < 1.0) standardCarry_ = carry;
    }
    // Re-drive the slot IRQ line from the restored request flip-flop, which
    // outlives the enable: assertIrq() owns the wire-OR in SlotPeripheral.
    assertIrq(irqPending_);
}

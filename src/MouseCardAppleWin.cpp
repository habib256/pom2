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

// MouseCardAppleWin — see header. Port of AppleWin's
// `source/MouseInterface.cpp` (CMouseInterface) @ d3c98bae [D]. The
// constants, command dispatch and the Port B handshake follow it line for
// line; the interrupt timing, the clamp window, HOMEMOUSE, CLEARMOUSE, $F0 and TIMEDATA
// follow the card's own MCU ROM instead (each marked where it departs).

#include "MouseCardAppleWin.h"
#include "ByteIO.h"
#include "Logger.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

namespace {

// [D] AppleWin MouseInterface.cpp:62-81 @ d3c98bae — command opcodes (high nibble of first
// byte written to the MCU command port).
constexpr uint8_t MOUSE_SET   = 0x00;
constexpr uint8_t MOUSE_READ  = 0x10;
constexpr uint8_t MOUSE_SERV  = 0x20;
constexpr uint8_t MOUSE_CLEAR = 0x30;
constexpr uint8_t MOUSE_POS   = 0x40;
constexpr uint8_t MOUSE_INIT  = 0x50;
constexpr uint8_t MOUSE_CLAMP = 0x60;
constexpr uint8_t MOUSE_HOME  = 0x70;
constexpr uint8_t MOUSE_TIME  = 0x90;

constexpr uint8_t BIT4 = 0x10;
constexpr uint8_t BIT5 = 0x20;
constexpr uint8_t BIT6 = 0x40;
constexpr uint8_t BIT7 = 0x80;

// Status bits returned to the firmware in MOUSE_READ / MOUSE_SERV. [B] Apple IIc Technical
// Reference, 2nd ed., p. 262, Table 9-5 (page image): bits 7, 6, 5, 3, 2, 1; bits 4 and 0 reserved.
// [D] AppleWin: those two are the second button.
constexpr uint8_t STAT_PREV_BUTTON1             = 1 << 0;
constexpr uint8_t STAT_INT_MOVEMENT             = 1 << 1;
constexpr uint8_t STAT_INT_BUTTON               = 1 << 2;
constexpr uint8_t STAT_INT_VBL                  = 1 << 3;
constexpr uint8_t STAT_CURR_BUTTON1             = 1 << 4;
constexpr uint8_t STAT_MOVEMENT_SINCE_READMOUSE = 1 << 5;
constexpr uint8_t STAT_PREV_BUTTON0             = 1 << 6;
constexpr uint8_t STAT_CURR_BUTTON0             = 1 << 7;
constexpr uint8_t STAT_INT_ALL =
    STAT_INT_VBL | STAT_INT_BUTTON | STAT_INT_MOVEMENT;

// MODE bits (MOUSE_SET argument, latched into byMode).
constexpr uint8_t MODE_MOUSE_ON     = 1 << 0;
constexpr uint8_t MODE_INT_VBL      = 1 << 3;

// VBL period now lives in the member `vblCycles_` (default 17030 =
// 262 × 65 NTSC; PAL profiles plumb 20280 = 312 × 65 through setVblCycles
// at plug time) — a hard-wired NTSC constant desynced MODE_INT_VBL from the
// 50 Hz frame on the PAL profiles. Its PHASE is the beam's: see serviceVbl.
constexpr uint64_t kCyclesPerScanline = 65;
constexpr uint64_t kVisibleScanlines  = 192;
/// Between 17030 (NTSC, 262×65) and 20280 (PAL, 312×65).
constexpr int      kPalBeamThreshold  = 18000;

}  // namespace

MouseCardAppleWin::MouseCardAppleWin(int slot)
    : slot_(slot)
{
    pia.setPortAWriteCallback([this](uint8_t v) { onPiaPortAOut(v); });
    pia.setPortBWriteCallback([this](uint8_t v) { onPiaPortBOut(v); });

    // AppleWin Reset(): m_by6821B = 0x40 → BIT6 (read-strobe ack) set.
    pia.setPortAInput(0);
    pia.setPortBInput(by6821B);
    pia.setCB1(true);
}

bool MouseCardAppleWin::loadRom(const std::string& slotRomPath)
{
    std::ifstream f(pom2::fsPath(slotRomPath), std::ios::binary);
    if (!f) {
        pom2::log().warn("MouseAW", "Cannot open slot ROM: " + slotRomPath);
        return false;
    }
    f.seekg(0, std::ios::end);
    const auto size = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    if (size != 0x800) {
        pom2::log().warn("MouseAW",
            "Slot ROM size mismatch (" + std::to_string(size) +
            " bytes, expected 2048): " + slotRomPath);
        return false;
    }
    std::array<uint8_t, 0x800> bytes{};
    f.read(reinterpret_cast<char*>(bytes.data()), 0x800);
    if (!f) {
        pom2::log().warn("MouseAW", "Short read on slot ROM: " + slotRomPath);
        return false;
    }
    (void)installRom(bytes.data(), bytes.size());
    pom2::log().debug("MouseAW",
        "Loaded slot ROM " + slotRomPath + " (2048 bytes)");
    return true;
}

bool MouseCardAppleWin::installRom(const uint8_t* data, std::size_t len)
{
    if (!data || len != slotRom.size()) return false;
    std::memcpy(slotRom.data(), data, len);
    slotRomLoaded = true;
    // Identify the 341-0270-C calibration loop before adapting any bytes.
    constexpr uint8_t calibration[] = {
        0xAD, 0x19, 0xC0, 0x30, 0xFB,
        0xAD, 0x19, 0xC0, 0x10, 0xFB,
        0xAD, 0x19, 0xC0, 0x30, 0xFB, 0xA9, 0x7F,
    };
    hasVblCalibration_ = std::memcmp(slotRom.data() + 0x226, calibration,
                                     sizeof(calibration)) == 0;
    return true;
}

// setHostMouse is header-inline — see MouseCardAppleWin.h (the AI control
// server drives it without linking this TU).

MouseCardAppleWin::DebugSnapshot MouseCardAppleWin::debugSnapshot() const
{
    DebugSnapshot s{};
    s.iX        = iX;        s.iY        = iY;
    s.nX        = nX;        s.nY        = nY;
    s.iMinX     = iMinX;     s.iMaxX     = iMaxX;
    s.iMinY     = iMinY;     s.iMaxY     = iMaxY;
    s.bBtn0     = bButtons[0];
    s.bBtn1     = bButtons[1];
    s.bPrevBtn0 = bBtn0;
    s.bPrevBtn1 = bBtn1;
    s.byMode    = byMode;
    s.byState   = byState;
    s.by6821A   = by6821A;
    s.by6821B   = by6821B;
    s.buffPos   = nBuffPos;
    s.dataLen   = nDataLen;
    s.lastCmd   = byBuff[0];
    // Drained = nothing pending between the shadow and the position. Before
    // the first tick primes the trackers there is nothing to drain either.
    s.hostDrained = !hostPrimed ||
                    hostGen.load(std::memory_order_relaxed) == lastHostGen_;
    return s;
}

// ─── SlotPeripheral ───────────────────────────────────────────────────────

uint8_t MouseCardAppleWin::deviceSelectRead(uint8_t low4)
{
    return pia.read(static_cast<uint8_t>(low4 & 0x03));
}

void MouseCardAppleWin::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    pia.write(static_cast<uint8_t>(low4 & 0x03), v);
}

// Pure: the PIA's bank bits select the page, nothing is clocked or latched,
// so the debugger's peek and the CPU's fetch share it.
uint8_t MouseCardAppleWin::romByte(uint8_t low8) const
{
    // [D] AppleWin :239 @ d3c98bae: bank = (m_by6821B << 7) & 0x0700. POM2 reads
    // the bank on demand instead of memcpy'ing into peripheral ROM.
    const uint16_t bank = static_cast<uint16_t>((by6821B << 7) & 0x0700);
    // The //c's forced-INTCXROM punch runs this IIe EPROM in place of
    // its IOU mouse firmware. [C] INITMOUSE's bank-2 $Cn26-$Cn34 loop polls
    // VBLBAR, but //c $C019 is a latched VBLINT ([D] MAME
    // apple2e.cpp:2256 @ mame0289). It hangs at $Cn2B with interrupts disabled:
    // 816Paint and DeskTop never finish mouse initialisation.
    // Skip only that calibration wait with JMP $Cn35. The MCU is HLE'd
    // and its frame period comes from setVblCycles, so no beam measurement
    // is needed. Keep the remaining INIT command, the original ROM bytes,
    // and the real //c VBLINT semantics intact. This is a firmware adapter
    // for the existing //c HLE substitute, not a physical mouse-card quirk.
    if (iicHost_ && hasVblCalibration_ && bank == 0x200) {
        if (low8 == 0x26) return 0x4C;
        if (low8 == 0x27) return 0x35;
        if (low8 == 0x28) return static_cast<uint8_t>(0xC0 + slot_);
    }
    return slotRom[static_cast<size_t>(low8) | bank];
}

void MouseCardAppleWin::advanceCycles(int cycles)
{
    if (!isReady() || cycles <= 0) return;

    // Drain any host motion / button accumulated since the last tick. This
    // lets the firmware see input as soon as it polls, without waiting for
    // the next VBL boundary.
    //
    // advanceCycles runs once per INSTRUCTION on the CPU thread and this card
    // is the //e default in slot 4, so the drain has to be free when nothing
    // moved: gate it on a generation counter the UI thread bumps inside
    // setHostMouse. One relaxed load per instruction instead of three loads
    // plus the wrap-corrected delta arithmetic, with identical semantics —
    // a change is still visible to the very next instruction, and the
    // `!hostPrimed` term keeps the first tick priming the delta trackers
    // exactly where it did before (from the shadow as it stands, not from
    // the first move).
    const uint32_t gen = hostGen.load(std::memory_order_relaxed);
    if (gen != lastHostGen_ || !hostPrimed) {
        lastHostGen_ = gen;
        pollHostInput();
    }

    // MODE_INT_VBL on the beam's VBL edge. One load + two compares per
    // instruction; the division lives in serviceVbl, reached once a frame.
    // The second test catches the counter moving BACKWARDS (snapshot
    // restore, rewind, setCycleCounter) and the kVblUnphased sentinel.
    if (ownsClock_) ownClock_ += static_cast<uint64_t>(cycles);
    const uint64_t now = *clock_;
    // An edge on the beam can lie a stretched frame away under an
    // accelerator (serviceVbl); farther than that, the clock went back.
    if (now >= nextVblCycle_ || nextVblCycle_ - now > vblPeriod() * vblStretch_)
        serviceVbl(now);
}

uint64_t MouseCardAppleWin::vblPeriod() const
{
    // The MCU interrupts at 60 Hz unless TIMEDATA asked for 50 ([B] TN Mouse #2:
    // "If you fail to call TimeData, InitMouse will use a default interrupt
    // rate of 60 Hz", on a European Apple too). A rate that matches the
    // video standard rides the beam; any other runs off the card's own
    // timer, in real time: cycles = the live clock / Hz (setCpuClock).
    if (vblOnBeam()) return static_cast<uint64_t>(vblCycles_);
    const bool fifty    = vblRate_ == 1;
    const auto c = static_cast<uint64_t>(cpuHz_ / (fifty ? 50.0 : 60.0) + 0.5);
    return c > 0 ? c : 1;
}

bool MouseCardAppleWin::vblOnBeam() const
{
    const bool fifty   = vblRate_ == 1;
    const bool palBeam = vblCycles_ > kPalBeamThreshold;
    return fifty == palBeam;
}

void MouseCardAppleWin::setCpuClock(double hz)
{
    if (!machineClockSet_) applyMachineClock(hz);
}

void MouseCardAppleWin::setMachineCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    machineClockSet_ = true;
    applyMachineClock(hz);
}

void MouseCardAppleWin::applyMachineClock(double hz)
{
    if (!(hz > 0.0) || hz == cpuHz_) return;
    const double old = cpuHz_;
    cpuHz_ = hz;
    restretch();
    if (nextVblCycle_ == kVblUnphased || old <= 0) return;
    if (vblOnBeam()) {
        // The speed changed under the pending edge: same beam position,
        // a different number of CPU cycles away (Memory re-anchored first).
        const uint64_t now = *clock_;
        if (!ownsClock_ && nextVblCycle_ > now)
            if (const uint64_t e = busNextVblCycle(now)) nextVblCycle_ = e;
        return;
    }
    // Own timer: what is left of the current period, in real time, is the
    // same; only its length in CPU cycles changes.
    const uint64_t now = *clock_;
    if (nextVblCycle_ <= now) return;
    const double left = static_cast<double>(nextVblCycle_ - now) * hz / old;
    nextVblCycle_ = now + std::max<uint64_t>(1, static_cast<uint64_t>(left + 0.5));
}

void MouseCardAppleWin::serviceVbl(uint64_t now)
{
    const uint64_t frame = vblPeriod();
    if (!vblOnBeam()) {
        // The 68705's own timer: one period after the last edge, wherever
        // the beam is. A clock jump or an unphased card starts a new period.
        if (now >= nextVblCycle_ && now - nextVblCycle_ < frame) {
            onMouseEvent(/*vbl=*/true);
            nextVblCycle_ += frame;
            if (nextVblCycle_ <= now) nextVblCycle_ = now + frame;
        } else {
            nextVblCycle_ = now + frame;
        }
        return;
    }
    // Fire only on an ordinary crossing. A counter that jumped more than a
    // frame past the edge (a restore moving the clock forward) or is still
    // unphased just re-phases: no spurious VBL out of a clock jump.
    if (now >= nextVblCycle_ && now - nextVblCycle_ < frame)
        onMouseEvent(/*vbl=*/true);
    // Next edge strictly after `now`, on the same grid Memory's VBL uses
    // (`advanceCyclesVideo`: frame base = counter - counter % frameCycles,
    // VBL begins at scanline 192).
    // Asked of Memory when the card rides its counter: the beam runs on
    // the crystal, so under an accelerator the edge is further away in CPU
    // cycles than `frame` (Memory::nextVblCpuCycle).
    if (!ownsClock_) {
        if (const uint64_t e = busNextVblCycle(now)) { nextVblCycle_ = e; return; }
    }
    const uint64_t edgeOffset = (frame > kVisibleScanlines * kCyclesPerScanline)
                                    ? kVisibleScanlines * kCyclesPerScanline : 0;
    uint64_t edge = now - (now % frame) + edgeOffset;
    if (edge <= now) edge += frame;
    nextVblCycle_ = edge;
}

void MouseCardAppleWin::bindBeamClock()
{
    const uint64_t* bus = busCycleCounter();
    clock_     = bus ? bus : &ownClock_;
    ownsClock_ = (bus == nullptr);
    nextVblCycle_ = kVblUnphased;
}

void MouseCardAppleWin::onPlug()
{
    bindBeamClock();
}

void MouseCardAppleWin::onUnplug()
{
    // Still attached here (SlotBus detaches after onUnplug), so drop the
    // pointer into the old bus's Memory by hand.
    clock_     = &ownClock_;
    ownsClock_ = true;
    nextVblCycle_ = kVblUnphased;
}

void MouseCardAppleWin::onReset()
{
    // AppleWin Reset() — verbatim defaults.
    by6821A = 0;
    by6821B = 0x40;
    pia.reset();
    pia.setCB1(true);
    pia.setPortBInput(by6821B);

    byMode = 0;
    nX = nY = 0;
    iX = iY = 0;
    vblRate_ = timeDataPending_ = -1;   // the MCU restarts on its default rate
    iMinX = 0; iMaxX = 1023;
    iMinY = 0; iMaxY = 1023;
    bButtons[0] = bButtons[1] = false;

    clearState();
    for (auto& b : byBuff) b = 0;

    lastHostX = lastHostY = 0;
    lastHostButton = false;
    hostPrimed = false;
    // The VBL edge is the beam's, not a count from here: just re-phase.
    bindBeamClock();

    assertIrq(false);
}

// ─── PIA → MouseCard bridge (verbatim from AppleWin On6821_A/B) ───────────

void MouseCardAppleWin::onPiaPortAOut(uint8_t v)
{
    // [D] AppleWin On6821_A (:272-275 @ d3c98bae): just stash. The byte is consumed by
    // OnCommand / OnWrite when the firmware drops BIT5 of Port B (write-strobe).
    by6821A = v;
}

void MouseCardAppleWin::onPiaPortBOut(uint8_t v)
{
    // [D] AppleWin On6821_B (:277-325 @ d3c98bae): handshake on BIT5 (write-strobe) and
    // BIT4 (read-strobe); only react when at least one bit in 0x3E
    // changed (the firmware-driven nibble).
    const uint8_t byDiff = (by6821B ^ v) & 0x3E;
    if (!byDiff) return;

    by6821B = static_cast<uint8_t>((by6821B & ~0x3E) | (v & 0x3E));

    if (byDiff & BIT5) {
        if (v & BIT5) {
            // 0→1 on BIT5 — just signal write-ack. Pair with the 1→0
            // edge below that actually consumes the byte.
            by6821B |= BIT7;
        } else {
            // 1→0 — consume Port A as the next command/data byte.
            byBuff[nBuffPos++] = by6821A;
            if (nBuffPos == 1) onCommand();
            if (nBuffPos == nDataLen || nBuffPos > 7) {
                onWrite();
                nBuffPos = 0;
            }
            by6821B &= ~BIT7;
            pia.setPortBInput(by6821B);
        }
    }
    if (byDiff & BIT4) {
        if (v & BIT4) {
            by6821B &= ~BIT6;
        } else {
            // Read-strobe: deliver the next buffered reply byte to Port A.
            if (nBuffPos) ++nBuffPos;
            if (nBuffPos == nDataLen || nBuffPos > 7) {
                nBuffPos = 0;
            } else {
                pia.setPortAInput(byBuff[nBuffPos]);
            }
            by6821B |= BIT6;
        }
    }
    pia.setPortBInput(by6821B);
}

// ─── HLE'd MCU command dispatch (AppleWin OnCommand / OnWrite) ────────────

void MouseCardAppleWin::onCommand()
{
    switch (byBuff[0] & 0xF0) {
    case MOUSE_SET:
        nDataLen = 1;
        byMode = static_cast<uint8_t>(byBuff[0] & 0x0F);
        break;
    case MOUSE_READ:
        nDataLen = 6;
        // $473-$4CD reads $5A and leaves $5C for SERVEMOUSE.
        byState &= STAT_MOVEMENT_SINCE_READMOUSE | STAT_INT_ALL;
        nX = iX;
        nY = iY;
        if (bBtn0) byState |= STAT_PREV_BUTTON0;
        if (bBtn1) byState |= STAT_PREV_BUTTON1;
        bBtn0 = bButtons[0];
        bBtn1 = bButtons[1];
        if (bBtn0) byState |= STAT_CURR_BUTTON0;
        if (bBtn1) byState |= STAT_CURR_BUTTON1;
        byBuff[1] = static_cast<uint8_t>(nX & 0xFF);
        byBuff[2] = static_cast<uint8_t>((nX >> 8) & 0xFF);
        byBuff[3] = static_cast<uint8_t>(nY & 0xFF);
        byBuff[4] = static_cast<uint8_t>((nY >> 8) & 0xFF);
        byBuff[5] = static_cast<uint8_t>(byState & ~STAT_INT_ALL);
        byState &= ~STAT_MOVEMENT_SINCE_READMOUSE;
        break;
    case MOUSE_SERV:
        nDataLen = 2;
        byBuff[1] = byState & STAT_INT_ALL;
        assertIrq(false);     // AppleWin: CpuIrqDeassert(IS_MOUSE)
        // [C] 341-0269 $4DC: SERVEMOUSE releases the IRQ, sends the
        // interrupt bits, then CLEARS them — a second SERVEMOUSE with no
        // new event answers $00 / C = 1. (AppleWin keeps them until READ.)
        byState &= static_cast<uint8_t>(~STAT_INT_ALL);
        break;
    case MOUSE_CLEAR:
        // [C] 341-0269 $51B-$52B: CLEARMOUSE zeroes the position ($40-$43),
        // the button history READ reports ($46) and the "moved since READ"
        // flag ($5A) only — not the interrupt bits ($5C), not the pending
        // motion ($5B), not the IRQ line (port B bit 6). [B] AppleMouse II User's Manual p. 47 (page image): "The
        // button and interrupt status byte remains unchanged." [D] AppleWin
        // @ d3c98bae clears the state and drops the line; POM2 did until
        // 2026-12-23, and a pending interrupt was lost to SERVEMOUSE.
        nX = nY = 0;
        bBtn0 = bBtn1 = false;
        setPositionAbs(0, 0);
        nDataLen = 1;
        break;
    case MOUSE_POS:
        nDataLen = 5;
        break;
    case MOUSE_INIT:
        nDataLen = 3;
        byBuff[1] = 0xFF;
        // TIMEDATA's rate takes effect here, and an INIT without a fresh
        // TIMEDATA reverts to the default (TN Mouse #2).
        vblRate_ = timeDataPending_;
        timeDataPending_ = -1;
        nextVblCycle_ = kVblUnphased;
        break;
    case MOUSE_CLAMP:
        nDataLen = 5;
        break;
    case MOUSE_HOME:
        nDataLen = 1;
        // A deviation from AppleWin (CLEARMOUSE above, the clamp window and
        // the interrupt timing below are three more). AppleWin
        // has `case MOUSE_HOME: m_nDataLen = 1; SetPositionAbs( 0, 0 );`,
        // but Apple's own spec for the firmware entry this command backs
        // (HOMEMOUSE, its entry offset at $Cn18 — [B] AppleMouse II User's
        // Manual p. 48, page image; [C] the MCU ROM 341-0269 $590) is "sets the
        // mouse position registers on the peripheral card to their lower
        // boundaries (equivalent to the upper-left corner of a screen image
        // of the clamping window)", i.e. (MinX, MinY). The two agree
        // only while the clamp window is still the power-on 0..1023: a
        // program that clamps to, say, X 100..500 and then homes expects the
        // cursor at 100, and got 0 — outside its own window, where the next
        // relative move would snap it back with a visible jump.
        setPositionAbs(iMinX, iMinY);
        break;
    case MOUSE_TIME:
        switch (byBuff[0] & 0x0C) {
        case 0x00:
            nDataLen = 1;
            // TIMEDATA: the firmware sends $90 | A, and A bit 0 picks the
            // interrupt rate — 1 = 50 Hz, 0 = 60 Hz ([B] TN Mouse #2; [C] mouse_341-0270-c $C453:
            // AND #$0F, ORA #$90).
            timeDataPending_ = static_cast<int8_t>(byBuff[0] & 0x01);
            break;
        case 0x04: nDataLen = 3; break;
        case 0x08: nDataLen = 2; break;
        case 0x0C: nDataLen = 4; break;
        }
        break;
    case 0xA0:
        nDataLen = 2;
        break;
    case 0xB0:
    case 0xC0:
        nDataLen = 1;
        break;
    case 0xF0:
        // Read the MCU's RAM: $F0, address lo, address hi, then one reply
        // byte (GETCLAMP, $Cn1A — TN Mouse #7). Seen on the wire, and the
        // replies checked against the real 68705 on the LLE card. The
        // default length of 1 made the next byte, the address, a command
        // of its own: $4E is MOUSE_POS, and GETCLAMP moved the pointer.
        // $F1 (A bit 0 set) is not documented and keeps the default.
        nDataLen = (byBuff[0] == 0xF0) ? 3 : 1;
        break;
    default:
        nDataLen = 1;
        break;
    }
    pia.setPortAInput(byBuff[1]);
}

void MouseCardAppleWin::onWrite()
{
    int nMin, nMax;
    switch (byBuff[0] & 0xF0) {
    case MOUSE_CLAMP:
        nMin = (byBuff[3] << 8) | byBuff[1];
        nMax = (byBuff[4] << 8) | byBuff[2];
        if (byBuff[0] & 1) setClampY(nMin, nMax);
        else               setClampX(nMin, nMax);
        break;
    case MOUSE_POS:
        nX = (byBuff[2] << 8) | byBuff[1];
        nY = (byBuff[4] << 8) | byBuff[3];
        setPositionAbs(nX, nY);
        break;
    case MOUSE_INIT:
        clearState();
        assertIrq(false);
        setClampX(0, 1023);
        setClampY(0, 1023);
        setPositionAbs(0, 0);
        break;
    case 0xF0: {
        if (byBuff[0] != 0xF0) break;
        // Where the 68705 keeps the clamp window, read off the LLE card
        // running the real 341-0269 program ROM: $47 MinX hi, $48 MinY hi,
        // $49 MinX lo, $4A MinY lo, $4B MaxX hi, $4C MaxY hi, $4D MaxX lo,
        // $4E MaxY lo — [B] TN Mouse #7's eight bytes, in its order. Other
        // addresses are working storage this HLE does not have: 0.
        const int addr = (byBuff[2] << 8) | byBuff[1];
        uint8_t v = 0;
        switch (addr) {
        case 0x47: v = static_cast<uint8_t>(iMinX >> 8); break;
        case 0x48: v = static_cast<uint8_t>(iMinY >> 8); break;
        case 0x49: v = static_cast<uint8_t>(iMinX);      break;
        case 0x4A: v = static_cast<uint8_t>(iMinY);      break;
        case 0x4B: v = static_cast<uint8_t>(iMaxX >> 8); break;
        case 0x4C: v = static_cast<uint8_t>(iMaxY >> 8); break;
        case 0x4D: v = static_cast<uint8_t>(iMaxX);      break;
        case 0x4E: v = static_cast<uint8_t>(iMaxY);      break;
        default: break;
        }
        // The reply is on Port A when the firmware reads it. byBuff[0]
        // too: the read strobe that follows re-presents byBuff[0] (the
        // cursor is back at 0), so the byte stays put either way round.
        byBuff[0] = v;
        pia.setPortAInput(v);
        break;
    }
    }
}

// The interrupt sources, judged at the 68705's timer tick and nowhere else.
// [C] 341-0269 $67D-$6BF, the timer ISR, is the ONLY place the card pulls
//     its IRQ: the VBL bit every tick in VBL mode; the BUTTON bit on every
//     tick while the button is DOWN (a level: none on release); the movement
//     bit when the mouse moved since the previous tick.
// [B] AppleMouse II User's Manual App. B p. 46: the interrupt comes "at the
//     end of the current monitor screen writing cycle".
// [D] AppleWin @ d3c98bae, OnMouseEvent raises it at the host event, mid-frame, and
//     its button bit is a CHANGE since the last READ; POM2 followed both
//     until 2026-12-20.
// [C] $6A4-$6BE samples $5B once, accumulates enabled causes in $5C
// and clears $5B even when the movement interrupt is masked.
// [B] Apple Mouse TN #4 (Nov 1988, Developer CD vol. 2, Sep 1989, p. 410)
// warns that SERVEMOUSE after more than one frame can clear an IRQ with
// status $00 and carry set. [C] See test_vbl_interrupt_rate for the
// 341-0269 / 341-0270-C pair. [F] Compare one isolated motion IRQ after
// one vs. three frames on a card with identified ROMs, recording carry
// and status without an intervening READMOUSE.
void MouseCardAppleWin::onMouseEvent(bool vbl)
{
    if (!vbl) return;
    uint8_t st = byMode & MODE_INT_VBL;
    if (byMode & MODE_MOUSE_ON) {
        if (motionPending_) st |= STAT_INT_MOVEMENT;
        if (bButtons[0]) st |= STAT_INT_BUTTON;
        st &= byMode;
    }
    motionPending_ = false;

    if (st & STAT_INT_ALL) {
        byState |= st;
        assertIrq(true);     // AppleWin: CpuIrqAssert(IS_MOUSE)
    }
}

void MouseCardAppleWin::clearState()
{
    nBuffPos = 0;
    nDataLen = 1;
    byState  = 0;
    motionPending_ = false;
    nX = nY = 0;
    bBtn0 = bBtn1 = false;
    setPositionAbs(0, 0);
}

// One axis moved by `d` units, as the card's 68705 does it step by step.
// [C] AppleMouse II MCU ROM 341-0269 (roms/mouse_341-0269.bin, disassembled
//     2026-12-20) $427-$467: a step toward max stops only AT max, a step
//     toward min only AT min, and the 16-bit position wraps otherwise. The
//     clamp is an EQUALITY stop, not a range: a position outside the window
//     (after CLAMPMOUSE or POSMOUSE, which store without a check: $574,
//     $52C) stays outside, comes in when moved toward the window and runs
//     away from it otherwise; min > max is a wrapped window (min..$FFFF,
//     $0000..max, a signed one such as -16..+256). The //c firmware does the
//     same ([C] bank 1 $C155-$C188).
// [D] AppleWin's SetClampX rewrites min > max to 0..(min+max) and clamps the
//     position at once ("For Blazing Paddles"); POM2 followed it until
//     2026-12-20. Not what the card does.
static int stepAxis(int pos, int d, int lo, int hi)
{
    pos &= 0xFFFF;
    if (d > 0) return (pos + std::min(d, (hi - pos) & 0xFFFF)) & 0xFFFF;
    if (d < 0) return (pos - std::min(-d, (pos - lo) & 0xFFFF)) & 0xFFFF;
    return pos;
}

// [C] 341-0269 $574: CLAMPMOUSE stores the four bytes as given. [B]
// AppleMouse II User's Manual p. 48 (page image): it "changes the numeric limits";
// the position is not mentioned, only its screen holes are destroyed.
void MouseCardAppleWin::setClampX(int lo, int hi)
{
    if (static_cast<unsigned>(lo) > 0xFFFF ||
        static_cast<unsigned>(hi) > 0xFFFF) return;
    iMinX = lo;
    iMaxX = hi;
}

void MouseCardAppleWin::setClampY(int lo, int hi)
{
    if (static_cast<unsigned>(lo) > 0xFFFF ||
        static_cast<unsigned>(hi) > 0xFFFF) return;
    iMinY = lo;
    iMaxY = hi;
}

void MouseCardAppleWin::setPositionAbs(int x, int y)
{
    iX = x;
    iY = y;
    // POS and HOME clear $5A only ($540, $5A0).
    byState &= ~STAT_MOVEMENT_SINCE_READMOUSE;
}

void MouseCardAppleWin::setPositionRel(int dx, int dy)
{
    // $41F-$426 sets both flags BEFORE testing either clamp bound.
    motionPending_ = true;
    byState |= STAT_MOVEMENT_SINCE_READMOUSE;
    iX = stepAxis(iX, dx, iMinX, iMaxX);
    iY = stepAxis(iY, dy, iMinY, iMaxY);
    // No interrupt from here: the card raises its IRQ at the 68705's timer
    // tick only (serviceVbl; onMouseEvent has the sources).
}

void MouseCardAppleWin::setButton(int idx, bool down)
{
    if (idx < 0 || idx > 1) return;
    bButtons[idx] = down;   // seen at the next tick (onMouseEvent)
}

void MouseCardAppleWin::pollHostInput()
{
    const uint8_t hx = hostX.load(std::memory_order_relaxed);
    const uint8_t hy = hostY.load(std::memory_order_relaxed);
    const bool    hb = hostButton.load(std::memory_order_relaxed);

    if (!hostPrimed) {
        lastHostX = hx;
        lastHostY = hy;
        hostPrimed = true;
        if (!resyncButton_) {
            // A restore or a reset: whatever was banked belongs to before it.
            lastHostButton = hb;
            hostAccX_.store(0, std::memory_order_relaxed);   // priming: no motion
            hostAccY_.store(0, std::memory_order_relaxed);
            return;
        }
        // Seeded (seedHostMouse: a session load, a recording's start or its
        // playback). The baseline is exact, so motion banked since is real —
        // a recording's first Mouse entry must move the guest here as it did
        // when recorded. And the button the MCU reports is the one the host
        // holds NOW (the LLE card and the //c IOU read it live anyway): a
        // capture taken mid-drag would otherwise keep the guest dragging
        // until the next click. Applied below as a change.
        resyncButton_ = false;
        lastHostButton = bButtons[0];
    }

    // The motion setHostMouse banked since the last poll — exact however
    // far the pointer went (a delta from the 8-bit counter wrapped at 128).
    const int dx = hostAccX_.exchange(0, std::memory_order_relaxed);
    const int dy = hostAccY_.exchange(0, std::memory_order_relaxed);
    lastHostX = hx;
    lastHostY = hy;

    // Mouse off (mode bit 0 clear): "the mouse position is not tracked;
    // any mouse motion is ignored", and the position "retains the last
    // values it had before the mouse was turned off until it is turned on
    // again" (TN Mouse #3). The deltas are consumed, not banked — the
    // pointer does not jump when the program turns the mouse back on.
    if ((dx || dy) && (byMode & MODE_MOUSE_ON)) setPositionRel(dx, dy);

    if (hb != lastHostButton) {
        lastHostButton = hb;
        setButton(0, hb);
    }
}

// ── Snapshot / rewind ─────────────────────────────────────────────────────
//
// The whole HLE'd MCU is plain C++ members, so this blob IS the MCU state:
// mode/status bytes, the resolved position + clamp window, button shadows,
// the command-byte cursor, the Port A/B latch shadows and the VBL pacer,
// wrapping the real MC6821's own blob. The host-input shadows
// (hostX/hostY/hostButton and their lastHost* delta trackers) are NOT
// serialized — same rule as MouseCard: that is where the user's physical
// pointer is right now, not emulated state. `hostPrimed` is forced false on
// restore so the next pollHostInput re-seeds the delta trackers from the
// live pointer with a zero delta, instead of replaying the distance the
// pointer travelled while the snapshot sat on disk as one cursor jump.

namespace {
constexpr uint8_t kMouseAwSnapMagic[4] = { 'M', 'A', 'W', '1' };
constexpr size_t  kMouseAwFixedBytes   = 4 + 2 + 8 + 8 + 2 + 16 + 16 + 4 + 8 + 1;
}

void MouseCardAppleWin::appendSnapshotState(std::vector<uint8_t>& out) const
{
    auto put32 = [&](int32_t v) {
        for (int i = 0; i < 4; ++i)
            out.push_back(static_cast<uint8_t>(static_cast<uint32_t>(v) >> (8 * i)));
    };
    out.insert(out.end(), kMouseAwSnapMagic, kMouseAwSnapMagic + 4);
    out.push_back(by6821A);
    out.push_back(by6821B);
    out.insert(out.end(), std::begin(byBuff), std::end(byBuff));
    put32(nBuffPos);
    put32(nDataLen);
    out.push_back(byState);
    out.push_back(byMode);
    put32(iX);    put32(iY);
    put32(nX);    put32(nY);
    put32(iMinX); put32(iMaxX);
    put32(iMinY); put32(iMaxY);
    out.push_back(bButtons[0] ? 1 : 0);
    out.push_back(bButtons[1] ? 1 : 0);
    out.push_back(bBtn0 ? 1 : 0);
    out.push_back(bBtn1 ? 1 : 0);
    put32(vblCycles_);
    // Formerly the VBL pacer's accumulator, then reserved (always 0). Now
    // the TIMEDATA state, biased so an old blob's 0 reads as "never
    // called": byte 0 = vblRate_ + 1, byte 1 = timeDataPending_ + 1.
    // Bit 16 stores $5B. Older MAW1 records have zero there.
    put32((vblRate_ + 1) | ((timeDataPending_ + 1) << 8) | (motionPending_ << 16));
    // The IRQ wire has its own level, independent of the status bytes.
    out.push_back(slotIrqAsserted() ? 1 : 0);
    pia.appendSnapshotState(out);
}

void MouseCardAppleWin::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (data == nullptr ||
        len < kMouseAwFixedBytes + MC6821::kSnapshotBytes ||
        std::memcmp(data, kMouseAwSnapMagic, 4) != 0)
        return;   // foreign blob — a different card sat in this slot
    size_t p = 4;
    auto get32 = [&]() -> int32_t {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(data[p++]) << (8 * i);
        return static_cast<int32_t>(v);
    };
    by6821A = data[p++];
    by6821B = data[p++];
    std::memcpy(byBuff, data + p, sizeof(byBuff)); p += sizeof(byBuff);
    nBuffPos = get32();
    nDataLen = get32();
    byState  = data[p++];
    byMode   = data[p++];
    // The session path's bound, here too: a crafted SDK / libretro state put
    // any int in these; `stepAxis` works in the 16-bit space only.
    iX    = std::clamp<int>(get32(), 0, 0xFFFF); iY = std::clamp<int>(get32(), 0, 0xFFFF);
    nX    = get32(); nY    = get32();
    iMinX = get32(); iMaxX = get32();
    iMinY = get32(); iMaxY = get32();
    bButtons[0] = data[p++] != 0;
    bButtons[1] = data[p++] != 0;
    bBtn0       = data[p++] != 0;
    bBtn1       = data[p++] != 0;
    vblCycles_    = get32();
    {
        const int32_t td = get32();   // TIMEDATA state, see append
        motionPending_ = (td & 0x10000) != 0;
        const int rate = (td & 0xFF) - 1, pending = ((td >> 8) & 0xFF) - 1;
        vblRate_         = static_cast<int8_t>((rate == 0 || rate == 1) ? rate : -1);
        timeDataPending_ = static_cast<int8_t>((pending == 0 || pending == 1) ? pending : -1);
    }
    nextVblCycle_ = kVblUnphased;   // re-phase to the beam on the next tick
    const bool irq = data[p++] != 0;
    p += pia.loadSnapshotState(data + p, len - p);

    // Untrusted blob: onPiaPortBOut indexes byBuff with nBuffPos and
    // serviceVbl divides by vblCycles_, so clamp every cursor and the frame
    // length to the range this card can actually produce.
    if (nBuffPos < 0 || nBuffPos > 7) nBuffPos = 0;
    if (nDataLen < 1 || nDataLen > 8) nDataLen = 1;
    if (vblCycles_ <= 0) vblCycles_ = 17030;
    // AppleWin's SetClampX/Y only ever store 0..0xFFFF; anything else came
    // from a corrupt blob.
    auto clampBound = [](int v) { return (v < 0 || v > 0xFFFF) ? 0 : v; };
    iMinX = clampBound(iMinX); iMaxX = clampBound(iMaxX);
    iMinY = clampBound(iMinY); iMaxY = clampBound(iMaxY);
    // min > max is a wrapped window, kept (stepAxis).
    // No clamp to the WINDOW here (only to 16 bits, above): the position is
    // not clamped on the live card either — `setPositionAbs` (POSMOUSE) stores it as given, exactly
    // like AppleWin's SetPositionAbs, and the next relative move clamps it.
    // Clamping on restore moved a pointer the guest had parked outside its
    // window (card_snapshot_contract P1c). iX/iY index nothing.

    // Re-seed the host delta trackers from the live pointer on the next poll.
    hostPrimed = false;
    // Re-publish the slot IRQ: the wire-OR bookkeeping lives in
    // SlotPeripheral, not in any serialized member.
    assertIrq(irq);
}

static_assert(MouseCardAppleWin::kSessionStateBytes ==
              kMouseAwFixedBytes + MC6821::kSnapshotBytes + 8,
              "session form = the MAW1 blob + an 8-byte VBL stamp");

void MouseCardAppleWin::appendSessionState(std::vector<uint8_t>& out) const
{
    appendSnapshotState(out);
    pom2::byteio::putU64(out, nextVblCycle_);
}

bool MouseCardAppleWin::loadSessionState(const uint8_t* data, std::size_t len)
{
    if (!data || len != kSessionStateBytes ||
        std::memcmp(data, kMouseAwSnapMagic, 4) != 0)
        return false;
    auto i32 = [&](size_t p) {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(data[p + i]) << (8 * i);
        return static_cast<int32_t>(v);
    };
    // iX, iY, nX, nY (offsets 24-39). A live card holds them in 0..$FFFF:
    // POSMOUSE takes 16 bits, and a relative move (`stepAxis`) stays in
    // 0..$FFFF; a value outside that came from no live card.
    for (size_t p = 24; p < 40; p += 4)
        if (i32(p) < 0 || i32(p) > 0xFFFF) return false;
    pom2::byteio::Reader r(data + len - 8, 8);
    const uint64_t next = r.u64();
    // The SDK input blob's bound: a stamp no session can reach is refused.
    // A stamp behind the restored counter is caught up or re-phased by
    // advanceCycles, as after any clock move.
    if (next != kVblUnphased && next >= (uint64_t{1} << 61)) return false;
    loadSnapshotState(data, len - 8);
    nextVblCycle_ = next;
    return true;
}

void MouseCardAppleWin::appendReplayPacing(std::vector<uint8_t>& out) const
{
    if (nextVblCycle_ != kVblUnphased) pom2::putReplayPacing(out, "MWP", { nextVblCycle_ });
}

void MouseCardAppleWin::loadReplayPacing(const uint8_t* data, std::size_t len)
{
    uint64_t next = 0;
    if (!pom2::getReplayPacing(data, len, "MWP", &next, 1) || next >= (uint64_t{1} << 61)) return;
    nextVblCycle_ = next;
}

void MouseCardAppleWin::seedHostMouse(uint8_t x, uint8_t y, bool button)
{
    hostSetX_ = x; hostSetY_ = y;
    hostX.store(x, std::memory_order_relaxed);
    hostY.store(y, std::memory_order_relaxed);
    hostButton.store(button, std::memory_order_relaxed);
    hostAccX_.store(0, std::memory_order_relaxed);
    hostAccY_.store(0, std::memory_order_relaxed);
    hostPrimed = false;      // the next poll primes from these (nothing banked
    resyncButton_ = true;    // before is motion; what comes after is), and
                             // applies the button as the host holds it
    hostGen.fetch_add(1, std::memory_order_relaxed);
}

void MouseCardAppleWin::appendSdkInput(std::vector<uint8_t>& out) const
{
    using namespace pom2::byteio;
    out.insert(out.end(), {hostX.load(), hostY.load(), hostSetX_, hostSetY_, lastHostX, lastHostY,
        uint8_t((hostButton.load() ? 1 : 0) | (lastHostButton ? 2 : 0) | (hostPrimed ? 4 : 0))});
    putU32(out, hostGen.load()); putU32(out, lastHostGen_);
    putU32(out, static_cast<uint32_t>(hostAccX_.load()));
    putU32(out, static_cast<uint32_t>(hostAccY_.load()));
    putU64(out, nextVblCycle_);
    putU64(out, ownClock_);
}

bool MouseCardAppleWin::loadSdkInput(const uint8_t* data, std::size_t size, bool apply)
{
    if (!data || size != 39 || data[6] > 7) return false;
    pom2::byteio::Reader r(data + 7, size - 7);
    const auto generation = r.u32(), lastGeneration = r.u32();
    const auto dx = static_cast<int32_t>(r.u32()), dy = static_cast<int32_t>(r.u32());
    const auto vbl = r.u64(), own = r.u64();
    constexpr uint64_t maxClock = uint64_t{1} << 61;
    constexpr int32_t motionLimit = 1 << 24;
    if ((vbl != kVblUnphased && vbl >= maxClock) || own >= maxClock ||
        dx < -motionLimit || dx > motionLimit || dy < -motionLimit || dy > motionLimit) return false;
    if (!apply) return true;
    hostX.store(data[0]); hostY.store(data[1]); hostSetX_ = data[2]; hostSetY_ = data[3];
    lastHostX = data[4]; lastHostY = data[5];
    hostButton.store((data[6] & 1) != 0); lastHostButton = (data[6] & 2) != 0;
    hostPrimed = (data[6] & 4) != 0;
    hostGen.store(generation); lastHostGen_ = lastGeneration;
    hostAccX_.store(dx); hostAccY_.store(dy);
    nextVblCycle_ = vbl; ownClock_ = own;
    return true;
}

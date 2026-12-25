// POM2 — GPL-3.0-or-later
#include "IIcMouse.h"
#include "HostIoEpoch.h"
#include <algorithm>
#include <cstring>

void IIcMouse::setHostMouse(uint8_t x, uint8_t y, bool button)
{
    // Caller holds the machine lock. Host counters are relative inputs,
    // never guest coordinates: the unmodified ROM integrates/clamps them.
    if (int(x) != hostX_ || int(y) != hostY_ || button != button_)
        pom2::noteHostIo();         // host input: no Step Back replays across it
    auto delta = [](int v) { return v > 128 ? v-256 : v < -128 ? v+256 : v; };
    // TWO queued steps per commanded cursor unit. `step()` spends one queued
    // unit per X0/Y0 TRANSITION, and the ROM's IRQ handler advances the screen
    // hole once per complete PERIOD — two transitions. Queuing one per unit
    // therefore moved the guest cursor exactly half as far as the host asked,
    // so the same drag that crossed the screen on a //e with `mouseaw` reached
    // the middle on a //c. MAME scales this at its input port instead; POM2's
    // host seam is here, and this is the only place that knows a host unit is
    // meant to be one cursor unit.
    // [B] Apple IIc Technical Note #1 (Nov. 1988): the real //c "responds
    // one-half as frequently to mouse movements as does the mouse card, which
    // means the mouse must be moved twice as far". The doubling is a host
    // convenience, not the machine: a program that follows the note and
    // doubles X and Y on a //c moves twice as far as the host pointer.
    countX_ = std::clamp(countX_ + 2 * delta(int(x)-hostX_), -32768, 32767);
    countY_ = std::clamp(countY_ + 2 * delta(int(y)-hostY_), -32768, 32767);
    hostX_ = x; hostY_ = y; button_ = button;
}

void IIcMouse::onReset()
{
    // [B] IIc Technical Reference (1986) p. 189 (page image): reset "selects
    // the rising edge of X0 and Y0 ... and masks out all mouse interrupts".
    enabled_ = xEdge_ = yEdge_ = false;
    x0_ = y0_ = x1_ = y1_ = xIrq_ = yIrq_ = flagRead_ = false;
    countX_ = countY_ = phase_ = 0;
    releasedFor_ = 0;
    assertIrq(false);
}

bool IIcMouse::iicMouseAccess(uint8_t low, bool write, bool ioudis,
                             uint8_t bus, uint8_t& out)
{
    // [C] //c ROM (32 KB rev 0, bank 1) $C13B-$C150: LDA $C015 / ORA $C017,
    // then BIT $C015 and BIT $C017: the flags survive a read; $C18E, STA
    // $C048, ends the handler. [B] IIc Technical Reference (1986) p. 189
    // (page image) calls $C015 "Reset mouse X0 interrupt flag"; read
    // literally, that ROM would not work.
    // Nor does the read release the IRQ line. [B] Apple drawing SK3518-00 (IOU
    // emulator, preliminary, 2/7/83) sheet 2 (page image): T8, two LS74s, holds
    // XINT and YINT; IRQ is their OR with VBLINT and nothing else; /RESET and
    // C04X with A3 are their only clears. It draws both machines' chip (the
    // //c's inputs are gated by VLC): [B] IIc Reference Manual vol. 2 (1984)
    // p. 81 (page image) calls the //e's and //c's IOU "bonding options".
    // [B] Apple's listing of the shipped ROM, same volume p. 144 (page image):
    // $C015 "D7 = x interrupt", $C048 "Clear mouse interrupt".
    // [B] AGAINST: every manual lists $C015 / $C017 as the resets (Dec. 1983
    // draft Table 3-10, 2nd ed. Tables 3-6 and 9-2). Their same words for $C019
    // were withdrawn by Apple's IIc Technical Note #9.
    // [D] MAME apple2e.cpp:2244-2252 @ mame0289 lowers the line at $C015 and
    // $C017 and keeps the flag: POM2's rule until 2026-12-25. A program that
    // looked at the flag with interrupts masked then lost that interrupt.
    // Not measured. A //c would show it: SEI, move, LDA $C015, CLI, and see
    // whether the handler runs.
    out = bus;
    // [B] IIc Technical Reference (1986) p. 354 (page image): "reading or
    // writing any address from $C048 through $C04F resets both the X and Y
    // mouse interrupts"; drawing SK3518-00 sheet 2 decodes C04X and A3 only.
    if (low >= 0x48 && low <= 0x4F) { xIrq_ = yIrq_ = flagRead_ = false; assertIrq(false); return true; }
    if (low >= 0x58 && low <= 0x5F && !ioudis) {
        switch (low) {
        case 0x58: enabled_ = false; break;
        case 0x59: enabled_ = true; break;
        case 0x5C: xEdge_ = false; break;
        case 0x5D: xEdge_ = true; break;
        case 0x5E: yEdge_ = false; break;
        case 0x5F: yEdge_ = true; break;
        default: return false; // Memory owns VBL mask/ack
        }
        return true;
    }
    if (write) return false;
    bool bit;
    switch (low) {
    case 0x15: bit = xIrq_; flagRead_ = xIrq_ || yIrq_; break;
    case 0x17: bit = yIrq_; flagRead_ = xIrq_ || yIrq_; break;
    // $C040 (and $C041, Memory.cpp): 1 = enabled. [B] Apple drawing
    // SK3518-00 (IOU emulator, preliminary, 2/7/83) sheet 2 (page image): S9
    // puts AN0 / AN1 on MD7 uninverted, and they are the D inputs of the
    // XINT-YINT / VBLINT latches. [B] Preliminary TRM, Dec. 1983, p. 9-7
    // (page image): $C058 "(off)", $C059 "(on)"; [D] MAME, the same.
    // Against: [B] IIc Technical Reference (1986) pp. 189-190 (page images),
    // "(1 = mask on)", $C058 being "Disable (mask)". [A] (by report) a real //c, SWITCHES
    // and PDLTEST photos: $C040-$C043 read 0 with all off, $C041 1 after $C05B.
    case 0x40: bit = enabled_; break;
    case 0x42: bit = xEdge_; break;
    case 0x43: bit = yEdge_; break;
    // Active low: [B] IIc Technical Reference (© 1984, 1986) p. 200 and Fig.
    // 11-37 p. 285; 2nd ed. Table 9-6 p. 264 (page images).
    // [B] AGAINST [B]: the same p. 200, and 2nd ed. pp. 264-265, say the button
    // sets $C061 too. The circuit says no (Fig. 11-37; schematic 050-0093-A
    // sheet 3): the mouse grounds pin 7, which lights only the opto-coupler LED
    // that pulls $C063 low; $C061 rises for a joystick's +5 V. POM2 follows the
    // circuit. Settled by: PEEK(49249) on a //c, mouse button held.
    case 0x63: case 0x6B: bit = !button_; break;
    case 0x66: case 0x6E: bit = x1_; break;
    case 0x67: case 0x6F: bit = y1_; break;
    default: return false;
    }
    out = (bus & 0x7F) | (bit ? 0x80 : 0);
    return true;
}

void IIcMouse::advanceCycles(int cycles)
{
    // [D] MAME apple2e.cpp apple2_interrupt (:1349-1357 @ mame0289) clocks the IOU
    // input model once per scanline, 65 cycles of the beam, NTSC and PAL
    // alike. The beam keeps the crystal's time under an accelerator (the
    // //c Plus's 4x): these are bus ticks, so a fast //c Plus steps the
    // mouse once per line too, not ~3.9 times (2026-12-01). Without an
    // accelerator the divider passes the cycles through untouched.
    if (cycles <= 0) return;
    const uint64_t ticks0 = busClock_.busTicks(uint64_t(cycles));
    if (ticks0 == 0) return;
    const uint64_t total = uint64_t(phase_) + ticks0;
    auto ticks = total / 65;
    phase_ = int(total % 65);
    while (ticks-- && (countX_ || countY_)) step();
}

void IIcMouse::step()
{
    // [D] MAME apple2e.cpp update_iic_mouse (:2650-2762 @ mame0289). Each pending step
    // toggles X0/Y0; only the selected edge raises the shared interrupt.
    // [B] IIc Technical Reference (1986) p. 283 and Fig. 11-35 (page image):
    // X1/Y1 lag X0/Y0 by a quarter wave, so for one direction of travel they
    // read one level at a rising edge and the other at a falling edge.
    // [C] Which level: //c ROM $C143-$C187, on rising edges, X1 = 1
    // increments X and Y1 = 1 decrements Y. ([B] p. 284 says "0 (indicating
    // a movement to the right)"; the ROM is what moves the cursor.)
    //
    // Back-pressure: while an axis' interrupt latch is still pending, that
    // axis holds its next transition. One transition per scanline (65
    // cycles) is far faster than the ROM's IRQ handler, so a fast host move
    // used to produce edges the firmware never saw — A2DeskTop received ~42%
    // of a full-screen drag and the cursor could not reach the screen edges
    // even with the pointer captured. A real mouse never outruns the handler;
    // holding the queue until $C048 clears the latch keeps every unit.
    // Only in IRQ mode: with the interrupt off nothing latches, and software
    // polling X0/X1 directly keeps the plain per-scanline pace.
    // Deliberate divergence from MAME, whose update_iic_mouse emits a
    // transition every scanline unconditionally (and loses the same edges):
    // the host pointer can move faster than any physical mouse, so the
    // shaping belongs on this side of the quadrature (GitHub issue #17).
    //
    // The hold ends if a flag was read and nobody clears it: a guest that
    // polls $C015/$C017 with interrupts masked and never touches $C048 would
    // freeze a held queue for good, and a real mouse keeps moving.
    // A handler goes from $C015 to $C048 in well under a scanline, so a few
    // scanlines after the read mean no handler is coming.
    const bool latched = xIrq_ || yIrq_;
    releasedFor_ = (latched && flagRead_) ? releasedFor_ + 1 : 0;
    const bool stale = releasedFor_ >= kStaleLatchLines;
    // The latch takes the ENABLE at its edge (same drawing: AN0 is T8's D
    // input), so an edge with the interrupts masked clears a flag left over.
    if (countX_ && !(enabled_ && xIrq_ && !stale)) {
        x1_ = (countX_ > 0) != x0_;    // x0_ still the level before the edge
        countX_ += countX_ > 0 ? -1 : 1;
        if (x0_ == xEdge_) { xIrq_ = enabled_; flagRead_ = false; }
        x0_ = !x0_;
    }
    if (countY_ && !(enabled_ && yIrq_ && !stale)) {
        y1_ = (countY_ < 0) != y0_;
        countY_ += countY_ > 0 ? -1 : 1;
        if (y0_ == yEdge_) { yIrq_ = enabled_; flagRead_ = false; }
        y0_ = !y0_;
    }
    assertIrq(xIrq_ || yIrq_);
}

void IIcMouse::appendSnapshotState(std::vector<uint8_t>& out) const
{
    // Byte 13 is 1 while a latched flag has not been read. Up to 1.3.3 it was
    // the line's level, which a read released: the same value either way.
    const uint8_t flags[] = {'I','O','U','1', uint8_t(enabled_), uint8_t(xEdge_),
        uint8_t(yEdge_), uint8_t(x0_), uint8_t(y0_), uint8_t(x1_), uint8_t(y1_),
        uint8_t(xIrq_), uint8_t(yIrq_), uint8_t((xIrq_ || yIrq_) && !flagRead_), uint8_t(phase_)};
    out.insert(out.end(), std::begin(flags), std::end(flags));
    for (int v : {countX_, countY_}) {
        out.push_back(uint8_t(v)); out.push_back(uint8_t(uint16_t(v) >> 8));
    }
    // Optional 20th byte (2026-11-07): the stale-latch counter. Without it a
    // restore reset it to 0, so a latch already given up on was held again
    // for kStaleLatchLines more scanlines (bug hunt 2026-11-01 round 4). Only
    // its saturation matters, hence the clamp.
    out.push_back(uint8_t(std::min(releasedFor_, kStaleLatchLines)));
}

void IIcMouse::loadSnapshotState(const uint8_t* p, size_t n)
{
    (void)loadIicMouseState(p, n);
}

bool IIcMouse::validateIicMouseState(const uint8_t* p, size_t n) const
{
    if (!p || (n != 19 && n != 20) || std::memcmp(p, "IOU1", 4) || p[14] >= 65) return false;
    for (int i=4; i<14; ++i) if (p[i] > 1) return false;
    return n == 19 || p[19] <= kStaleLatchLines;
}

bool IIcMouse::loadIicMouseState(const uint8_t* p, size_t n)
{
    if (!validateIicMouseState(p, n)) return false;
    enabled_=p[4]; xEdge_=p[5]; yEdge_=p[6]; x0_=p[7]; y0_=p[8];
    x1_=p[9]; y1_=p[10]; xIrq_=p[11]; yIrq_=p[12]; phase_=p[14];
    auto signed16 = [](int v) { return v >= 32768 ? v-65536 : v; };
    countX_=signed16(p[15] | (p[16]<<8)); countY_=signed16(p[17] | (p[18]<<8));
    releasedFor_ = n == 20 ? p[19] : 0;
    flagRead_ = (xIrq_ || yIrq_) && !p[13];
    assertIrq(xIrq_ || yIrq_);
    // Current host position/button stay live across rewind. Only queued
    // emulated edges and chip state travel back in time.
    return true;
}

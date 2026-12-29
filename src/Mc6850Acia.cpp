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

// MC6850 ACIA with a timed transmitter — see Mc6850Acia.h.

#include "Mc6850Acia.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pom2 {

namespace {
constexpr uint8_t kRdrf = 0x01, kTdre = 0x02, kOvrn = 0x20, kIrq = 0x80;
constexpr uint8_t kFe = 0x10, kPe = 0x40;
constexpr uint8_t kSavedFe = 0x80, kSavedPe = 0x40; // ACI1 offset 8
constexpr uint8_t kExactTimes = 0x10;   // record flag: the two times follow
constexpr uint8_t kPendingLoss = 0x20;  // ACI1 flag, not the live status byte
constexpr char kMagic[4] = { 'A', 'C', 'I', '1' };
// CR4:2 -> data bits, parity (0 none, 1 even, 2 odd), stop bits. [B] the
// data sheet's word-select table.
struct Word { int data, parity, stop; };
constexpr Word kWords[8] = {
    {7, 1, 2}, {7, 2, 2}, {7, 1, 1}, {7, 2, 1},
    {8, 0, 2}, {8, 0, 1}, {8, 1, 1}, {8, 2, 1},
};

int paritySample(uint8_t data, int mode)
{
    if (!mode) return 1; // stop
    int bit = mode == 2 ? 1 : 0;
    for (; data; data &= uint8_t(data - 1)) bit ^= 1;
    return bit;
}
} // namespace

void Mc6850Acia::setTiming(double busTicksPerTxClock)
{
    if (busTicksPerTxClock > 0.0) txClock_ = busTicksPerTxClock;
}

void Mc6850Acia::powerOn()
{
    control_ = 0x03;
    legacyTime_ = false;
    tdrFull_ = shifting_ = false;
    rdrf_ = false;
    overrun_ = Overrun::None;
    rxErrors_ = 0;
    rdr_ = tdr_ = 0;
    rx_.clear();
}

double Mc6850Acia::bitTicks() const
{
    static constexpr int kDivide[3] = { 1, 16, 64 };
    return txClock_ * kDivide[std::min(control_ & 0x03, 2)];
}

int Mc6850Acia::frameBits() const
{
    const Word& w = kWords[(control_ >> 2) & 7];
    return 1 + w.data + (w.parity ? 1 : 0) + w.stop;
}

double Mc6850Acia::frameTicks() const { return bitTicks() * frameBits(); }

// The character as the far end's 8N1 receiver assembles it: the 7-bit
// formats put the parity bit where that receiver expects data bit 7; the
// 8-bit-plus-parity formats put it where it expects the stop bit, so a
// parity bit of 0 is a framing error there and the byte is lost.
Mc6850Acia::Sent Mc6850Acia::wireByte(uint8_t v, double at) const
{
    const Word& w = kWords[(control_ >> 2) & 7];
    const uint8_t data = w.data == 7 ? uint8_t(v & 0x7F) : v;
    const int parityBit = paritySample(data, w.parity);
    if (w.data == 7) return { at, uint8_t(data | (parityBit << 7)), true };
    return { at, data, w.parity == 0 || parityBit == 1 };
}

uint8_t Mc6850Acia::status() const
{
    if (inReset()) return 0;                    // master reset clears the status
    uint8_t st = rxErrors_;
    if (!tdrFull_) st |= kTdre;
    if (rdrf_) st |= kRdrf;
    if (overrun_ == Overrun::Visible) st |= kOvrn;
    const bool txIrq = (control_ & 0x60) == 0x20 && !tdrFull_;
    const bool rxIrq = (control_ & 0x80) && rdrf_;
    if (txIrq || rxIrq) st |= kIrq;
    return st;
}

uint8_t Mc6850Acia::readData()
{
    const uint8_t v = rdr_;
    rxErrors_ = 0; // [F] no associated character once read
    if (overrun_ == Overrun::Pending) {
        // [B] MC6850 pp. 8–9: acknowledge the valid byte first. Leave
        // RDRF set for the error before promoting the next host byte.
        overrun_ = Overrun::Visible;
        return v;
    }
    rdrf_ = false;
    overrun_ = Overrun::None;
    if (!rx_.empty() && !inReset()) { receiveFrame(rx_.front()); rx_.pop_front(); }
    return v;
}

void Mc6850Acia::receiveSamples(uint16_t samples)
{
    // [B] MC6850 pp. 8–9. Only the first stop sample determines FE.
    const Word& w = kWords[(control_ >> 2) & 7];
    const uint8_t data = uint8_t(samples & ((1u << w.data) - 1));
    int pos = w.data;
    uint8_t errors = 0;
    if (w.parity) {
        if (((samples >> pos) & 1) != paritySample(data, w.parity)) errors |= kPe;
        ++pos;
    }
    if (!(samples & (1u << pos))) errors |= kFe;
    acceptData(data, errors);
}

void Mc6850Acia::receiveFrame(uint8_t v)
{
    acceptData(v, 0);
}

void Mc6850Acia::acceptData(uint8_t v, uint8_t errors)
{
    if (inReset()) return;
    if (rdrf_) {
        if (overrun_ == Overrun::None) overrun_ = Overrun::Pending;
        return;
    }
    // [B] Motorola 1983 8-Bit data book p. 3-500 (text layer), Table 1: received
    // "data bit will be zero in 7-bit plus parity modes".
    if (!(control_ & 0x10)) v &= 0x7F;
    rxErrors_ = errors;
    rdr_ = v;
    rdrf_ = true;
}

void Mc6850Acia::receive(uint8_t v)
{
    if (inReset()) return;
    if (rdrf_ && rx_.size() < kMaxQueued) rx_.push_back(v);
    else receiveFrame(v);
}

void Mc6850Acia::writeControl(uint8_t v)
{
    const bool wasReset = inReset();
    control_ = v;
    if (inReset()) {
        // Master reset: status cleared, transmitter and receiver initialised.
        tdrFull_ = shifting_ = false;
        rdrf_ = false;
        rxErrors_ = 0;
        overrun_ = Overrun::None;
        rx_.clear();
    } else if (wasReset) {
        tdrFull_ = false;   // out of reset: the TDR is empty
    } else if (tdrFull_ && !shifting_ && (control_ & 0x60) != 0x60) {
        // BREAK ended. Use the same idle-transfer edge as writeData.
        startShift(now_);
    }
}

void Mc6850Acia::startShift(double at)
{
    legacyTime_ = false;   // this character's times are exact
    shiftByte_ = tdr_;
    tdrFull_ = false;
    shifting_ = true;
    shiftEnd_ = at + frameTicks();
}

void Mc6850Acia::writeData(uint8_t v)
{
    if (inReset()) return;
    tdr_ = v;
    tdrFull_ = true;
    // A break level holds the line: nothing is transferred until it ends.
    if (!shifting_ && (control_ & 0x60) != 0x60) startShift(now_);
}

void Mc6850Acia::tick(double busTicks, std::vector<Sent>& out)
{
    // Older snapshots can still have an idle, unblocked TDR.
    if (!shifting_ && tdrFull_ && !inReset() && (control_ & 0x60) != 0x60)
        startShift(now_);
    if (busTicks > 0.0) now_ += busTicks;
    while (shifting_ && shiftEnd_ <= now_) {
        out.push_back(wireByte(shiftByte_, shiftEnd_));
        shifting_ = false;
        if (tdrFull_ && (control_ & 0x60) != 0x60) startShift(shiftEnd_);
    }
}

// The layout is in the header (appendState). The 1/16 remainder stays in
// every record — the form an older build reads — and the exact times follow
// it unless this chip was loaded from a record that had none.
void Mc6850Acia::appendState(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), kMagic, kMagic + 4);
    out.push_back(control_);
    out.push_back(tdr_);
    out.push_back(shiftByte_);
    out.push_back(rdr_);
    out.push_back(uint8_t((tdrFull_ ? 1 : 0) | (shifting_ ? 2 : 0) | (rdrf_ ? 4 : 0) |
                          (overrun_ == Overrun::Visible ? 8 : 0) |
                          (overrun_ == Overrun::Pending ? kPendingLoss : 0) |
                          (rxErrors_ & kFe ? kSavedFe : 0) |
                          (rxErrors_ & kPe ? kSavedPe : 0) |
                          (legacyTime_ ? 0 : kExactTimes)));
    const double left = shifting_ ? std::max(0.0, shiftEnd_ - now_) : 0.0;
    const uint32_t q = uint32_t(std::min(left * 16.0, 4.0e9));   // 1/16 bus tick
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t(q >> (8 * i)));
    if (legacyTime_) return;
    for (double t : { now_, shiftEnd_ }) {
        uint64_t bits = 0;
        std::memcpy(&bits, &t, sizeof bits);
        for (int i = 0; i < 8; ++i) out.push_back(uint8_t(bits >> (8 * i)));
    }
}

bool Mc6850Acia::loadState(const uint8_t* data, std::size_t len)
{
    if (!data || len < 13 || std::memcmp(data, kMagic, 4) != 0) return false;
    const uint8_t loss = data[8] & (8 | kPendingLoss);
    if (loss && (loss == (8 | kPendingLoss) || !(data[8] & 4) || (data[4] & 3) == 3))
        return false;
    const uint8_t errors = (data[8] & kSavedFe ? kFe : 0) |
                           (data[8] & kSavedPe ? kPe : 0);
    if (errors && (!(data[8] & 4) || (data[4] & 3) == 3 || loss == 8)) return false;
    const bool exact = (data[8] & kExactTimes) != 0;
    double times[2] = {};
    if (exact) {
        if (len < 13 + 16) return false;   // torn: the times are missing
        for (int t = 0; t < 2; ++t) {
            uint64_t bits = 0;
            for (int i = 0; i < 8; ++i) bits |= uint64_t(data[13 + 8 * t + i]) << (8 * i);
            std::memcpy(&times[t], &bits, sizeof bits);
        }
        // Bus ticks since construction, and an end that is a time too: a
        // NaN or an infinity is not a record this chip writes.
        if (!std::isfinite(times[0]) || !std::isfinite(times[1]) || times[0] < 0.0) return false;
    }
    control_ = data[4];
    tdr_ = data[5];
    shiftByte_ = data[6];
    rdr_ = data[7];
    rxErrors_ = errors;
    tdrFull_ = data[8] & 1;
    shifting_ = (data[8] & 2) != 0;
    rdrf_ = (data[8] & 4) != 0;
    overrun_ = loss == kPendingLoss ? Overrun::Pending : loss ? Overrun::Visible : Overrun::None;
    uint32_t q = 0;
    for (int i = 0; i < 4; ++i) q |= uint32_t(data[9 + i]) << (8 * i);
    legacyTime_ = !exact;
    now_ = exact ? times[0] : 0.0;
    shiftEnd_ = exact ? times[1] : q / 16.0;
    rx_.clear();
    return true;
}

} // namespace pom2

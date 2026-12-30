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

// SoftCardIICard implementation — see the header; [D] izapple2
// cardZ80Softcard2.go @ 9d8aafa5 is the reference for every rule.

#include "SoftCardIICard.h"

#include "Z80StateBlob.h"

#include <cmath>
#include <cstring>

namespace {
// Snapshot blob: "SC2a", flags (bit0 booting, bit1 toZ80Full, bit2
// fromZ80Full), toZ80, fromZ80, the Z80 register file in SoftCardZ80's
// layout, the replay buffer (count + bytes, at most a few), then the 64 KB.
constexpr char kMagic[4] = { 'S', 'C', '2', 'a' };
constexpr std::size_t kMaxReplay = 8;   // the longest Z80 instruction is 4 bytes
} // namespace

SoftCardIICard::SoftCardIICard() : z80_(*this)
{
    resetZ80();
}

void SoftCardIICard::resetZ80()
{
    proto_.reset();
    z80_.reset();
    booting_ = true;
    toZ80Full_ = false;
    fromZ80Full_ = false;
    stalled_ = false;
    fetched_.clear();
    fetchPos_ = 0;
}

// [D] izapple2 @ 9d8aafa5: soft switches 0 (R/W), 1 (R) and 3 (W), exact;
// POM2 decodes A0-A1 (header, [F]).
uint8_t SoftCardIICard::deviceSelectRead(uint8_t low4)
{
    switch (low4 & 3) {
    case 0: fromZ80Full_ = false; return fromZ80_;
    case 1: return status(fromZ80Full_, toZ80Full_);
    default: return openBus();   // [F] that nothing drives $C0n2-$C0n3
    }
}

void SoftCardIICard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    switch (low4 & 3) {
    case 0:
        toZ80_ = v; toZ80Full_ = true;
        if (!booting_ && feedTrace()) proto_.appleSent(v);
        break;
    case 3: resetZ80(); break;
    default: break;
    }
}

uint8_t SoftCardIICard::z80MemRead(uint16_t addr)
{
    if (!booting_ || addr >= 0x8000)
        return ram_[addr];
    if (fetchPos_ < fetched_.size())
        return fetched_[fetchPos_++];          // taken by the undone attempt
    if (stalled_ || !toZ80Full_) {
        stalled_ = true;
        return 0;                              // the instruction is undone
    }
    toZ80Full_ = false;
    fetched_.push_back(toZ80_);
    ++fetchPos_;
    return toZ80_;
}

// In boot mode a fetch below $8000 takes the latch; a peek leaves it.
uint8_t SoftCardIICard::z80Peek(uint16_t addr)
{
    return ram_[addr];
}

void SoftCardIICard::z80MemWrite(uint16_t addr, uint8_t v)
{
    if (stalled_)
        return;
    // Boot mode: A15 low is the mailbox, not RAM (sbabcoc's SoftCard2
    // HARDWARE-REFERENCE.md @ f318c687, [C]/[F] — a reconstruction; izapple2 also stores the byte in RAM, which no
    // known code can tell apart).
    if (booting_ && addr < 0x8000) {
        fromZ80_ = v;
        fromZ80Full_ = true;
        return;
    }
    ram_[addr] = v;
}

uint8_t SoftCardIICard::z80IoRead(uint16_t port)
{
    if (stalled_)
        return 0;
    if (port & 1)
        return status(toZ80Full_, fromZ80Full_);
    toZ80Full_ = false;
    return toZ80_;
}

void SoftCardIICard::z80IoWrite(uint16_t /*port*/, uint8_t v)
{
    if (stalled_)
        return;
    if (booting_) {
        booting_ = false;
        return;
    }
    fromZ80_ = v;
    fromZ80Full_ = true;
    if (feedTrace()) proto_.z80Sent(v);
}

// The decoder sees the mailbox only while an observer hangs on the Z80. One
// that comes (or changes) lands wherever the stream is: in the middle of a
// call, or on what is left of one it watched before it went. Either way the
// next bytes are not known to start a call, so the decoder starts lost
// (loseStep) and prints from the first call it reads whole. Until 2026-12-22
// it carried on in step, and switching the trace on printed "out of step"
// lines or a call that never happened.
bool SoftCardIICard::feedTrace()
{
    pom2::Z80Observer* const o = z80_.observer();
    if (o != fedFor_) {
        fedFor_ = o;
        proto_.loseStep();
    }
    return o != nullptr;
}

bool SoftCardIICard::stepZ80(int& tStates)
{
    const pom2::Z80::State saved = z80_.getState();
    stalled_ = false;
    fetchPos_ = 0;
    // Booting, the Z80 runs bytes out of the latch through $0005 and $0000:
    // there is no system to trace, and each retry of a held one shows again.
    pom2::Z80Observer* const watching = z80_.observer();
    if (booting_) z80_.setObserver(nullptr);
    tStates = z80_.step();
    z80_.setObserver(watching);
    if (stalled_) {
        z80_.setState(saved);
        return false;
    }
    fetched_.clear();
    return true;
}

void SoftCardIICard::advanceCycles(int cycles)
{
    if (cycles <= 0) return;
    tOwed_ += cycles * (kZ80Hz / cpuHz_);
    while (tOwed_ > 0.0) {
        int t = 0;
        if (!stepZ80(t)) {
            tOwed_ = 0.0;   // held for the 6502: the time is gone
            return;
        }
        tOwed_ -= t;
    }
}

void SoftCardIICard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    const pom2::Z80::State& s = z80_.getState();
    out.insert(out.end(), kMagic, kMagic + 4);
    out.push_back(uint8_t((booting_ ? 1 : 0) | (toZ80Full_ ? 2 : 0) | (fromZ80Full_ ? 4 : 0)));
    out.push_back(toZ80_);
    out.push_back(fromZ80_);
    pom2::appendZ80State(out, s);
    const std::size_t n = fetched_.size() < kMaxReplay ? fetched_.size() : kMaxReplay;
    out.push_back(uint8_t(n));
    out.insert(out.end(), fetched_.begin(), fetched_.begin() + std::ptrdiff_t(n));
    out.insert(out.end(), ram_.begin(), ram_.end());
}

void SoftCardIICard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    constexpr std::size_t kFixed = 4 + 3 + pom2::kZ80StateBlobBytes + 1;
    if (len < kFixed + 0x10000 || std::memcmp(data, kMagic, 4) != 0)
        return;
    const uint8_t* p = data + 4;
    const std::size_t n = p[3 + pom2::kZ80StateBlobBytes];
    if (n > kMaxReplay || len < kFixed + n + 0x10000)
        return;
    tOwed_ = 0.0;   // the Z80's debt: not in the blob (ApplicardCard's note)
    // The OS-call trace's decoder stood where the run it watched had got to,
    // not where the restored card stands: a rewind, a Step Back's replays
    // and an abandoned one all come through here, and left as it was it
    // read the next call's bytes as the tail of another. The blob does not
    // record a call in flight, so the decoder cannot know whether the
    // restored moment falls inside one: it starts lost (loseStep), prints
    // nothing while the bytes may be the tail of a call it never saw, and
    // prints again from the call after the first one that fits whole. Only
    // the trace sees this; nothing the guest reads depends on the decoder.
    proto_.loseStep();
    const uint8_t flags = *p++;
    booting_     = (flags & 1) != 0;
    toZ80Full_   = (flags & 2) != 0;
    fromZ80Full_ = (flags & 4) != 0;
    toZ80_   = *p++;
    fromZ80_ = *p++;

    z80_.setState(pom2::readZ80State(p));
    p += pom2::kZ80StateBlobBytes;
    ++p;                                       // the replay count, read above
    fetched_.assign(p, p + n);
    fetchPos_ = 0;
    stalled_ = false;
    p += n;
    std::memcpy(ram_.data(), p, ram_.size());
}

void SoftCardIICard::appendReplayPacing(std::vector<uint8_t>& out) const
{
    pom2::putReplayPacing(out, kMagic, { pom2::pacingBits(tOwed_) });
}

void SoftCardIICard::loadReplayPacing(const uint8_t* data, std::size_t len)
{
    uint64_t owed = 0;
    if (!pom2::getReplayPacing(data, len, kMagic, &owed, 1)) return;
    if (std::isfinite(pom2::pacingValue(owed))) tOwed_ = pom2::pacingValue(owed);
}

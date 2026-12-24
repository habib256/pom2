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

#include "SamCard.h"

#include "M6502.h"

#include <algorithm>

namespace pom2 {

namespace {
// The MEGA Audio four-DAC blob: magic, version, the four latches.
constexpr uint8_t kMagic[4] = { 'S', 'A', 'M', '4' };
constexpr uint8_t kVersion  = 1;
constexpr std::size_t kBlobBytes = 4 + 1 + SamCard::kMaxDacs;

uint64_t busNow(const uint64_t* bus) { return bus ? *bus : 0; }
}

SamCard::SamCard(int, Variant variant)
    : variant_(variant)
{
    for (auto& d : dacs_) d.setVolume(1.0f);
}

int SamCard::dacFor(uint8_t low4) const
{
    // [A] No address line reaches the board (SamCard.h): one DAC everywhere.
    if (variant_ == Variant::Sam) return 0;
    // [B] MEGA Audio User's Guide v0.01 p. 7: four DACs "independently
    // assigned to C0X0..C0X3". $C0n4-$C0nF: the guide is silent and the
    // programmer's reference is "by request"; [D] the Drum8 author's
    // AppleWin fork @ d69d7832 mirrors them by A0-A1 (`addr & 0x3`), so a
    // program written for a real S.A.M., which may store to any $C0nX,
    // still reaches a DAC. [F] on the card (SamCard.h says what settles it).
    return low4 & 0x03;
}

void SamCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    const uint64_t* bus = busCycleCounter();
    const uint64_t now = busNow(bus) +
        (cpu_ ? static_cast<uint64_t>(cpu_->getCurrentInstructionCycles()) : 0);
    const int i = dacFor(low4);
    codes_[i] = v;
    dacs_[i].write(timeline_.stamp(now), v);
}

uint8_t SamCard::deviceSelectRead(uint8_t low4)
{
    const uint8_t bus = openBus();
    if (variant_ == Variant::Sam) deviceSelectWrite(low4, bus);
    return bus;
}

void SamCard::onTimeJump()
{
    for (int i = 0; i < dacCount(); ++i) {
        // The original S.A.M. keeps its audio-only contract (its next write
        // supplies the level); the four-DAC card holds its restored latches.
        if (variant_ == Variant::MegaAudio) dacs_[i].resetHolding(codes_[i]);
        else                                dacs_[i].reset();
    }
    timeline_.onTimeJump(busNow(busCycleCounter()));
}

void SamCard::setCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    const double replay = timeline_.setCpuClock(hz, busNow(busCycleCounter()));
    for (auto& d : dacs_) d.setCpuClock(replay);
}

void SamCard::setMachineCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    const double replay = timeline_.setMachineCpuClock(hz, busNow(busCycleCounter()));
    for (auto& d : dacs_) d.setCpuClock(replay);
}

void SamCard::setStandardClock(double hz)
{
    if (!(hz > 0.0)) return;
    const double replay = timeline_.setStandardClock(hz, busNow(busCycleCounter()));
    for (auto& d : dacs_) d.setCpuClock(replay);
}

void SamCard::setSampleRate(uint32_t hz)
{
    for (auto& d : dacs_) d.setSampleRate(hz);
}

void SamCard::setVolume(float v)
{
    if (variant_ == Variant::MegaAudio) quad_.setVolume(v);
    else                                dacs_[0].setVolume(v);
}

float SamCard::getVolume() const
{
    return variant_ == Variant::MegaAudio ? quad_.getVolume() : dacs_[0].getVolume();
}

void SamCard::setMuted(bool m)
{
    if (variant_ == Variant::MegaAudio) quad_.setMuted(m);
    else                                dacs_[0].setMuted(m);
}

bool SamCard::isMuted() const
{
    return variant_ == Variant::MegaAudio ? quad_.isMuted() : dacs_[0].isMuted();
}

// The original S.A.M. writes nothing (its documented audio-only contract,
// docs/session-format.md); the four-DAC card saves its four latches.
void SamCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    if (variant_ != Variant::MegaAudio) return;
    out.insert(out.end(), std::begin(kMagic), std::end(kMagic));
    out.push_back(kVersion);
    out.insert(out.end(), std::begin(codes_), std::end(codes_));
}

void SamCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    // All or nothing: a foreign, truncated or other-variant blob leaves the
    // card exactly as it was (card_snapshot_contract P2/P3).
    if (variant_ != Variant::MegaAudio || !data || len < kBlobBytes) return;
    if (!std::equal(std::begin(kMagic), std::end(kMagic), data) || data[4] != kVersion) return;
    std::copy(data + 5, data + kBlobBytes, std::begin(codes_));
    for (int i = 0; i < kMaxDacs; ++i) dacs_[i].resetHolding(codes_[i]);
}

// ── The four DACs summed into one source ────────────────────────────────

SamCard::QuadSource::QuadSource(SamCard& owner) : owner_(owner) {}

void SamCard::QuadSource::setSampleRate(uint32_t hz) { owner_.setSampleRate(hz); }

void SamCard::QuadSource::setVolume(float v)
{
    volume_.store(std::clamp(v, 0.0f, 2.0f), std::memory_order_relaxed);
}

bool SamCard::QuadSource::fillAudioBufferStereo(float* left, float* right, int frameCount)
{
    // Fixed chunks on the stack: no allocation on the realtime thread.
    constexpr int kChunk = 256;
    float scratch[kMaxDacs][kChunk];
    Dac8Audio* dacs[kMaxDacs];
    float* outs[kMaxDacs];
    for (int i = 0; i < kMaxDacs; ++i) { dacs[i] = &owner_.dacs_[i]; outs[i] = scratch[i]; }
    const float vol = muted_.load(std::memory_order_relaxed)
                          ? 0.0f : volume_.load(std::memory_order_relaxed);
    for (int done = 0; done < frameCount; ) {
        const int n = std::min(kChunk, frameCount - done);
        float* l = left + done;
        float* r = right + done;
        std::fill(l, l + n, 0.0f);
        std::fill(r, r + n, 0.0f);
        // One replay position for the four: each DAC anchoring on its own
        // first write replayed one bus cycle up to a frame apart on the two
        // sides (bug hunt 2026-12-17).
        Dac8Audio::fillTogether(dacs, outs, kMaxDacs, n, clock_);
        for (int i = 0; i < kMaxDacs; ++i) {
            float* side = (i & 1) ? r : l;              // L / R / L / R
            for (int k = 0; k < n; ++k) side[k] += scratch[i][k];
        }
        for (int k = 0; k < n; ++k) { l[k] *= vol; r[k] *= vol; }
        done += n;
    }
    return true;
}

void SamCard::QuadSource::fillAudioBuffer(float* output, int frameCount)
{
    constexpr int kChunk = 256;
    float l[kChunk], r[kChunk];
    for (int done = 0; done < frameCount; ) {
        const int n = std::min(kChunk, frameCount - done);
        fillAudioBufferStereo(l, r, n);
        for (int k = 0; k < n; ++k) output[done + k] = l[k] + r[k];
        done += n;
    }
}

} // namespace pom2

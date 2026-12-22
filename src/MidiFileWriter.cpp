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

// Standard MIDI File recording — see MidiFileWriter.h.

#include "MidiFileWriter.h"

#include "AtomicFileReplace.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cmath>

namespace pom2 {

namespace {
// [B] Standard MIDI Files 1.0, Variable-Length Quantities: four groups of seven bits.
constexpr uint32_t kMaxVarLen = 0x0FFFFFFF;
constexpr uint32_t kTrackOverhead = 11;  // tempo and end-of-track events

unsigned varLenSize(uint32_t value)
{
    unsigned size = 1;
    while (value >>= 7) ++size;
    return size;
}
}

void MidiFileWriter::start(uint64_t startCycle, double cpuHz)
{
    recording_ = true;
    startCycle_ = startCycle;
    if (cpuHz > 0.0 && std::isfinite(cpuHz)) cpuHz_ = cpuHz;
    baseTick_ = 0;
    lastTick_ = 0;
    track_.clear();
    events_ = 0;
}

long double MidiFileWriter::tickAt(uint64_t stamp) const
{
    const uint64_t elapsed = stamp > startCycle_ ? stamp - startCycle_ : 0;
    const long double ticks = static_cast<long double>(elapsed) * kTicksPerSecond / cpuHz_;
    return std::max(lastTick_, baseTick_ + ticks);
}

void MidiFileWriter::rebase(uint64_t oldStamp, uint64_t newStamp, double cpuHz)
{
    if (!recording_) return;
    baseTick_ = tickAt(oldStamp);    // on the old count, at the old clock
    startCycle_ = newStamp;
    if (cpuHz > 0.0 && std::isfinite(cpuHz)) cpuHz_ = cpuHz;
}

void MidiFileWriter::discard()
{
    recording_ = false;
    track_.clear();
    events_ = 0;
}

void MidiFileWriter::putVarLen(uint32_t v)
{
    uint8_t buf[5];
    int n = 0;
    buf[n++] = uint8_t(v & 0x7F);
    while (v >>= 7) buf[n++] = uint8_t(0x80 | (v & 0x7F));
    while (n) track_.push_back(buf[--n]);
}

bool MidiFileWriter::isRecordable(const MidiMessage& m)
{
    if (m.bytes.empty()) return false;
    const uint8_t status = m.bytes.front();
    auto dataEnd = m.bytes.end();
    if (status == 0xF0) {
        if (m.bytes.size() < 2 || m.bytes.size() - 1 > kMaxVarLen || m.bytes.back() != 0xF7)
            return false;
        --dataEnd;
    } else if (status < 0x80 || status >= 0xF0 ||
               m.bytes.size() != 1u + MidiMessageAssembler::dataBytesFor(status)) {
        return false;
    }
    return std::all_of(m.bytes.begin() + 1, dataEnd, [](uint8_t b) { return b < 0x80; });
}

void MidiFileWriter::add(const MidiMessage& m)
{
    if (!recording_ || !isRecordable(m)) return;
    // Absolute ticks from the start (or the last rebase), rounded once:
    // deltas never drift.
    const long double tick = tickAt(m.cycle);
    const long double rounded = std::round(tick);
    if (rounded >= std::ldexp(1.0L, 64)) return;
    const uint64_t delta = static_cast<uint64_t>(rounded) - static_cast<uint64_t>(std::round(lastTick_));
    const uint64_t padding = delta == 0 ? 0 : (delta - 1) / kMaxVarLen;
    const auto remainder = static_cast<uint32_t>(delta - padding * kMaxVarLen);
    const bool sysEx = m.bytes.front() == 0xF0;
    const auto dataBytes = static_cast<uint32_t>(m.bytes.size() - 1);
    const uint64_t added = padding * 7 + varLenSize(remainder) + m.bytes.size() +
                           (sysEx ? varLenSize(dataBytes) : 0);
    if (added > UINT32_MAX - kTrackOverhead - track_.size()) return;

    // SMF deltas have four bytes at most. Empty text events extend the
    // silence without sending anything to the synth or changing the tempo.
    for (uint64_t i = 0; i < padding; ++i) {
        putVarLen(kMaxVarLen);
        track_.insert(track_.end(), {0xFF, 0x01, 0x00});
    }
    putVarLen(remainder);
    lastTick_ = tick;
    if (sysEx) {
        track_.push_back(0xF0);
        putVarLen(dataBytes);
        track_.insert(track_.end(), m.bytes.begin() + 1, m.bytes.end());
    } else {
        track_.insert(track_.end(), m.bytes.begin(), m.bytes.end());
    }
    ++events_;
}

std::vector<uint8_t> MidiFileWriter::bytes() const
{
    std::vector<uint8_t> trk = {
        0x00, 0xFF, 0x51, 0x03,
        uint8_t(kMicrosPerQuarter >> 16), uint8_t(kMicrosPerQuarter >> 8), uint8_t(kMicrosPerQuarter),
    };
    trk.insert(trk.end(), track_.begin(), track_.end());
    trk.insert(trk.end(), { 0x00, 0xFF, 0x2F, 0x00 });
    std::vector<uint8_t> f = {
        'M', 'T', 'h', 'd', 0, 0, 0, 6,
        0, 0,                                            // format 0
        0, 1,                                            // one track
        uint8_t(kTicksPerQuarter >> 8), uint8_t(kTicksPerQuarter & 0xFF),
        'M', 'T', 'r', 'k',
        uint8_t(trk.size() >> 24), uint8_t(trk.size() >> 16), uint8_t(trk.size() >> 8), uint8_t(trk.size()),
    };
    f.insert(f.end(), trk.begin(), trk.end());
    return f;
}

bool MidiFileWriter::finish(const std::filesystem::path& path, std::string& error,
                            bool replaceExisting, bool* nameTaken)
{
    if (nameTaken) *nameTaken = false;
    const std::vector<uint8_t> data = bytes();
    std::error_code ec;
    if (!writeFileAtomic(path, data.data(), data.size(), ec, replaceExisting)) {
        // A refused name reads as file_exists on POSIX and with MSVC; the
        // name being there now covers a runtime that maps the Windows code
        // to something else.
        std::error_code probe;
        if (nameTaken && !replaceExisting &&
            (ec == std::errc::file_exists ||
             std::filesystem::exists(std::filesystem::symlink_status(path, probe))))
            *nameTaken = true;
        error = "cannot write " + pom2::utf8(path) + ": " + ec.message();
        return false;   // still recording: the caller may try another place
    }
    recording_ = false;
    error.clear();
    return true;
}

} // namespace pom2

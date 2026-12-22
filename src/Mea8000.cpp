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

// The reference is included only here: public SDK headers stay self-contained.
#include "Mea8000.h"
#include "ByteIO.h"
#include "../third_party/porteparole-mea8000/src/Mea8000.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace pom2 {
struct Mea8000::Impl { ::Mea8000 core; };
Mea8000::Mea8000() : impl_(std::make_unique<Impl>()) {}
Mea8000::~Mea8000() = default;
Mea8000::Mea8000(const Mea8000& other) : impl_(std::make_unique<Impl>(*other.impl_)) {}
Mea8000& Mea8000::operator=(const Mea8000& other) { *impl_ = *other.impl_; return *this; }
void Mea8000::reset() { impl_->core.Reset(); }
bool Mea8000::writeData(uint8_t value) { return impl_->core.WriteData(value); }
void Mea8000::writeCommand(uint8_t value) { impl_->core.WriteCommand(value); }
uint8_t Mea8000::status() const { return impl_->core.ReadStatus(); }
bool Mea8000::running() const { return impl_->core.Active(); }
Mea8000::State Mea8000::state() const { return static_cast<State>(impl_->core.GetMode()); }
void Mea8000::advanceClocks(uint64_t clocks, std::vector<int16_t>* output)
{
    impl_->core.AdvanceClocks(clocks, output);
}
void Mea8000::appendSnapshot(std::vector<uint8_t>& out) const
{
    static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
    out.insert(out.end(), {'M', 'E', 'A', 2});
    for (double value : impl_->core.SaveState()) {
        uint64_t bits; std::memcpy(&bits, &value, 8);
        byteio::putU64(out, bits);
    }
}
bool Mea8000::loadSnapshot(const uint8_t* data, std::size_t size)
{
    if (!data || size != kSnapshotBytes || data[0] != 'M' || data[1] != 'E' ||
        data[2] != 'A' || data[3] != 2) return false;
    byteio::Reader r(data, size); r.pos = 4;
    std::vector<double> values;
    while (r.has(8)) {
        uint64_t bits = r.u64(); double value; std::memcpy(&value, &bits, 8);
        // Bound corrupted filter histories as well as rejecting NaN/Inf.
        if (!std::isfinite(value) || std::abs(value) > 1e12) return false;
        values.push_back(value);
    }
    // Emscripten builds do not enable C++ exception catching. Validate
    // EVERY integer field before the reference's throwing LoadState, so a
    // malformed browser session is rejected instead of aborting the module.
    for (std::size_t i = 0; i < 15; ++i) {
        const double max = i < 8 ? 4294967295.0 : (i < 11 ? 1.0 : 255.0);
        if (values[i] < 0 || values[i] > max || values[i] != std::floor(values[i])) return false;
    }
    if (values[0] > 3 || values[3] > 4 || values[4] >= 480 ||
        values[5] >= kClockHz || values[6] > 12 || values[2] > 512 ||
        (values[0] >= 2 && (values[2] < 64 || values[1] >= values[2]))) return false;
    // Enforce reachable parameter ranges before the reference's own validation.
    if (values[15] < 0 || values[15] > 510 || values[16] < 0 || values[16] > 510 ||
        values[17] < 0 || values[17] > 1 || values[18] < 0 || values[18] > 1 ||
        values[19] < 0 || values[19] >= 1) return false;
    if (values[0] == 1 && values[3] >= 4) return false;
    if (values[2] == 0) {
        // Before the first DecodeFrame only pitch and input bytes can change.
        if (values[1] != 0 || std::any_of(values.begin() + 17, values.end(),
                                          [](double v) { return v != 0; })) return false;
    } else {
        if ((values[2] != 64 && values[2] != 128 && values[2] != 256 && values[2] != 512) ||
            values[1] > values[2]) return false;
        // Current and previous endpoints come straight from DecodeFrame.
        static constexpr int fm1[] = {150,162,174,188,202,217,233,250,267,286,305,325,346,368,391,415,
            440,466,494,523,554,587,622,659,698,740,784,830,880,932,988,1047};
        // FM2 code 16: [B] Ediciel Porte Parole manual Annexe 6 = 1110 Hz (as
        // the vendored core); [D] MAME mea8000.cpp:77 @ mame0289 = 1100.
        // Neither the Mullard (12/81) nor the Signetics (9/85) data sheet
        // tabulates the formants. [F] Settled by: Philips Technical
        // Publication 101, or a real MEA8000 on FM2 code 16.
        static constexpr int fm2[] = {440,466,494,523,554,587,622,659,698,740,784,830,880,932,988,1047,
            1110,1179,1254,1337,1428,1528,1639,1761,1897,2047,2214,2400,2609,2842,3105,3400};
        static constexpr int fm3[] = {1179,1337,1528,1761,2047,2400,2842,3400};
        static constexpr int bw[] = {726,309,125,50};
        static constexpr double amp[] = {0,.008,.011,.016,.022,.031,.044,.062,.088,.125,.177,.250,.354,.500,.707,1};
        auto contains = [](const auto& table, double v) {
            return std::find(std::begin(table), std::end(table), v) != std::end(table);
        };
        for (int base : {21, 25})
            if (!contains(fm1, values[base]) || !contains(fm2, values[base+1]) ||
                !contains(fm3, values[base+2]) || values[base+3] != 3500) return false;
        for (int i = 29; i < 37; ++i) if (!contains(bw, values[i])) return false;
        if (!contains(amp, values[17]) || !contains(amp, values[18])) return false;
        // Numerical safety ceiling for the resonator and output delay lines.
        for (size_t i = 37; i < values.size(); ++i)
            if (std::abs(values[i]) > 1e8) return false;
        if (values[20] != 0 && (values[0] < 2 || values[20] != values[40] * 0.2)) return false;
    }
    try { impl_->core.LoadState(values); }
    catch (const std::runtime_error&) { return false; }
    return true;
}
} // namespace pom2

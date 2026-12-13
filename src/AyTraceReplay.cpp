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

#include "AyTraceReplay.h"
#include "AyPsgSynth.h"

#include <algorithm>
#include <cmath>

namespace pom2::aymusic {
namespace {

template<bool is8913>
TraceVoice replay(const Capture& trace, int chip, uint32_t rate, bool filtered)
{
    TraceVoice out;
    uint8_t regs[16];
    std::copy_n(trace.initial[chip], 16, regs);
    ay::ChipSynthState synth;
    ay::applyEnvShape(synth, regs, is8913 ? ay::Voicing::Ay8913 : ay::Voicing::Ay8910);
    ay::DcBlocker filter;
    filter.setRate(rate);
    const auto duration = static_cast<uint32_t>(trace.endCycle - trace.startCycle);
    const double cyclesPerSample = trace.busHz / rate;
    out.audio.reserve(static_cast<std::size_t>(std::ceil(duration / cyclesPerSample)));
    uint32_t cycle = 0, tick = 8;
    std::size_t event = 0;
    while (event < trace.writes.size() && trace.writes[event].cycle < trace.startCycle) ++event;
    double sum = 0;
    while (cycle < duration) {
        if (cycle == tick) {
            ay::stepTickImpl<is8913>(synth, regs);
            tick += 8;
        }
        while (event < trace.writes.size() && trace.writes[event].cycle <= trace.startCycle + cycle) {
            const auto& w = trace.writes[event++];
            if (w.chip != chip) continue;
            if (w.reg == kResetReg) {
                std::fill_n(regs, 14, 0);
                synth.resetGenerators();
                tick = cycle + 8;
            } else if (w.reg < 16) {
                regs[w.reg] = w.val;
                if (w.reg == 13) synth.envRetrigger = true;
            }
            ay::applyEnvShape(synth, regs, is8913 ? ay::Voicing::Ay8913 : ay::Voicing::Ay8910);
        }
        const auto level = static_cast<uint8_t>(synth.envStep ^ synth.envAttack);
        if (out.envelope.empty() || out.envelope.back().level != level)
            out.envelope.push_back({cycle, level});
        uint32_t next = std::min(tick, duration);
        if (event < trace.writes.size())
            next = static_cast<uint32_t>(std::min<uint64_t>(next, trace.writes[event].cycle - trace.startCycle));
        const float amplitude = ay::chipLevel(synth, regs) / 3.f;
        double pos = cycle;
        double edge = (out.audio.size() + 1) * cyclesPerSample;
        while (edge <= next) {
            sum += (edge - pos) * amplitude;
            const auto sample = static_cast<float>(sum / cyclesPerSample);
            out.audio.push_back(filtered ? filter.process(sample) : sample);
            sum = 0;
            pos = edge;
            edge = (out.audio.size() + 1) * cyclesPerSample;
        }
        sum += (next - pos) * amplitude;
        cycle = next;
    }
    return out;
}
} // namespace

TraceReplay replayTrace(const Capture& trace, int chip, uint32_t rate, bool filtered)
{
    TraceReplay out;
    if (chip < 0 || chip > 1 || chip >= trace.chips || rate == 0 || rate > 384000 ||
        !(trace.busHz > 0 && trace.busHz <= 4000000) || trace.endCycle <= trace.startCycle ||
        trace.endCycle - trace.startCycle > 3 * trace.busHz + 1) return out;
    out.rate = rate;
    out.voices[0] = replay<false>(trace, chip, rate, filtered);
    out.voices[1] = replay<true>(trace, chip, rate, filtered);
    for (const auto& w : trace.writes)
        if (w.chip == chip && w.cycle >= trace.startCycle && w.cycle < trace.endCycle &&
            ((w.reg >= 11 && w.reg <= 13) || w.reg == kResetReg))
            out.envelopeWrites.push_back(w);
    return out;
}
} // namespace pom2::aymusic

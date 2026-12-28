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

// HostPacing — the speed menu's factor k, and the one law every sound
// source obeys under it (owner's ruling, 2026-11-30: "at x2 it is the time
// of POM2's WHOLE universe that speeds up ... and that holds for every
// card").
//
// The speed menu (x2, x4, x8), `--speed`, slow motion (50 % ... 0.1 %), MAX and
// PAUSE are HOST PACING: they change how many emulated seconds pass per host
// second (none, paused), nothing else, and the guest cannot tell — the same
// program reaches the same state after the same emulated cycles at any
// pacing (`pacing_invisible`). So what one hears under
// pacing k is the x1 machine played k times faster — a tape played fast:
// every source k times faster in tempo AND k times higher in pitch. An
// ACCELERATOR (Zip Chip, FASTChip, TransWarp, the //c Plus's 4x) is the
// opposite case: machine state, only the 6502 runs faster, and the sound
// chips keep their real rate.
//
// One mechanism. Every source renders in EMULATED time — its chip clocked by
// the machine's own crystal (the bus clock, a card's quartz), its events
// stamped in emulated cycles — and k enters only where emulated time becomes
// host samples: a replay cursor advances k emulated sample periods per host
// sample, which is the same thing as rendering the emulated signal at a host
// rate of `hostRate / k` (`pacedRenderRate`). Nothing stored in a card's
// state or a session record depends on k.
//
// Where k lives. EmulationController's clock fan-out hands every card two
// clocks (EmulationController_Clock.cpp, applyClockLocked): `setCpuClock`,
// the PACED clock (standard x pacing x accelerator), and
// `setMachineCpuClock`, the MACHINE clock (standard x accelerator). k is
// their ratio, through `hostPacing` below and nowhere else; the controller
// hands the devices it owns (the drive sounds, the cassette deck, the
// printer's noise through its MachineTimeDevice) the same ratio. At x1
// and under MAX (or past kHostPacingSoundCeiling) the two clocks are ONE number, so k is exactly 1.0 and
// every source is bit for bit what it was: MAX is uncapped, k is unknown
// there, and each source plays at x1 and drops what the host cannot play in
// time (its own backlog rule). Those pieces are not heard: the mix silences
// the machine there (AudioDevice::setMachineMuted, 2026-12-28). The disk turbo never reaches the clocks at
// all (applyAcceleratorClock reads the speed menu's base budget, not the
// turbo's override): under it k stays the speed menu's, and each source
// drops the excess the same way. Those two are the audible departures from
// the law; the guest cannot tell either. Paused, the audio bus is suspended
// and nothing is rendered.
//
// What stays in HOST time, on purpose: the DC blockers (the host's output
// coupling — in emulated time slow motion would hold a level for minutes),
// the mute / volume ramps, the backlog leads and the level meters.

#ifndef POM2_HOST_PACING_H
#define POM2_HOST_PACING_H

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pom2 {

/// Keep the same host pacing when moving between PAL and NTSC. MAX has a
/// fixed work budget, independent of the video standard. The result never
/// passes `ceiling` — callers pass POM2_MAX_CYCLES_PER_FRAME (CpuClock.h, a
/// layer above this header): 2 000 000 a frame on NTSC is 2 381 679 on PAL,
/// and the worker's park guarantee relies on that ceiling (a session rebuild
/// set it unclamped until the bug hunt of 2026-12-09).
inline int rescalePacingBudget(int budget, int fromFrame, int toFrame, int ceiling)
{
    if (budget <= 0 || fromFrame <= 0 || budget == fromFrame) return toFrame;
    if (budget == 1'000'000 || fromFrame == toFrame) return std::min(budget, ceiling);
    const double scaled = static_cast<double>(budget) / fromFrame * toFrame;
    return std::min(ceiling, std::max(1, static_cast<int>(scaled + 0.5)));
}

/// The pacing above which the sound sources stop following the law and are
/// handled as under MAX: k is 1.0 for them, each plays at x1 and drops what
/// the host cannot play in time. `--speed` and the AI `/speed` accept a
/// budget of up to 2 000 000 cycles a frame (k ~ 100 PAL, ~ 117 NTSC), and
/// rendering emulated time costs k times the work — 30 M generator ticks a
/// second for one Mockingboard, the SSI263 some 2 500 steps a host sample
/// UNDER its card mutex, which the CPU's own accesses wait for — for tones
/// that are far above hearing by then. Owner's decision, 2026-12-03 (bug
/// hunt of that day). The guest cannot tell: its timers count the machine
/// clock. The speed menu's own steps are all below it.
inline constexpr double kHostPacingSoundCeiling = 16.0;

/// A frame budget that reaches the clocks as x1: the MAX bucket (1 000 000),
/// or one past the ceiling above. The ONE test the controller's clock
/// derivations share.
inline bool budgetIsUnpaced(int requestedBase, int cyclesPerFrame)
{
    return requestedBase == 1'000'000 ||
           static_cast<double>(requestedBase) > kHostPacingSoundCeiling * cyclesPerFrame;
}

/// k: emulated seconds per host second, from the two clocks a card is
/// handed. 1.0 when either is unknown (a hand-built card, the SDK), and
/// EXACTLY 1.0 when the two are one number (x/x is 1 in IEEE arithmetic).
inline double hostPacing(double pacedHz, double machineHz)
{
    if (!(pacedHz > 0.0) || !(machineHz > 0.0) ||
        !std::isfinite(pacedHz) || !std::isfinite(machineHz)) return 1.0;
    return pacedHz / machineHz;
}

/// The host rate a source renders EMULATED time at so that one host second
/// plays k emulated seconds: `hostRate / k`. `hostRate` itself, bit for bit,
/// at k == 1. Clamped to [1, 2^31] (0.1 % slow motion on a 192 kHz device is
/// 1.9e8; a hand-typed budget of one cycle a frame, 3.3e9).
inline uint32_t pacedRenderRate(uint32_t hostRate, double k)
{
    if (k == 1.0 || !(k > 0.0) || !std::isfinite(k)) return hostRate;
    const double r = static_cast<double>(hostRate) / k;
    if (r < 1.0) return 1;
    if (r > 2147483648.0) return 2147483648u;
    return static_cast<uint32_t>(r + 0.5);
}

} // namespace pom2

#endif // POM2_HOST_PACING_H

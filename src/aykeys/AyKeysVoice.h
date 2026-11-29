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

// AyKeysVoice — the AY Keyboard's instrument and the pitch arithmetic both
// the keyboard and the register display use. Pure, header-only.
//
// ─── Pitch ───────────────────────────────────────────────────────────────
//
// [B] GI AY-3-8910 data sheet (1982 Data Catalog p. 5-21): a channel's tone
// is the input clock divided by 16, then by the 12-bit tone period, so
//     f = clock / (16 * TP)        TP = round(clock / (16 * f)), 1..4095.
// The same clock/16 base drives the noise (5-bit period) and, through a /256
// overall, the envelope (16-bit period): one envelope step every 16 * EP
// clocks, 16 steps a cycle. AyPsgSynth.h models exactly that.
//
// Notes are numbered 0-95 from C0: note n is MIDI n + 12, A4 (440 Hz,
// [B] ISO 16) is note 57. Equal temperament.
//
// ─── Mockingboard rescaling ──────────────────────────────────────────────
//
// A tune's periods are for the clock it was written for (a Spectrum AY at
// ~1.7734 MHz, an Atari ST at 2 MHz); a Mockingboard's AY runs at the Apple
// bus clock (~1.0227 MHz NTSC, ~1.0156 MHz PAL — CpuClock.h, SlotBusClock.h),
// so the same values sound 0.58x as high. `rescalePeriod` multiplies a period
// by chipClock / tuneClock, rounded — which is what an Apple II player has to
// do with its note tables. What CANNOT be rescaled exactly:
//   * rounding — a period is an integer; small periods (high notes) carry
//     the largest relative error: TP 3 -> 1.73 -> 2 is 15 % (2.5 semitones)
//     off, TP 30 -> 17.3 -> 17 under 2 %, a mid-range TP 300 under 0.1 %;
//   * the floor — nothing goes below period 1: a tune's top notes, and its
//     noise at periods 1-2, cannot reach their pitch on the slower clock;
//   * noise — 5 bits: the 31 rescaled values collapse onto 18 distinct ones;
//   * envelope against tone — a "buzzer" sound ties the envelope period to a
//     tone period (EP = TP/16 or similar); the two are rounded separately,
//     so the ratio drifts and the buzz beats against the tone it was tuned to.
// [C] An Apple II PT3 player does a cruder version of the same: Vince
// Weaver's pt3_lib (dos33fsprogs music/pt3_lib/pt3_lib_core.s @ aa67034e,
// "Convert from 1.77MHz to 1MHz by multiplying by 9/16") multiplies tone,
// noise and envelope periods by 9/16 = 0.5625 and TRUNCATES. The exact
// ratio is 0.5767 on NTSC and 0.5727 on PAL, so that player plays its tunes
// about 2.5 % (43 cents) sharp on NTSC, 1.8 % (31 cents) on PAL. POM2's
// "as on a Mockingboard" uses the exact ratio: it answers "what would this
// tune sound like on a Mockingboard", not "what does pt3_lib play".

#ifndef AYKEYS_AY_KEYS_VOICE_H
#define AYKEYS_AY_KEYS_VOICE_H

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace aykeys {

inline constexpr int kNoteCount = 96;     // C0..B7
inline constexpr int kNoteA4    = 57;

inline double noteFrequency(int note)
{
    return 440.0 * std::pow(2.0, (note - kNoteA4) / 12.0);
}

/// Tone period for `note` at `clockHz`, rounded, clamped to 1..4095.
inline uint16_t periodForNote(int note, double clockHz)
{
    const double p = clockHz / (16.0 * noteFrequency(note));
    return static_cast<uint16_t>(std::clamp<long>(std::lround(p), 1, 4095));
}

/// The (fractional) note a tone period sounds at `clockHz`; period 0 plays
/// as 1 on the chip (AyPsgSynth.h, MAME's clamp). Below 0 or past 95 when
/// the pitch is off the 8-octave keyboard.
inline double noteForPeriod(int period, double clockHz)
{
    if (period < 1) period = 1;
    const double f = clockHz / (16.0 * period);
    return kNoteA4 + 12.0 * std::log2(f / 440.0);
}

/// A period written for `fromHz`, re-expressed for a chip at `toHz` (see the
/// header for what this cannot do exactly). `maxPeriod` is the register's
/// range: 4095 tone, 31 noise, 65535 envelope. A period of 0 stays 0 (the
/// chip treats it as its own special case either way).
inline int rescalePeriod(int period, double fromHz, double toHz, int maxPeriod)
{
    if (period <= 0 || fromHz <= 0.0 || toHz <= 0.0) return period;
    const long p = std::lround(period * toHz / fromHz);
    return static_cast<int>(std::clamp<long>(p, 1, maxPeriod));
}

/// The keyboard's instrument: what a key press writes to the keyboard's own
/// AY. One channel, monophonic, last key wins.
struct Instrument {
    int  channel    = 0;      // 0 A, 1 B, 2 C
    bool tone       = true;
    bool noise      = false;
    int  noisePeriod = 8;     // R6, 0-31
    int  volume     = 13;     // 0-15, used when !envelope
    bool envelope   = false;  // amplitude from the envelope (M bit)
    int  envShape   = 14;     // R13, 0-15 (14 = triangle /\/\)
    int  envPeriod  = 400;    // R11/R12, 0-65535
};

/// The registers a note-on writes for `inst` at `clockHz`, into `regs`
/// (R0-R13). Returns true when R13 must be WRITTEN (every note-on with the
/// envelope restarts it, as a real driver's write of R13 does).
inline bool noteOnRegisters(const Instrument& inst, int note, double clockHz, uint8_t regs[14])
{
    const int ch = std::clamp(inst.channel, 0, 2);
    const uint16_t tp = periodForNote(std::clamp(note, 0, kNoteCount - 1), clockHz);
    regs[ch * 2]     = static_cast<uint8_t>(tp & 0xFF);
    regs[ch * 2 + 1] = static_cast<uint8_t>(tp >> 8);
    regs[6] = static_cast<uint8_t>(std::clamp(inst.noisePeriod, 0, 31));
    // R7 is ACTIVE LOW: bit ch = tone off, bit ch+3 = noise off. Only this
    // channel's bits change; the others keep whatever they hold.
    uint8_t mix = regs[7];
    mix = static_cast<uint8_t>(inst.tone  ? (mix & ~(1u << ch))       : (mix | (1u << ch)));
    mix = static_cast<uint8_t>(inst.noise ? (mix & ~(1u << (ch + 3))) : (mix | (1u << (ch + 3))));
    regs[7] = static_cast<uint8_t>(mix | 0xC0);     // I/O ports as inputs, as drivers leave them
    regs[8 + ch] = inst.envelope ? uint8_t{0x10}
                                 : static_cast<uint8_t>(std::clamp(inst.volume, 0, 15));
    const int ep = std::clamp(inst.envPeriod, 0, 65535);
    regs[11] = static_cast<uint8_t>(ep & 0xFF);
    regs[12] = static_cast<uint8_t>(ep >> 8);
    regs[13] = static_cast<uint8_t>(inst.envShape & 0x0F);
    return inst.envelope;
}

/// Note-off: the channel's amplitude to 0 (its period is left as it was,
/// so the release is a clean stop, not a pitch jump).
inline void noteOffRegisters(const Instrument& inst, uint8_t regs[14])
{
    regs[8 + std::clamp(inst.channel, 0, 2)] = 0;
}

}  // namespace aykeys

#endif  // AYKEYS_AY_KEYS_VOICE_H

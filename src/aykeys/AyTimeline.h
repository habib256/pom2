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

// AyTimeline — a tune as the AY sees it: register writes stamped on the
// tune's own time base. Every loader in aykeys/ (PT3 player, VGM and YM
// readers) produces one; the audio engine (AyKeysEngine) consumes one.
//
// Why a timeline and not a live player on the audio thread: the loaders are
// fed files from the internet, and the PT3 player is a few hundred lines of
// pointer chasing through them. Rendering the whole tune to register writes
// on the UI thread, once, keeps every byte of that parsing off the audio
// thread — the engine only walks a sorted array — and makes the result
// immutable, so it can be handed across threads without a lock.
//
// Time is in TICKS at `tickRate` per second: 44 100 for a VGM (its sample
// clock), the frame rate for a PT3 (50) or a YM (its header's rate). The
// engine turns a tick into a device sample from the absolute tick, never by
// accumulating a per-frame step, so a 50 Hz tune at 48 kHz (960 samples a
// frame) and a 60 Hz one at 44.1 kHz (735) both play with no drift.

#ifndef AYKEYS_AY_TIMELINE_H
#define AYKEYS_AY_TIMELINE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aykeys {

// ─── The clock a tune was written for ────────────────────────────────────
//
// A register dump means nothing without its clock: f = clock / (16 * TP)
// ([B] GI AY-3-8910 data sheet), so the same periods sound 0.58x as high on
// a Mockingboard as on a Spectrum. Every loader says which clock its tune
// was written for, and WHERE that came from — the file's own header, or a
// convention because the format has no clock field — so the window can show
// it and rescale from it (AyKeysVoice.h).
//
//   * 2 000 000 Hz, the Atari ST's YM2149. [B] Leonard's YM format page
//     (leonard.oxg.free.fr/ymformat.html, YM6 header, offset 22: "YM master
//     clock implementation in Hz .(ex:2000000 for ATARI-ST version, 1773400
//     for ZX-SPECTRUM)"); [B] ST-Sound @ a27c2933, Ym2149Ex.h
//     `#define ATARI_CLOCK 2000000L`, the clock Ymload.cpp gives a YM2!, YM3!
//     and YM3b, which carry none.
//   * 1 773 400 Hz, the ZX Spectrum 128's AY. [B] the same page, same field.
//     A PT3 carries no clock and is assumed to be one (Pt3Player.h grades
//     that, and the Pentagon's 1.75 MHz beside it).
//   * 1 000 000 Hz, the Amstrad CPC. [B] YMFORMAT.TXT's YM5 header table,
//     offset 22: "YM2149 External frequency in Hz (ex:2000000 for ATARI-ST
//     version, 1000000 for AMSTRAD CPC)" — read as Ay_Emul's help quotes it
//     (documentation.help, AY-3-8910/12 emulator, "YM" page), not in the
//     original file. The same help warns that YM2/YM3/YM3b files hold Atari
//     AND Amstrad music with no clock to tell them apart ("Don't forget to set
//     chip frequency to 2 000 000 Hz for Atari and to 1 000 000 Hz for
//     Amstrad while listening YM2, YM3 and YM3b files").

/// The ZX Spectrum 128's AY clock: what a PT3 is assumed to be written for.
inline constexpr double kSpectrumClockHz   = 1773400.0;
/// The Atari ST's YM2149 clock: what a YM2/YM3/YM3b is assumed to be
/// written for, and one of the AY Keyboard's three targets.
inline constexpr double kAtariStClockHz    = 2000000.0;
/// The Amstrad CPC's AY clock (named only, for a YM5/YM6 header that says it).
inline constexpr double kAmstradCpcClockHz = 1000000.0;
/// The highest source clock a tune may declare. Host-side bound, not a chip
/// fact: the fastest of the family runs a few MHz (a YM2149 input 8 MHz,
/// halved by its pin 26), and the synth steps every chip tick per sample, so
/// a header of 4.29 GHz on the "As written" target took 30 times real time on
/// the audio thread (bug hunt 2026-12-09).
inline constexpr double kMaxAyClockHz = 40000000.0;

/// Where a timeline's `clockHz` came from.
enum class ClockSource : uint8_t {
    Header,       // the file states it: YM5/YM6 offset 22, VGM offset $74
    Convention,   // the format has no clock field: assumed (PT3, YM2/YM3/YM3b)
};

/// The machine a clock value belongs to, for display; "" for a value that is
/// no machine POM2 knows (it is still used exactly as the file says).
inline const char* knownClockName(double hz)
{
    if (hz == kAtariStClockHz)    return "Atari ST";
    if (hz == kSpectrumClockHz)   return "ZX Spectrum 128";
    if (hz == kAmstradCpcClockHz) return "Amstrad CPC";
    // [C] Vortex Tracker II options.dfm @ 5be961f6: "1.75 MHz (Pentagon 128K)".
    if (hz == 1750000.0)          return "Pentagon 128";
    // POM2's own VGM / YM export writes the Apple bus clock of the profile
    // (AyMusicExport.h; the two values and their grades are in CpuClock.h).
    if (hz == 1022727.0)          return "Apple II bus, NTSC";
    if (hz == 1015625.0)          return "Apple II bus, PAL";
    return "";
}

/// One register store. `reg` is 0-13 (the I/O ports R14/R15 make no sound
/// and are dropped by the loaders). A store to R13 always restarts the
/// envelope, even with the value it already holds — that is the chip's rule
/// ([D] MAME src/devices/sound/ay8910.cpp:974-993 @ mame0289: every R13
/// write calls envelope_t::set_shape, ay8910.h:243-260, which restarts the
/// step; [B] Leonard's YM6 page: "writing in r13 set the new shape waveform
/// AND reset the envelope"; AyPsgSynth.h follows the same rule), and
/// it is why a frame-based format must say when it did NOT write R13.
struct AyEvent {
    uint32_t tick;
    uint8_t  chip;   // 0 or 1
    uint8_t  reg;    // 0-13
    uint8_t  val;
};

struct AyTimeline {
    std::string format;              // "PT3 3.5", "VGM 1.71", "YM5", ...
    std::string title, author, comment;
    double      clockHz   = kSpectrumClockHz;   // the AY clock the tune was WRITTEN for
    ClockSource clockSource = ClockSource::Convention;
    std::string clockName;               // whose clock that is ("Atari ST"), "" if no known machine's
    std::string clockOrigin;             // where it came from, one phrase for the window
    uint32_t    tickRate  = 50;          // ticks per second
    int         chips     = 1;           // 1 or 2
    std::vector<AyEvent> events;         // sorted by tick, stable within a tick
    uint32_t    lengthTicks = 0;         // end of the tune (>= last event's tick)
    bool        hasLoop     = false;
    uint32_t    loopTick    = 0;
    std::size_t loopEvent   = 0;         // first event at or after loopTick
    /// Things the loader did not play and says so (TurboSound's second chip,
    /// YM special effects, a truncated render...). Shown under the title.
    std::vector<std::string> notes;
};

/// Index of the first event at or after `tick` (events are sorted).
inline std::size_t firstEventAtOrAfter(const AyTimeline& t, uint32_t tick)
{
    std::size_t lo = 0, hi = t.events.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (t.events[mid].tick < tick) lo = mid + 1; else hi = mid;
    }
    return lo;
}

/// Append one frame of a frame-based format (PT3, YM) as register writes at
/// `tick`: R0-R12 where they differ from `prev` — or all of them when `full`,
/// which the first frame and a loop frame must be, so a jump back to one
/// leaves no stale register — then R13 only when the frame wrote it. `prev`
/// is updated.
inline void appendFrame(AyTimeline& out, uint32_t tick, uint8_t chip, const uint8_t regs[14],
                        bool writeR13, uint8_t prev[14], bool full)
{
    for (uint8_t r = 0; r < 13; ++r)
        if (full || regs[r] != prev[r]) out.events.push_back({tick, chip, r, regs[r]});
    if (writeR13) out.events.push_back({tick, chip, 13, regs[13]});
    for (int r = 0; r < 14; ++r) prev[r] = regs[r];
}

}  // namespace aykeys

#endif  // AYKEYS_AY_TIMELINE_H

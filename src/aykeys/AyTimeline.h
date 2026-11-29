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

/// One register store. `reg` is 0-13 (the I/O ports R14/R15 make no sound
/// and are dropped by the loaders). A store to R13 always restarts the
/// envelope, even with the value it already holds — that is the chip's rule
/// ([D] MAME ay8910.h `set_shape`, the same one AyPsgSynth.h follows), and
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
    double      clockHz   = 1773400.0;   // the AY clock the tune was WRITTEN for
    std::string clockName;               // whose clock that is ("Spectrum"), if the format implies one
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

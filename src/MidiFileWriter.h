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

// MidiFileWriter — a recording of what a MIDI OUT sent, as a Standard MIDI
// File (format 0, one track). Timing comes from the messages' emulated time
// stamps, never from the wall clock: a recording made under the speed
// menu's x4, or while the window was frozen, has the tempo the program
// played at, and two runs of one program give the same file.
//
// [B] Standard MIDI Files 1.0 (MMA): MThd (format 0, 1 track, division
// 480 ticks per quarter note), MTrk with variable-length delta times, a Set
// Tempo meta-event (FF 51 03, 500 000 µs per quarter: 960 ticks a second),
// channel messages as sent, SysEx as F0 <length> <data…F7>, End of Track
// (FF 2F 00). Real-time and system common messages have no place in an SMF
// and are left out.

#ifndef POM2_MIDI_FILE_WRITER_H
#define POM2_MIDI_FILE_WRITER_H

#include "MidiMessageAssembler.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace pom2 {

class MidiFileWriter
{
public:
    static constexpr int kTicksPerQuarter = 480;
    static constexpr int kMicrosPerQuarter = 500000;   // 120 bpm
    static constexpr double kTicksPerSecond = 960.0;

    /// Start a recording whose time zero is `startCycle`, the messages'
    /// stamps counting `cpuHz` a second of the machine's time (the Passport
    /// card's bus ticks at the standard's clock: MidiOutputCoordinator).
    void start(uint64_t startCycle, double cpuHz);
    bool recording() const { return recording_; }
    /// Whether a message belongs in a Standard MIDI File.
    static bool isRecordable(const MidiMessage& m);
    void add(const MidiMessage& m);
    /// The stamps start over (the card was rebuilt — Slot Config's Apply, a
    /// profile switch, a session that rebuilt the machine — and a new card
    /// counts from zero): `oldStamp` on the old count is the same instant as
    /// `newStamp` on the new one, which counts `cpuHz` a second. Without it
    /// every later message sat below the start and landed on one tick.
    void rebase(uint64_t oldStamp, uint64_t newStamp, double cpuHz);
    /// Events kept so far (channel messages + SysEx).
    std::size_t events() const { return events_; }

    /// The whole file as bytes (End of Track included).
    std::vector<uint8_t> bytes() const;
    /// Write the file atomically and stop. False with `error` set, and the
    /// take is KEPT, still recording: the whole track lives only here, and a
    /// full disk or a read-only folder used to lose it with the error.
    /// `replaceExisting` false refuses a name that already exists, in the
    /// same filesystem operation that publishes the file (an exists() probe
    /// beforehand lets another process take the name in between); a refusal
    /// for that reason sets `*nameTaken`.
    bool finish(const std::filesystem::path& path, std::string& error,
                bool replaceExisting = true, bool* nameTaken = nullptr);
    void discard();

private:
    void putVarLen(uint32_t v);
    long double tickAt(uint64_t stamp) const;

    bool recording_ = false;
    uint64_t startCycle_ = 0;
    double cpuHz_ = 1022727.0;
    long double baseTick_ = 0;      ///< exact file time at startCycle_, in ticks
    long double lastTick_ = 0;      ///< exact file time of the last encoded event
    std::vector<uint8_t> track_;     ///< events after the tempo, no End of Track
    std::size_t events_ = 0;
};

} // namespace pom2

#endif

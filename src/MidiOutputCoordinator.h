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

// MidiOutputCoordinator — the host side of the Passport MIDI card: takes
// the bytes the card sent (stamped in emulated slot-bus ticks), assembles
// them into messages (MidiMessage::cycle then holds the bus tick), records
// them to a .mid on request, and plays them through a HostMidiPort on their
// own thread, on time.
//
// Timing. The UI thread drains the card once a frame, so bytes arrive in
// 16-20 ms bursts; sending them as they come would quantise every note to
// the frame. The sender thread instead maps each message's bus tick to a
// wall-clock instant — an anchor (tick, instant) taken at the first
// message, `kLatency` ahead of now, advanced at the bus clock times the
// speed menu's pacing k — and waits for it: the jitter a listener hears is the OS thread wake-up, not
// the frame. Fast-forward (x4, MAX) or a pause would pull the schedule away
// from the wall: a message more than `kMaxAhead` early or `kMaxLate` late
// re-anchors there, so the music catches up instead of piling up or
// lagging for ever. Under MAX or the disk turbo (k stays 1) the machine
// makes music faster than the port plays it: once the backlog spans more
// than `kMaxAhead`, the sender sends at once everything in it but the
// note-ons, drops those, and starts again from the next message — sound
// drops what it cannot play, and a note-off is never one of them. Emulated
// time is the `emuCycles` rule (CLAUDE.md): the .mid recording never sees
// the wall clock at all.
//
// Stuck notes. When the card goes away (unplugged), is rebuilt (Slot
// Config's Apply, a profile switch: noteCard), the machine jumps to another
// moment (a rewind, a Step Back, a loaded state) or the port changes, every
// channel gets All Notes Off (CC 123) and All Sound Off (CC 120) — a
// note-on whose note-off will never come otherwise rings on.

#ifndef POM2_MIDI_OUTPUT_COORDINATOR_H
#define POM2_MIDI_OUTPUT_COORDINATOR_H

#include "MidiFileWriter.h"
#include "MidiMessageAssembler.h"
#include "PassportMidiCard.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <ctime>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pom2 {

class MidiOutputCoordinator
{
public:
    static constexpr std::chrono::milliseconds kLatency{30};
    static constexpr std::chrono::milliseconds kMaxAhead{500};
    static constexpr std::chrono::milliseconds kMaxLate{150};

    MidiOutputCoordinator();
    ~MidiOutputCoordinator();
    MidiOutputCoordinator(const MidiOutputCoordinator&) = delete;
    MidiOutputCoordinator& operator=(const MidiOutputCoordinator&) = delete;

    /// One frame's drain. `cardPresent` false: no Passport is plugged (the
    /// bytes are then empty); a present -> absent edge silences the port.
    /// The bytes are timed by their BUS-tick stamps (MidiOutByte::busTick),
    /// `busHz` of them a second of the machine's time (the card's busHz():
    /// the standard's clock, never an accelerator's). Until 2026-12-01 they
    /// were timed by their CPU-cycle stamps at one clock, which no clock
    /// converts once an accelerator changes speed inside the stream (a Zip
    /// Chip slows slot 2 at every access). The `.mid` takes `busHz` alone,
    /// so recorded at x2 it plays at the guest's tempo; the live port plays
    /// in the host's time, `hostPacing` (k, HostPacing.h) times as fast, so
    /// at x2 the tempo doubles with the universe (the synth's pitch is the
    /// host's, outside the machine).
    void feed(std::vector<MidiOutByte>& bytes, bool cardPresent, double busHz,
              double hostPacing = 1.0);

    /// Which card the frame's bytes come from and its tick count now
    /// (PassportMidiCard::busTicks()), given before feed() on every frame a
    /// card is present. Slot Config's Apply, a profile switch or a session
    /// that rebuilds the machine replaces the card between two frames, and
    /// the new one counts from zero. A replacement or observed unplug
    /// silences the port and rebases the recording. A new rate on the same
    /// card rebases at the last observed tick. UI thread.
    /// `timeJumps`: PassportMidiCard::timeJumps(). A change silences the port
    /// too: a rewound note-on's note-off will not come, and the running status
    /// is another timeline's.
    void noteCard(const void* card, uint64_t busTicksNow, double busHz, uint32_t timeJumps = 0);

    /// The machine jumped to another moment (a session was loaded): what the
    /// synth was told belongs to a timeline that no longer exists. Drops a
    /// half-assembled message and the running status, empties the queue and
    /// silences the port (all notes off), so no note hangs and no SysEx tail
    /// is spliced onto the new timeline. UI thread, like feed().
    void silence();

    /// Choose the host output ("" = none). The open happens on the sender
    /// thread; the result shows in status().
    void setPort(const std::string& name);
    /// Open the chosen port again: one that failed, or that came back.
    void reopenPort();
    std::string portName() const;
    std::string status() const;

    /// .mid recording: starts at the next recordable message's cycle.
    void startRecording();
    bool recording() const;
    std::size_t recordedEvents() const;
    /// Write and stop. False with `error`, and then the take goes on
    /// recording, every event kept, so it can be saved to another place.
    bool stopRecording(const std::filesystem::path& path, std::string& error);
    void discardRecording();
    /// A take nobody stopped, at quit: the writer holds the whole track in
    /// memory until Stop, so leaving it to the destructor lost every event
    /// without a word. Stops it and writes it into `dir` as
    /// `pom2-YYYYmmdd-HHMMSS.mid` (`-2`, `-3`… rather than replace a file:
    /// each name is claimed by the write itself, so another process cannot
    /// take it in between). True with `written` empty when there was nothing
    /// to keep (not recording, or no event yet); false with `error` when the
    /// write failed, the take still held as by stopRecording(). `when`: the
    /// local time the name is made from (now, unless a test fixes it).
    bool saveRecordingInto(const std::filesystem::path& dir, std::filesystem::path& written,
                           std::string& error, std::time_t when = std::time(nullptr));

    uint64_t messagesSent() const;

private:
    struct Timed { MidiMessage msg; double hz; };   // stamp ticks per host second
    void run();
    /// A take whose write failed goes back to recording (armed again when it
    /// held no event), unless a newer one was started meanwhile.
    void putBack(MidiFileWriter&& rec, bool armedOnly);

    MidiMessageAssembler assembler_;          // UI thread only
    std::vector<MidiMessage> assembled_;      // UI thread scratch
    bool cardWasPresent_ = false;             // UI thread only
    std::uintptr_t cardId_ = 0;               // UI thread only: noteCard()'s last card
    uint32_t cardJumps_ = 0;                  // …and its timeJumps()
    uint64_t cardTicks_ = 0;                  // UI thread only: its ticks then
    double cardBusHz_ = 0.0;                  // UI thread only: its rate then

    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::deque<Timed> queue_;
    std::string wantPort_, openPort_, status_;
    bool reopen_ = false, panic_ = false, quit_ = false;
    MidiFileWriter recorder_;
    bool recordPending_ = false;
    uint64_t sent_ = 0;
    std::thread thread_;
};

} // namespace pom2

#endif

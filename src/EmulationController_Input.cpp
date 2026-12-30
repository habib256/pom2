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

// EmulationController_Input — host input reaching the machine: the mouse's
// routing, and the RECORDING and PLAYBACK of everything that comes in from
// outside (2026-11-27).
//
// What makes a recording replay to the cycle. The machine itself is
// deterministic: from one state and one sequence of inputs it runs the same
// way every time (Step Back is built on the same fact, and checks it). What
// is not deterministic is WHEN an input lands: the UI thread writes a key or
// a paddle while the CPU worker is in the middle of a slice, at whatever
// instruction it has reached. So, while recording, Memory hands every host
// input to the tap below instead (Memory::setInputTap), and the worker
// applies them at the start of its next slice — an instruction boundary —
// stamping each with that cycle. A key is then up to one slice late (4096
// cycles, 4 ms), which no one can hear or see. A playback, started from the
// same session, cuts its slices to end exactly on each entry's cycle and
// applies the same inputs there.
//
// What is recorded besides keys, pastes, the game port and the mouse: the
// three resets (made at a slice boundary under the lock, so they are
// stamped where they ran), and every change of the CPU clock an accelerator
// or the speed menu makes (applyAcceleratorClock: it changes what the Disk
// II's platter and the beam see, so it is machine state). The clocks a
// program reads the date from (No-Slot Clock, ThunderClock) read a clock of
// the recording's own: its start instant and UTC offset plus the EMULATED
// time since (HostClock.h), so a date replays the same bytes on another day
// and in another time zone.
//
// What a recording cannot keep ends it, at that cycle, saying why: bytes
// that come in from a peer (serial, network, FujiNet — HostIoEpoch.h's
// exchange counter), a change made by hand (noteChangedByHand: the Memory
// viewer, the PC), a disk mounted, ejected or retyped, or an external 3.5"
// drive connected (MediaMount.cpp's noteHostMediaSwap, StorageCoordinator's
// invalidateRewindForMediaChange), a jump in time (rewind, snapshot, session), a
// profile switch, a change of the machine's cards (Slot Config's Apply, a
// card shortcut: MainWindow's slot rebuild), a game-port or keyboard wiring
// changed by hand (noteWiringChangedLocked), a boot from a slot, the
// cassette deck operated by hand, the Zip Chip or FASTChip installed or
// removed by hand (EmulationController_Socket.cpp), and the entry and
// file-size caps (kMaxRecordedEntries, kMaxRecordingFileBytes: what the file
// decoder reads back). What
// it records up to there stays good. A time jump and a change by hand are reported AFTER the fact, so
// that recording closes at its own last slice boundary, without a closing
// fingerprint (endInputJournalLocked, machineAlreadyChanged).
//
// THE PLAYBACK IS CHECKED. Every 15 frames the recording stores the
// machine's fingerprint (cycle, registers, the 64 KiB the CPU sees); the
// playback compares at the same cycle and stops at the first difference,
// saying where — a recording never "plays" something else silently.

#include "EmulationController.h"

#include "HostClock.h"
#include "HostIoEpoch.h"
#include "HostPacing.h"
#include "Logger.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <map>
#include <mutex>
#include <utility>

namespace {
constexpr int kOff = 0, kRecording = 1, kPlaying = 2;
constexpr int kCheckpointFrames = 15;

bool isLevel(pom2::InputEvent::Kind k)
{
    using K = pom2::InputEvent::Kind;
    switch (k) {
    case K::KeyHeld: case K::Paddle: case K::PaddleButton: case K::OpenApple:
    case K::SolidApple: case K::Shift: case K::Control: case K::Joyport: case K::Mouse:
        return true;
    default:
        return false;
    }
}
} // namespace

struct EmulationController::InputJournalState final : pom2::InputTap {
    std::atomic<int> mode{kOff};
    // Any thread (the UI, the AI server): what waits for a slice boundary,
    // and the last value of every LEVEL input, so that a paddle written
    // every frame with the same value is one entry, not sixty a second.
    std::mutex mtx;
    std::vector<pom2::InputEvent> pending;
    // A mouse push waiting in `pending` for the next CPU slice: the card has
    // not taken it, so its "drained" says nothing yet (hostMousePending).
    std::atomic<bool> mousePending{false};
    std::map<std::pair<int, int>, int64_t> level;
    // The CPU side, under stateMutex.
    std::vector<pom2::TimedInput> entries;
    std::uint64_t textBytes = 0;   // the entries' text (a paste): the file-size budget
    size_t next = 0;
    uint64_t nextCheckpoint = 0, exchangeAtStart = 0;
    uint64_t applied = 0, checks = 0;
    uint64_t lastSlice = 0;     // the last slice boundary a recording stood on
    int64_t epoch = 0;          // the recording's own clock (HostClock.h)
    long utcOffset = 0;
    uint64_t epochCycle = 0;
    double epochHz = 1.0;
    const Memory* memory = nullptr;
    // The last outcome, read by the UI.
    mutable std::mutex statusMtx;
    std::string status, endWhy;

    bool takeInput(const pom2::InputEvent& e) override
    {
        const int m = mode.load(std::memory_order_acquire);
        if (m == kPlaying) return true;     // the recording drives; the host is not heard
        if (m != kRecording) return false;
        std::lock_guard<std::mutex> lk(mtx);
        // Read again under the mutex: endInputJournalLocked takes `pending`
        // and leaves kRecording in the same hold, so an input that read
        // kRecording above and lost the race to it is applied by the caller
        // instead of being left in a queue no one will read.
        if (const int again = mode.load(std::memory_order_acquire); again != kRecording)
            return again == kPlaying;
        if (isLevel(e.kind)) {
            const bool mouse = e.kind == pom2::InputEvent::Kind::Mouse;
            const std::pair<int, int> key{static_cast<int>(e.kind), mouse ? 0 : e.a};
            const int64_t value = mouse ? (e.a | (e.b << 8) | (e.c << 16)) : e.b;
            const auto it = level.find(key);
            if (it != level.end() && it->second == value) return true;
            level[key] = value;
        }
        // Every held key is up: the next press of one is an event again.
        if (e.kind == pom2::InputEvent::Kind::ReleaseHeld)
            for (auto it = level.begin(); it != level.end();)
                it = it->first.first == static_cast<int>(pom2::InputEvent::Kind::KeyHeld) ? level.erase(it) : std::next(it);
        pending.push_back(e);
        if (e.kind == pom2::InputEvent::Kind::Mouse) mousePending.store(true);
        return true;
    }

    void setStatus(std::string s)
    {
        std::lock_guard<std::mutex> lk(statusMtx);
        status = std::move(s);
    }
};

std::shared_ptr<EmulationController::InputJournalState> EmulationController::makeInputJournalState()
{
    return std::make_shared<InputJournalState>();
}

namespace {
// The recording's clock: its start instant, in the recording's time zone,
// plus the EMULATED seconds since (HostClock.h). On the CPU thread. Counted
// on the beam's clock (Memory::videoNow), not the CPU's cycle counter: an
// accelerator (the //c Plus's 4 MHz, a Zip, a TransWarp) runs more CPU
// cycles a second, and the date ran that much fast until 2026-12-04.
std::tm journalTime(void* context)
{
    auto* j = static_cast<EmulationController::InputJournalState*>(context);
    const uint64_t now = j->memory ? j->memory->videoNow() : j->epochCycle;
    const double elapsed = static_cast<double>(now - std::min(now, j->epochCycle)) / j->epochHz;
    return pom2::utcTime(static_cast<std::time_t>(j->epoch + j->utcOffset + static_cast<int64_t>(elapsed)));
}

int journalCentiseconds(void* context)
{
    auto* j = static_cast<EmulationController::InputJournalState*>(context);
    const uint64_t now = j->memory ? j->memory->videoNow() : j->epochCycle;
    const double elapsed = static_cast<double>(now - std::min(now, j->epochCycle)) / j->epochHz;
    return static_cast<int>((elapsed - std::floor(elapsed)) * 100.0);
}

// The game port's and the keyboard's LEVELS — paddles, PB0-2, the Apple /
// Shift / Ctrl wires, the key latch and its strobe, the keys held — as the
// Start entry carries them (InputEvent.h). The session does not hold them,
// and a recording only stores a level when it CHANGES: without these the
// playback ran on the playing host's levels until the first one moved. The
// same bytes the rewind ring keeps per frame for Step Back
// (rememberKeyboardForFrame, EmulationController_TimeTravel.cpp).
std::string startLevels(const Memory& mem)
{
    std::vector<uint8_t> state;
    const auto gamePort = mem.sdkPaddleState();
    state.assign(gamePort.begin(), gamePort.end());
    mem.appendSdkKeyboard(state);
    return std::string(state.begin(), state.end());
}

bool loadStartLevels(Memory& mem, const std::string& levels, bool apply)
{
    const auto* p = reinterpret_cast<const uint8_t*>(levels.data());
    return levels.size() > 6 && mem.loadSdkPaddles(p, 6, apply) &&
           mem.loadSdkKeyboard(p + 6, levels.size() - 6, apply);
}

uint64_t fnv(uint64_t h, const void* data, size_t n)
{
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}
} // namespace

uint64_t EmulationController::machineFingerprintLocked() const
{
    uint64_t h = 1469598103934665603ULL;
    const uint64_t cycle = mem.getCycleCounter();
    const uint8_t regs[7] = {
        static_cast<uint8_t>(processor.getProgramCounter() & 0xFF),
        static_cast<uint8_t>(processor.getProgramCounter() >> 8),
        processor.getAccumulator(), processor.getXRegister(), processor.getYRegister(),
        processor.getStatusRegister(), processor.getStackPointer() };
    h = fnv(h, &cycle, sizeof cycle);
    h = fnv(h, regs, sizeof regs);
    std::vector<uint8_t> view(0x10000, 0);
    mem.snapshotCpuView(view.data());
    return fnv(h, view.data(), view.size());
}

EmulationController::InputJournalMode EmulationController::inputJournalMode() const
{
    switch (inputJournal_->mode.load(std::memory_order_acquire)) {
    case kRecording: return InputJournalMode::Recording;
    case kPlaying:   return InputJournalMode::Playing;
    default:         return InputJournalMode::Off;
    }
}

std::string EmulationController::inputJournalStatus() const
{
    std::lock_guard<std::mutex> lk(inputJournal_->statusMtx);
    return inputJournal_->status;
}

const char* EmulationController::inputRecordingRefusalLocked() const
{
    if (inputJournal_->mode.load() != kOff)
        return "A recording or a playback is already running.";
    if (inputRecordingWaiting_.load())
        return "The last recording has not been saved yet.";
    if (rewindScrubbing())
        return "The Rewind panel is scrubbing: press Play there first.";
    if (cardHoldsHostConnection())
        return "A card is connected to the outside (a network socket, a serial peer\n"
               "with bytes waiting): what it receives cannot be replayed.";
    if (mem.pendingPasteSize() != 0)
        return "A paste is being typed into the machine: wait for it to finish.";
    // The repeat's timing is not in the start's levels (Keyboard.h): a
    // playback would hold the key without repeating it.
    if (mem.keyRepeating())
        return "A key is held down and repeating: release it first.";
    if (tape && tape->isPlaybackActive())
        return "A cassette is playing: stop the deck first.";
    for (int s = 0; s < SlotBus::kSlotCount; ++s) {
        const SlotPeripheral* card = mem.slotBus().peripheral(s);
        if (card && card->readsHostPadsItself())
            return "A 4play or SNES MAX card reads the host's game pads itself:\n"
                   "its input is not recorded.";
    }
    return nullptr;
}

bool EmulationController::beginInputRecordingLocked(std::string& error)
{
    if (const char* why = inputRecordingRefusalLocked()) { error = why; return false; }
    InputJournalState& j = *inputJournal_;
    const uint64_t now = mem.getCycleCounter();
    {
        std::lock_guard<std::mutex> lk(j.mtx);
        j.pending.clear();
        j.level.clear();
    }
    j.entries.clear();
    j.textBytes = 0;
    j.next = 0; j.applied = 0; j.checks = 0;
    j.lastSlice = now;
    j.endWhy.clear();
    j.exchangeAtStart = pom2::hostExchangeEpoch().load(std::memory_order_relaxed);
    // The recording's own clock starts on the host's, in its time zone.
    const std::time_t host = std::time(nullptr);
    j.epoch = static_cast<int64_t>(host);
    j.utcOffset = pom2::utcOffsetSeconds(host);
    j.epochCycle = mem.videoNow();       // journalTime's clock
    j.epochHz = static_cast<double>(pom2VideoTiming(videoStandard_.load()).cpuClockHz);
    j.memory = &mem;
    pom2::TimedInput start;
    start.cycle = now;
    start.event.kind = pom2::InputEvent::Kind::Start;
    start.event.hash = machineFingerprintLocked();
    start.event.when = j.epoch;
    start.event.a = static_cast<int32_t>(j.utcOffset);
    start.event.text = startLevels(mem);
    // The mouse baseline: every Mouse entry is the host's counters, which a
    // mouse turns into motion as a difference from the last ones it was
    // given. Pin the mice on the live host's counters and button here and
    // keep those in Start, so the playback can put the same baseline back
    // whatever pointer the playing host has — the first entry then moves
    // the guest exactly as it did here (a recording started mid-drag keeps
    // its held button). The mice normally hold these counters already (they
    // were the last routed); what seeding drops is motion banked since a
    // mouse's last poll — at most one host event — and a fresh card's zero
    // counters, which would have read the next update as a jump.
    // Always stored: with no mouse on the bus it is the host pointer all the
    // same, which no entry then uses.
    (void)seedHostMiceLocked(lastHostMouse_);
    start.event.b = pom2::packMouseBaseline(lastHostMouse_.x, lastHostMouse_.y);
    start.event.c = lastHostMouse_.button ? 1 : 0;
    j.entries.push_back(start);
    // The clock as it runs now: a playback starts from a session that
    // restores the machine's model, not an accelerator's speed of the moment.
    pom2::TimedInput clock;
    clock.cycle = now;
    clock.event.kind = pom2::InputEvent::Kind::Clock;
    clock.event.hz = cpuClockHz_.load();
    clock.event.stockHz = stockClockHz();
    clock.event.machineHz = machineCpuClockHz_.load();
    clock.event.ratio = 1.0 / mem.videoClockRatio();
    j.entries.push_back(clock);
    // The wiring the guest reads that the levels do not carry: the //c's
    // 40/80 key ($C060) and the joyport's mode (InputEvent.h, Wiring).
    pom2::TimedInput wiring;
    wiring.cycle = now;
    wiring.event.kind = pom2::InputEvent::Kind::Wiring;
    wiring.event.a = mem.iic40ColumnSwitch() ? 1 : 0;
    wiring.event.b = static_cast<int32_t>(mem.joyportMode());
    j.entries.push_back(wiring);
    j.nextCheckpoint = now + static_cast<uint64_t>(kCheckpointFrames) *
        static_cast<uint64_t>(pom2VideoTiming(videoStandard_.load()).cyclesPerFrame);
    pom2::setHostTimeOverride(&journalTime, &j, &journalCentiseconds, j.utcOffset);
    j.mode.store(kRecording, std::memory_order_release);
    mem.setInputTap(&j);
    j.setStatus("Recording host input");
    pom2::log().info("Input", "recording host input from cycle " + std::to_string(now));
    return true;
}

// While a recording runs a mouse push waits in the journal for the next CPU
// slice. The card reported "drained" meanwhile, and the absolute cursor sync
// stacked a correction per pointer event and per frame — to the clamp edge
// after a paused stretch, and into the recording (bug hunt 2026-12-20).
bool EmulationController::hostMousePending() const
{
    return inputJournal_->mousePending.load();
}

// The destructor's: a recording or playback still running has the
// process-wide host clock pointing into this object (journalTime).
void EmulationController::releaseJournalClock()
{
    if (inputJournal_->mode.load() != kOff) pom2::setHostTimeOverride(nullptr, nullptr);
}

void EmulationController::endInputJournalLocked(const char* why, bool machineAlreadyChanged)
{
    InputJournalState& j = *inputJournal_;
    const int m = j.mode.load();
    if (m == kOff) return;
    uint64_t now = mem.getCycleCounter();
    if (m == kRecording) {
        // What the user did last still reaches the machine — and the record.
        std::vector<pom2::InputEvent> take;
        {
            // kOff in the same hold as the queue is taken (takeInput reads
            // the mode again under this mutex): no input falls in between.
            std::lock_guard<std::mutex> lk(j.mtx);
            take.swap(j.pending);
            j.mousePending.store(false);
            j.mode.store(kOff, std::memory_order_release);   // applyJournalInputLocked applies, not taps
        }
        mem.setInputTap(nullptr);
        if (machineAlreadyChanged) {
            // The caller has already moved the machine off the recorded path
            // (noteTimeJump runs AFTER the restore, noteChangedByHand after
            // the edit). Its cycle may be EARLIER than the last entry — a
            // file whose entries go back in time is refused by the decoder —
            // and its fingerprint is not the recorded machine's, so a closing
            // Checkpoint would fail every playback at its last cycle. The
            // recording ends where it last stood on its own path: its last
            // slice boundary or its last entry, with no closing fingerprint.
            // The inputs still waiting reach the machine as it is now, and
            // are not recorded: the machine they reach is not the recorded one.
            // (Not the restored machine's cycle: after a jump FORWARD, a
            // later session or snapshot, the playback would run on unchecked
            // to a cycle the recording never reached.)
            now = std::max(j.lastSlice, j.entries.empty() ? uint64_t{0} : j.entries.back().cycle);
            for (const pom2::InputEvent& e : take) applyJournalInputLocked(e);
        } else {
            for (const pom2::InputEvent& e : take) {
                applyJournalInputLocked(e);
                j.entries.push_back({now, e});
            }
            pom2::TimedInput check;
            check.cycle = now;
            check.event.kind = pom2::InputEvent::Kind::Checkpoint;
            check.event.hash = machineFingerprintLocked();
            j.entries.push_back(check);
        }
        pom2::TimedInput end;
        end.cycle = now;
        end.event.kind = pom2::InputEvent::Kind::End;
        end.event.text = why ? why : "";
        j.entries.push_back(end);
        j.endWhy = end.event.text;
        inputRecordingWaiting_.store(true);
        j.setStatus(std::string("Recording ended: ") + j.endWhy);
    } else {
        j.mode.store(kOff, std::memory_order_release);
        mem.setInputTap(nullptr);
        // The recording's held keys and modifier wires are not the host's.
        releaseHostLevels(mem);
        // The host's pointer kept moving while the recording drove the mice
        // (its updates were dropped, not applied). Hand the mice back on the
        // live counters, or its next update would land as one jump.
        (void)seedHostMiceLocked(lastHostMouse_);
        j.setStatus(std::string("Playback ended: ") + (why ? why : ""));
    }
    pom2::setHostTimeOverride(nullptr, nullptr);
    pom2::log().info("Input", std::string(m == kRecording ? "recording" : "playback") +
                              " ended at cycle " + std::to_string(now) + ": " + (why ? why : ""));
}

void EmulationController::releaseHostLevels(Memory& target)
{
    target.releaseHeldKeys();
    target.setOpenAppleKey(false); target.setSolidAppleKey(false);
    target.setShiftKey(false);     target.setControlKey(false);
    hostLevelsReleased_.fetch_add(1, std::memory_order_release);
}

std::vector<pom2::TimedInput> EmulationController::takeInputRecording(std::string& why,
                                                                      std::vector<uint8_t>* session)
{
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    InputJournalState& j = *inputJournal_;
    if (j.mode.load() == kRecording) endInputJournalLocked("stopped by the user");
    std::vector<pom2::TimedInput> out;
    if (inputRecordingWaiting_.exchange(false)) {
        out.swap(j.entries);
        why = j.endWhy;
        inputRecordingHeld_.store(false);
        if (session) *session = std::move(inputRecordingSession_);
        inputRecordingSession_.clear();
    }
    return out;
}

bool EmulationController::putBackInputRecording(std::vector<pom2::TimedInput> entries, std::string why,
                                                 std::vector<uint8_t> session)
{
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    InputJournalState& j = *inputJournal_;
    // Only into an empty place: nothing started or ended since it was taken.
    if (entries.empty() || j.mode.load() != kOff || inputRecordingWaiting_.load()) return false;
    j.entries = std::move(entries);
    j.endWhy = std::move(why);
    inputRecordingSession_ = std::move(session);
    inputRecordingHeld_.store(true);
    inputRecordingWaiting_.store(true);
    return true;
}

bool EmulationController::validateInputPlaybackStartLocked(
    const std::vector<pom2::TimedInput>& entries, std::string& error)
{
    if (inputJournalMode() != InputJournalMode::Off) {
        error = "A recording or a playback is already running.";
        return false;
    }
    if (entries.size() < 2 || entries[0].event.kind != pom2::InputEvent::Kind::Start) {
        error = "This recording has no start."; return false;
    }
    // The mouse baseline and the levels (beginInputRecordingLocked): bounded
    // as the file decoder bounds them, since entries need not come from a file.
    const int32_t mouseXY = entries[0].event.b;
    const int32_t mouseButton = entries[0].event.c;
    const std::string& levels = entries[0].event.text;
    if (mouseXY < 0 || mouseXY > 0xFFFF || mouseButton < 0 || mouseButton > 1) {
        error = "This recording's mouse baseline is damaged.";
        return false;
    }
    if (!pom2::startClockIsSane(entries[0].event)) {
        error = "This recording's start time is damaged.";
        return false;
    }
    if (!loadStartLevels(mem, levels, /*apply=*/false)) {
        error = "This recording's game port and keyboard levels are damaged.";
        return false;
    }
    return true;
}

bool EmulationController::beginInputPlaybackLocked(std::vector<pom2::TimedInput> entries, std::string& error)
{
    if (!validateInputPlaybackStartLocked(entries, error)) return false;
    // The clocks too (InputEvent.h, clockEntryIsSane): a ratio of 0 would
    // reach the beam as an infinite clock ratio, a 1 Hz machine clock every
    // Z80 card as millions of T-states per 6502 cycle.
    for (const pom2::TimedInput& t : entries) {
        if (t.event.kind == pom2::InputEvent::Kind::Clock && !pom2::clockEntryIsSane(t.event)) {
            error = "This recording's changes of speed are damaged.";
            return false;
        }
        if (t.event.kind == pom2::InputEvent::Kind::Wiring && !pom2::wiringEntryIsSane(t.event)) {
            error = "This recording's game-port wiring is damaged.";
            return false;
        }
    }
    InputJournalState& j = *inputJournal_;
    const auto& start = entries.front();
    const int32_t mouseXY = start.event.b;
    const int32_t mouseButton = start.event.c;
    if (start.cycle != mem.getCycleCounter()) {
        error = "The machine does not stand where the recording starts (its session did not\n"
                "load the same machine).";
        return false;
    }
    // Before the fingerprint: the key latch is in the 64 KiB it hashes.
    (void)loadStartLevels(mem, start.event.text, /*apply=*/true);
    if (start.event.hash != machineFingerprintLocked()) {
        error = "The machine does not stand where the recording starts (its session did not\n"
                "load the same machine).";
        return false;
    }
    j.entries = std::move(entries);
    j.next = 1;
    j.applied = 0; j.checks = 0;
    j.epoch = j.entries[0].event.when;
    j.utcOffset = j.entries[0].event.a;
    j.epochCycle = mem.videoNow();       // journalTime's clock
    j.epochHz = static_cast<double>(pom2VideoTiming(videoStandard_.load()).cpuClockHz);
    j.memory = &mem;
    inputPlaybackDiverged_.store(false);
    pom2::setHostTimeOverride(&journalTime, &j, &journalCentiseconds, j.utcOffset);
    j.mode.store(kPlaying, std::memory_order_release);
    mem.setInputTap(&j);
    j.setStatus("Playing a recording");
    // The mice back on the counters and button the recording began from, so
    // its Mouse entries move the guest as they did there — not by their
    // distance from the playing host's pointer. Not lastHostMouse_: that
    // stays the live host's, for when the playback ends.
    {
        HostMouseInput baseline;
        baseline.x = static_cast<uint8_t>(mouseXY & 0xFF);
        baseline.y = static_cast<uint8_t>(mouseXY >> 8);
        baseline.button = mouseButton != 0;
        (void)seedHostMiceLocked(baseline);
    }
    (void)inputSliceLocked(1);   // what falls on this cycle: the clock as it was
    return true;
}

void EmulationController::noteResetForInputJournalLocked(pom2::InputEvent::Kind kind)
{
    InputJournalState& j = *inputJournal_;
    const int m = j.mode.load();
    if (m == kRecording) {
        pom2::TimedInput t;
        t.cycle = mem.getCycleCounter();
        t.event.kind = kind;
        j.entries.push_back(t);
    } else if (m == kPlaying) {
        endInputJournalLocked("the machine was reset by hand");
    }
}

void EmulationController::noteClockForInputJournalLocked(double hz, double stockHz, double machineHz, double ratio)
{
    InputJournalState& j = *inputJournal_;
    if (j.mode.load() != kRecording) return;
    pom2::TimedInput t;
    t.cycle = mem.getCycleCounter();
    t.event.kind = pom2::InputEvent::Kind::Clock;
    t.event.hz = hz; t.event.stockHz = stockHz; t.event.machineHz = machineHz; t.event.ratio = ratio;
    j.entries.push_back(t);
}

void EmulationController::applyJournalInputLocked(const pom2::InputEvent& e)
{
    using K = pom2::InputEvent::Kind;
    switch (e.kind) {
    case K::Mouse: {
        const auto x = static_cast<uint8_t>(e.a), y = static_cast<uint8_t>(e.b);
        const bool button = e.c != 0;
        for (int slot = 1; slot < SlotBus::kSlotCount; ++slot)
            if (SlotPeripheral* p = mem.slotBus().peripheral(slot); p && p->takesHostMouse())
                p->routeHostMouse(x, y, button);
        break;
    }
    case K::SoftReset: softResetLocked(); break;
    case K::HardReset: hardResetLocked(); break;
    case K::ColdBoot:  coldBootLocked();  break;
    case K::Clock: {
        // The recording's MACHINE clock and accelerator ratio are machine
        // state and play as recorded. Its paced clocks (hz, stockHz) were
        // the recording host's speed menu, which is not the guest's to keep:
        // a recording made at x1 and played at x4 told every sound source
        // k = 1 while the worker burned four times the cycles, and ~3/4 of
        // the audio was dropped. The playing host's pacing k goes on top of
        // the recorded machine clock instead — the same arithmetic as
        // applyAcceleratorClock, and the recorded values unchanged whenever
        // the two hosts' k agree (so a playback at the recording's speed is
        // what it always was). Nothing the guest sees depends on k (the
        // host-pacing law), so the fingerprints hold either way.
        const double mul = e.ratio > 0.0 ? e.ratio : 1.0;
        const double k = pom2::hostPacing(stockClockHz() * mul, machineClockHzAt(mul));
        if (k == pom2::hostPacing(e.hz, e.machineHz)) {
            applyClockLocked(e.hz, e.stockHz, e.machineHz, e.ratio);
        } else {
            const double hz = e.machineHz * k;
            applyClockLocked(hz, hz / mul, e.machineHz, e.ratio);
        }
        break;
    }
    case K::Wiring:
        mem.setIic40ColumnSwitch(e.a != 0);
        mem.setJoyportMode(e.b);
        break;
    case K::Start: case K::Checkpoint: case K::End: break;
    default:           mem.applyInput(e); break;
    }
}

int EmulationController::routeHostMouseLocked(uint8_t x, uint8_t y, bool button)
{
    int routed = 0;
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        const SlotPeripheral* p = mem.slotBus().peripheral(slot);
        if (p && p->takesHostMouse()) ++routed;
    }
    pom2::InputEvent e;
    e.kind = pom2::InputEvent::Kind::Mouse;
    e.a = x; e.b = y; e.c = button ? 1 : 0;
    // The LIVE host pointer, whatever becomes of it: no mouse on the bus, a
    // recording that defers it, a playback that drops it. The GUI keeps its
    // own counters running through all three, so this is what a mouse must
    // take as its baseline when it next listens to the host (a session load,
    // the end of a playback): seedHostMiceLocked.
    lastHostMouse_ = { x, y, button };
    if (routed == 0 || inputJournal_->takeInput(e)) return routed;
    applyJournalInputLocked(e);
    return routed;
}

int EmulationController::seedHostMiceLocked(const HostMouseInput& in)
{
    int seeded = 0;
    for (int slot = 0; slot < SlotBus::kSlotCount; ++slot)
        if (SlotPeripheral* p = mem.slotBus().peripheral(slot); p && p->takesHostMouse()) {
            p->seedHostMouse(in.x, in.y, in.button);
            ++seeded;
        }
    return seeded;
}

int EmulationController::inputSliceLocked(int chunk)
{
    InputJournalState& j = *inputJournal_;
    const int m = j.mode.load(std::memory_order_relaxed);
    if (m == kOff) return chunk;
    const uint64_t now = mem.getCycleCounter();
    if (m == kRecording) {
        j.lastSlice = now;
        if (pom2::hostExchangeEpoch().load(std::memory_order_relaxed) != j.exchangeAtStart) {
            endInputJournalLocked("bytes came in from outside (a serial peer, the network): "
                                  "a playback could not reproduce them");
            return chunk;
        }
        // Room left for this slice's inputs and the closing entries: past
        // the cap the file would save and never load again.
        std::size_t waiting = 0;
        std::uint64_t waitingText = 0;
        {
            std::lock_guard<std::mutex> lk(j.mtx);
            waiting = j.pending.size();
            for (const pom2::InputEvent& e : j.pending) waitingText += e.text.size();
        }
        const std::uint64_t fileBytes = 4096 + inputRecordingSession_.size()
            + (j.entries.size() + waiting + 64) * pom2::kRecordedEntryBytes
            + j.textBytes + waitingText;
        if (j.entries.size() + waiting + 64 > pom2::kMaxRecordedEntries ||
            fileBytes > pom2::kMaxRecordingFileBytes) {
            endInputJournalLocked("the recording reached its size limit (256 MiB)");
            return chunk;
        }
        std::vector<pom2::InputEvent> take;
        { std::lock_guard<std::mutex> lk(j.mtx); take.swap(j.pending); j.mousePending.store(false); }
        for (const pom2::InputEvent& e : take) {
            applyJournalInputLocked(e);
            j.textBytes += e.text.size();
            j.entries.push_back({now, e});
        }
        if (now >= j.nextCheckpoint) {
            pom2::TimedInput check;
            check.cycle = now;
            check.event.kind = pom2::InputEvent::Kind::Checkpoint;
            check.event.hash = machineFingerprintLocked();
            j.entries.push_back(check);
            j.nextCheckpoint = now + static_cast<uint64_t>(kCheckpointFrames) *
                static_cast<uint64_t>(pom2VideoTiming(videoStandard_.load()).cyclesPerFrame);
        }
        return chunk;
    }
    // Playing: what falls on this cycle, in the order it was recorded.
    while (j.next < j.entries.size() && j.entries[j.next].cycle == now) {
        const pom2::TimedInput& t = j.entries[j.next++];
        if (t.event.kind == pom2::InputEvent::Kind::Checkpoint) {
            if (t.event.hash != machineFingerprintLocked()) {
                inputPlaybackDiverged_.store(true);
                char why[160];
                std::snprintf(why, sizeof why, "the machine left the recording before cycle %llu "
                              "(%llu inputs played, %llu checks passed)",
                              static_cast<unsigned long long>(now),
                              static_cast<unsigned long long>(j.applied),
                              static_cast<unsigned long long>(j.checks));
                endInputJournalLocked(why);
                setMode(Mode::Stopped);
                return chunk;
            }
            ++j.checks;
        } else if (t.event.kind == pom2::InputEvent::Kind::End) {
            char why[160];
            std::snprintf(why, sizeof why, "finished - %llu inputs played, %llu checks passed",
                          static_cast<unsigned long long>(j.applied),
                          static_cast<unsigned long long>(j.checks));
            endInputJournalLocked(why);
            return chunk;
        } else {
            applyJournalInputLocked(t.event);
            if (t.event.kind != pom2::InputEvent::Kind::Clock) ++j.applied;
        }
    }
    if (j.next >= j.entries.size()) {
        endInputJournalLocked("finished (the recording has no end entry)");
        return chunk;
    }
    const uint64_t at = j.entries[j.next].cycle;
    if (at < now) {
        inputPlaybackDiverged_.store(true);
        char why[200];
        std::snprintf(why, sizeof why, "the machine left the recording before cycle %llu: no "
                      "instruction ended where the next input was made (%llu inputs played, "
                      "%llu checks passed)", static_cast<unsigned long long>(at),
                      static_cast<unsigned long long>(j.applied),
                      static_cast<unsigned long long>(j.checks));
        endInputJournalLocked(why);
        setMode(Mode::Stopped);
        return chunk;
    }
    return static_cast<int>(std::min<uint64_t>(static_cast<uint64_t>(chunk), at - now));
}

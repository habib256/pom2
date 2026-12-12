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

// Host side of the Passport MIDI card — see MidiOutputCoordinator.h.

#include "MidiOutputCoordinator.h"

#include "HostMidiPort.h"
#include "ThreadGuard.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <system_error>

namespace pom2 {

namespace {
// A note-on with a velocity: the one message a catch-up may drop. A note-on
// at velocity 0 is a note-off and must reach the synth.
bool isSoundingNoteOn(const MidiMessage& m)
{
    return m.bytes.size() >= 3 && (m.bytes[0] & 0xF0) == 0x90 && m.bytes[2] != 0;
}

double usableBusHz(double hz)
{
    return hz > 0.0 && std::isfinite(hz) ? hz : 1022727.0;
}
} // namespace

// The browser build is single-threaded and has no host MIDI port (the null
// backend): no sender thread there, and nothing is queued for one. The .mid
// recording, which never needed the thread, works the same.
MidiOutputCoordinator::MidiOutputCoordinator()
{
#ifndef __EMSCRIPTEN__
    thread_ = guardedThread("MidiOut", [this] { run(); });
#endif
}

MidiOutputCoordinator::~MidiOutputCoordinator()
{
    {
        std::lock_guard<std::mutex> lk(mtx_);
        quit_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void MidiOutputCoordinator::silence()
{
    assembler_.reset();
    std::lock_guard<std::mutex> lk(mtx_);
    // The queue is emptied HERE, not by the sender when it wakes: a feed()
    // that lands before the sender ran would otherwise have its messages —
    // the new timeline's first ones, such as the byte a restored session's
    // ACIA was shifting out — cleared with the old ones.
    queue_.clear();
    panic_ = true;
    cv_.notify_all();
}

void MidiOutputCoordinator::feed(std::vector<MidiOutByte>& bytes, bool cardPresent, double busHz,
                                 double hostPacing)
{
    // The stamps are bus ticks (MidiOutByte::busTick): `busHz` of them make
    // a second of the machine's time whatever an accelerator did. The .mid
    // is timed on that alone; the live port plays in the host's time, k
    // times faster under the speed menu (a tape played fast).
    busHz = usableBusHz(busHz);
    if (!(hostPacing > 0.0) || !std::isfinite(hostPacing)) hostPacing = 1.0;
    const double portHz = busHz * hostPacing;
    if (cardWasPresent_ && !cardPresent) silence();
    cardWasPresent_ = cardPresent;
    if (bytes.empty()) return;
    assembled_.clear();
    for (const auto& b : bytes) assembler_.feed(b.byte, b.busTick, assembled_);
    bytes.clear();
    if (assembled_.empty()) return;
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& m : assembled_) {
        if (recordPending_ && MidiFileWriter::isRecordable(m)) {
            recorder_.start(m.cycle, busHz);
            recordPending_ = false;
        }
        if (recorder_.recording()) recorder_.add(m);
        if (thread_.joinable() && (!openPort_.empty() || !wantPort_.empty()))
            queue_.push_back({ std::move(m), portHz });
    }
    // A port that will not drain (none chosen) must not grow without bound.
    // The note-ons go first: dropping the oldest messages blindly dropped
    // note-offs, and their notes rang on.
    if (queue_.size() > 4096)
        queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
                                    [](const Timed& t) { return isSoundingNoteOn(t.msg); }),
                     queue_.end());
    while (queue_.size() > 4096) queue_.pop_front();
    cv_.notify_all();
}

void MidiOutputCoordinator::noteCard(const void* card, uint64_t busTicksNow, double busHz,
                                     uint32_t timeJumps)
{
    const auto id = reinterpret_cast<std::uintptr_t>(card);
    busHz = usableBusHz(busHz);
    // Both the address and the count can look continuous after an observed
    // unplug and replug, if the allocator reused the address.
    const bool replaced = cardId_ != 0 &&
        (!cardWasPresent_ || id != cardId_ || busTicksNow < cardTicks_);
    if (replaced || timeJumps != cardJumps_) silence();
    cardJumps_ = timeJumps;
    if (replaced || (cardId_ != 0 && busHz != cardBusHz_)) {
        std::lock_guard<std::mutex> lk(mtx_);
        // A rebuild starts the replacement at tick zero. An in-place rate
        // change uses the last poll as the boundary and keeps the count.
        recorder_.rebase(cardTicks_, replaced ? 0 : cardTicks_, busHz);
    }
    cardId_ = id;
    cardTicks_ = busTicksNow;
    cardBusHz_ = busHz;
}

void MidiOutputCoordinator::setPort(const std::string& name)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (name == wantPort_ && !reopen_) return;
    wantPort_ = name;
    reopen_ = true;
    cv_.notify_all();
}

void MidiOutputCoordinator::reopenPort()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (wantPort_.empty()) return;
    reopen_ = true;
    cv_.notify_all();
}

std::string MidiOutputCoordinator::portName() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return wantPort_;
}

std::string MidiOutputCoordinator::status() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return status_;
}

uint64_t MidiOutputCoordinator::messagesSent() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return sent_;
}

void MidiOutputCoordinator::startRecording()
{
    std::lock_guard<std::mutex> lk(mtx_);
    recorder_.discard();
    recordPending_ = true;
}

bool MidiOutputCoordinator::recording() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return recordPending_ || recorder_.recording();
}

std::size_t MidiOutputCoordinator::recordedEvents() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return recorder_.events();
}

bool MidiOutputCoordinator::stopRecording(const std::filesystem::path& path, std::string& error)
{
    MidiFileWriter rec;
    bool armedOnly = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        armedOnly = recordPending_;
        if (recordPending_) { recordPending_ = false; recorder_.start(0, 1.0); }
        if (!recorder_.recording()) { error = "not recording"; return false; }
        rec = recorder_;
        recorder_.discard();
    }
    if (rec.finish(path, error)) return true;   // file I/O off the lock
    putBack(std::move(rec), armedOnly);
    return false;
}

void MidiOutputCoordinator::putBack(MidiFileWriter&& rec, bool armedOnly)
{
    std::lock_guard<std::mutex> lk(mtx_);
    // A take started since (Record pressed again) is the newer wish.
    if (recordPending_ || recorder_.recording()) return;
    // Armed with nothing played: armed again, so its start is still the
    // first recordable message (the empty file was timed on no clock at all).
    if (armedOnly) recordPending_ = true;
    else recorder_ = std::move(rec);
}

void MidiOutputCoordinator::discardRecording()
{
    std::lock_guard<std::mutex> lk(mtx_);
    recordPending_ = false;
    recorder_.discard();
}

bool MidiOutputCoordinator::saveRecordingInto(const std::filesystem::path& dir,
                                              std::filesystem::path& written, std::string& error,
                                              std::time_t when)
{
    written.clear();
    error.clear();
    MidiFileWriter rec;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        // Armed but nothing played yet, or a take with no event: an empty
        // file would only be clutter.
        if (!recorder_.recording() || recorder_.events() == 0) {
            recordPending_ = false;
            recorder_.discard();
            return true;
        }
        rec = recorder_;
        recorder_.discard();
    }
    char stamp[32];
    const std::tm* local = std::localtime(&when);
    if (!local || std::strftime(stamp, sizeof stamp, "pom2-%Y%m%d-%H%M%S", local) == 0)
        std::snprintf(stamp, sizeof stamp, "pom2-%lld", static_cast<long long>(when));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);   // a failure shows at the write
    // Each name is claimed by the write itself, which refuses one that
    // exists: two POM2s quitting in the same second, or a name taken
    // between a look and the write, move on to the next suffix instead of
    // replacing a take. The look before it only spares a durable write per
    // name already there. Past the last suffix nothing is written at all.
    constexpr int kNames = 1000;
    const std::string noName = "no free name for " + std::string(stamp) + ".mid in " + utf8(dir);
    error = noName;
    for (int n = 1; n <= kNames; ++n) {
        const std::filesystem::path path = dir / fsPath(std::string(stamp) +
            (n == 1 ? std::string() : "-" + std::to_string(n)) + ".mid");
        if (std::filesystem::exists(std::filesystem::symlink_status(path, ec))) continue;
        bool taken = false;
        if (rec.finish(path, error, false, &taken)) { written = path; return true; }
        if (taken) { error = noName; continue; }
        // A filesystem that can neither rename exclusively nor hard-link (a
        // FAT stick, some network shares) refuses every exclusive publish.
        // The name was free a moment ago; a plain write is all it offers.
        if (rec.finish(path, error)) { written = path; return true; }
        break;
    }
    putBack(std::move(rec), false);
    return false;
}

void MidiOutputCoordinator::run()
{
    using Clock = std::chrono::steady_clock;
    HostMidiPort port;
    bool anchored = false;
    uint64_t anchorCycle = 0;
    double anchorHz = 0.0;
    Clock::time_point anchorAt{};
    // All Notes Off + All Sound Off on the 16 channels.
    auto quiet = [&port] {
        for (uint8_t ch = 0; ch < 16; ++ch) {
            const uint8_t off[3] = { uint8_t(0xB0 | ch), 123, 0 };
            const uint8_t snd[3] = { uint8_t(0xB0 | ch), 120, 0 };
            port.send(off, 3);
            port.send(snd, 3);
        }
    };
    std::unique_lock<std::mutex> lk(mtx_);
    for (;;) {
        cv_.wait(lk, [this] { return quit_ || reopen_ || panic_ || !queue_.empty(); });
        if (quit_) break;
        if (reopen_) {
            reopen_ = false;
            const std::string want = wantPort_;
            lk.unlock();
            if (port.isOpen()) quiet();
            port.close();
            std::string error, state;
            if (want.empty()) state = "no output";
            else if (port.open(want, error)) state = "playing to " + want;
            else state = error;
            lk.lock();
            openPort_ = port.isOpen() ? want : std::string();
            status_ = state;
            anchored = false;
            continue;
        }
        if (panic_) {
            panic_ = false;   // silence() emptied the queue; what is in it now came after
            anchored = false;
            lk.unlock();
            if (port.isOpen()) quiet();
            lk.lock();
            continue;
        }
        Timed next = std::move(queue_.front());
        queue_.pop_front();
        const double hz = next.hz > 0.0 ? next.hz : 1022727.0;
        // Behind for good: under MAX or the disk turbo the pacing k stays 1,
        // so the machine queues music faster than it can play, one gap after
        // the other — no single message is ever late enough to re-anchor, and
        // the queue only overflowed. Once the backlog spans more than
        // kMaxAhead, send at once all of it but the note-ons, drop those, and
        // start again from the next message the card sends.
        if (!queue_.empty() &&
            double(int64_t(queue_.back().msg.cycle - next.msg.cycle)) / hz >
                std::chrono::duration<double>(kMaxAhead).count()) {
            std::vector<MidiMessage> burst;
            if (!isSoundingNoteOn(next.msg)) burst.push_back(std::move(next.msg));
            for (auto& t : queue_)
                if (!isSoundingNoteOn(t.msg)) burst.push_back(std::move(t.msg));
            queue_.clear();
            anchored = false;
            lk.unlock();
            for (const auto& m : burst) port.send(m.bytes.data(), m.bytes.size());
            lk.lock();
            sent_ += burst.size();
            continue;
        }
        const auto now = Clock::now();
        auto dueAt = [&](double rate) {
            const double s = double(int64_t(next.msg.cycle - anchorCycle)) / rate;
            return anchorAt + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(s));
        };
        auto due = [&] { return dueAt(hz); };
        if (!anchored || next.msg.cycle < anchorCycle) {
            anchored = true; anchorCycle = next.msg.cycle; anchorAt = now + kLatency; anchorHz = hz;
        } else if (hz != anchorHz) {
            // The speed menu moved: the time up to this message ran at the
            // old pace, what follows runs at the new one.
            anchorAt = dueAt(anchorHz); anchorCycle = next.msg.cycle; anchorHz = hz;
        }
        auto at = due();
        if (at > now + kMaxAhead || at < now - kMaxLate) {
            anchorCycle = next.msg.cycle; anchorAt = now + kLatency; anchorHz = hz; at = due();
        }
        // Wait for its instant, waking early for a port change or shutdown.
        if (cv_.wait_until(lk, at, [this] { return quit_ || reopen_ || panic_; })) {
            if (!quit_ && !panic_) queue_.push_front(std::move(next));   // replay after reopen
            continue;
        }
        lk.unlock();
        port.send(next.msg.bytes.data(), next.msg.bytes.size());
        lk.lock();
        ++sent_;
    }
    lk.unlock();
    if (port.isOpen()) quiet();
    port.close();
}

} // namespace pom2

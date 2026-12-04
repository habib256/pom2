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

#include "AdtHost.h"

#include "ThreadGuard.h"

namespace pom2 {

bool AdtHost::start(const AdtServer::Config& config)
{
    if (state_.load() == State::Serving) return false;
    stop();                                   // joins a thread that ended by itself
#ifndef __EMSCRIPTEN__
    config_ = config;
    server_ = std::make_unique<AdtServer>();
    stop_.store(false);
    {
        std::lock_guard<std::mutex> lk(mutex_);
        error_.clear();
        log_.clear();
    }
    // The volumes are claimed HERE, on the caller's thread (the UI thread,
    // for the window), before Start returns: a mount the user makes the
    // next frame already finds the file served and is refused, and a volume
    // POM2 already uses is refused now, not a moment later on the thread
    // (AdtServer::claim). serve() keeps the claim and drops it when it ends.
    {
        std::string refusal;
        if (!server_->claim(config_, refusal)) {
            { std::lock_guard<std::mutex> lk(mutex_); error_ = refusal; }
            note(refusal);
            state_.store(State::Failed);
            return false;
        }
    }
    state_.store(State::Serving);
    // A long-lived thread: behind the exception barrier (ThreadGuard.h). If
    // the body throws, the barrier logs it and the state is left Serving —
    // so it is settled here, in a scope guard of sorts, whatever the exit.
    thread_ = guardedThread("ADT", [this] {
        struct Settle {
            AdtHost& host; bool ok = false; std::string error = "the server stopped unexpectedly";
            ~Settle() {
                if (ok) { host.state_.store(State::Idle); return; }
                { std::lock_guard<std::mutex> lk(host.mutex_); host.error_ = error; }
                host.note(error);
                host.state_.store(State::Failed);
            }
        } settle{*this};
        std::string error;
        settle.ok = server_->serve(config_, stop_, error,
                                   [this](const std::string& line) { note(line); });
        if (!settle.ok) settle.error = error;
    });
    return true;
#else
    // The browser has neither serial devices nor threads: say so instead of
    // spawning one (a std::thread there aborts the whole module).
    (void)config;
    { std::lock_guard<std::mutex> lk(mutex_); error_ = "not available in the browser: no serial ports"; }
    state_.store(State::Failed);
    return true;
#endif
}

void AdtHost::stop()
{
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
    if (state_.load() == State::Serving) state_.store(State::Idle);
}

std::string AdtHost::lastError() const
{
    std::lock_guard<std::mutex> lk(mutex_);
    return error_;
}

std::vector<std::string> AdtHost::log() const
{
    std::lock_guard<std::mutex> lk(mutex_);
    return log_;
}

void AdtHost::note(const std::string& line)
{
    std::lock_guard<std::mutex> lk(mutex_);
    if (log_.size() >= kMaxLog) log_.erase(log_.begin());
    log_.push_back(line);
}

} // namespace pom2

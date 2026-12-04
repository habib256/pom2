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

// AdtHost — AdtServer on a thread of its own, for a window: start, stop, and
// what to show meanwhile (state, last error, the recent log lines, the
// counters). No ImGui, no emulated machine. `adt_server` drives AdtServer
// and its claim (the step this class takes before its thread), not the
// thread itself. docs/adt_server_plan.md, step 2.

#ifndef POM2_ADT_HOST_H
#define POM2_ADT_HOST_H

#include "AdtServer.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pom2 {

class AdtHost
{
public:
    enum class State { Idle, Serving, Failed };

    AdtHost() = default;
    ~AdtHost() { stop(); }
    AdtHost(const AdtHost&)            = delete;
    AdtHost& operator=(const AdtHost&) = delete;

    /// Start serving. False while a server is running (nothing changed), and
    /// when a volume is refused at its claim — one POM2 already uses, in a
    /// drive or served elsewhere (AdtServer::claim), decided here on the
    /// caller's thread: state() is then Failed and lastError() says which.
    /// Otherwise true, and the rest is read from state(): opening the port
    /// or the volumes happens on the thread, so a failure there shows up as
    /// Failed a moment later.
    bool start(const AdtServer::Config& config);
    /// Stop and join. Safe when idle. A Failed state is kept, with its error,
    /// until the next start.
    void stop();

    State       state() const { return state_.load(); }
    std::string lastError() const;
    /// The last lines the server said, oldest first (at most kMaxLog).
    std::vector<std::string> log() const;
    /// The running — or last — server's counters; null before the first start.
    const AdtServer::Counters* counters() const { return server_ ? &server_->counters() : nullptr; }
    const AdtServer::Config&   config() const { return config_; }

    static constexpr std::size_t kMaxLog = 64;

private:
    void note(const std::string& line);

    std::unique_ptr<AdtServer> server_;
    AdtServer::Config          config_;
    std::thread                thread_;
    std::atomic<bool>          stop_{false};
    std::atomic<State>         state_{State::Idle};
    mutable std::mutex         mutex_;        // error_ and log_
    std::string                error_;
    std::vector<std::string>   log_;
};

} // namespace pom2

#endif // POM2_ADT_HOST_H

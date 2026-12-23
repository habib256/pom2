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
// what to show meanwhile (state, last error, the recent log lines, what the
// engine is doing), and the Speediboot button. No ImGui, no emulated machine. `adt_server` drives AdtServer
// and its claim (the step this class takes before its thread), not the
// thread itself. docs/adt_server_plan.md, step 2.

#ifndef POM2_ADT_HOST_H
#define POM2_ADT_HOST_H

#include "adtpro/AdtAudioBootstrap.h"
#include "adtpro/AdtAudioLink.h"
#include "adtpro/AdtServer.h"
#include "adtpro/AdtUdpLink.h"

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
    /// caller's thread: state() is then Failed and lastError() says which. The
    /// same when the system has no thread to give.
    /// Otherwise true, and the rest is read from state(): opening the port
    /// or the volumes happens on the thread, so a failure there shows up as
    /// Failed a moment later.
    bool start(const AdtServer::Config& config);

    /// What carries the server that runs (or ran last).
    enum class Transport { Serial, Udp, Audio };
    /// The same server on a UDP socket (AdtUdpLink.h: ADTPro's Ethernet
    /// client, port 6502). `config.port`/`baud`/`bootBaud`/`hardwareFlow`
    /// are not read. Returns as start() does; a bind failure shows up as
    /// Failed a moment later.
    bool startUdp(const AdtServer::Config& config, const AdtUdpLink::Config& udp);
    /// The same server on the host's sound card (AdtAudioLink.h: ADTPro's
    /// cassette client). The devices are opened on the thread: one that is
    /// missing shows up as Failed a moment later, lastError() naming it.
    /// The inputs and outputs to offer: AudioCaptureDevice::listInputs(),
    /// AudioLineOutput::listOutputs().
    bool startAudio(const AdtServer::Config& config, const AdtAudioLink::Config& audio);
    /// The same over a link the caller built (tests).
    bool startOn(const AdtServer::Config& config, std::unique_ptr<AdtLink> link,
                 Transport transport);
    Transport transport() const { return transport_; }
    /// The UDP socket's state (empty unless transport() is Udp).
    AdtUdpLink::Status udpStatus() const { return udp_ ? udp_->status() : AdtUdpLink::Status{}; }
    /// The sound card's state — the input level meter, what is playing
    /// (empty unless transport() is Audio).
    AdtAudioLink::Status audioStatus() const { return audio_ ? audio_->status() : AdtAudioLink::Status{}; }
    /// Play a bootstrap file to the Apple's cassette IN (AdtAudioBootstrap.h),
    /// the Monitor waiting in `file.readCommand()`. `sent`, when given, gets
    /// the file (its commands, its length). False with `error` when the
    /// server is not on the sound card, the file is missing, or another
    /// transmission waits.
    bool sendAudioBootstrap(AdtAudioBoot which, std::string& error, AdtAudioBootFile* sent = nullptr);
    /// Stop a transmission being played.
    void cancelAudioSend() { if (audio_) audio_->cancelSend(); }
    /// Stop and join. Safe when idle. A Failed state is kept, with its error,
    /// until the next start.
    void stop();

    State       state() const { return state_.load(); }
    std::string lastError() const;
    /// The last lines the server said, oldest first (at most kMaxLog).
    std::vector<std::string> log() const;
    /// What the running — or last — server's engine is doing; empty before
    /// the first start.
    AdtEngine::Status status() const { return server_ ? server_->status() : AdtEngine::Status{}; }
    /// The file VSDrive drive `drive` (0 or 1) is really served from — the
    /// `.guest-…` copy once a write was diverted — and whether it is served
    /// read-only in effect. Empty / false before the first start.
    std::string vsDrivePath(std::size_t drive) const { return server_ ? server_->vsDrivePath(drive) : std::string{}; }
    bool vsDriveReadOnly(std::size_t drive) const { return server_ && server_->vsDriveReadOnly(drive); }
    /// Type the Speediboot loader (AdtServer::startLoader). False with
    /// `error` when not serving or when no ADTPro distribution is loaded.
    bool startLoader(std::string& error);
    const AdtServer::Config& config() const { return config_; }

    static constexpr std::size_t kMaxLog = 64;

private:
    void note(const std::string& line);

    bool launch(const AdtServer::Config& config, std::unique_ptr<AdtLink> link);

    std::unique_ptr<AdtServer> server_;
    // The link of a server that is not on a serial port; kept, with its last
    // status, until the next start. The typed pointers alias it.
    std::unique_ptr<AdtLink>   link_;
    AdtUdpLink*                udp_ = nullptr;
    AdtAudioLink*              audio_ = nullptr;
    Transport                  transport_ = Transport::Serial;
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

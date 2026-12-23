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

#include "adtpro/AdtHost.h"

#include "ThreadGuard.h"

namespace pom2 {

bool AdtHost::start(const AdtServer::Config& config)
{
    if (state_.load() == State::Serving) return false;
    stop();
    transport_ = Transport::Serial;
    udp_ = nullptr;
    audio_ = nullptr;
    return launch(config, nullptr);
}

bool AdtHost::startUdp(const AdtServer::Config& config, const AdtUdpLink::Config& udp)
{
    if (state_.load() == State::Serving) return false;
    stop();
    auto link = std::make_unique<AdtUdpLink>(udp);
    AdtUdpLink* raw = link.get();
    const bool ok = startOn(config, std::move(link), Transport::Udp);
    udp_ = raw;
    return ok;
}

bool AdtHost::startAudio(const AdtServer::Config& config, const AdtAudioLink::Config& audio)
{
    if (state_.load() == State::Serving) return false;
    stop();
    auto link = std::make_unique<AdtAudioLink>(
        audio, makeAdtHostAudioPort(audio.inputDevice, audio.outputDevice));
    AdtAudioLink* raw = link.get();
    const bool ok = startOn(config, std::move(link), Transport::Audio);
    audio_ = raw;
    return ok;
}

bool AdtHost::startOn(const AdtServer::Config& config, std::unique_ptr<AdtLink> link, Transport transport)
{
    if (state_.load() == State::Serving || !link) return false;
    stop();
    transport_ = transport;
    udp_ = nullptr;
    audio_ = nullptr;
    return launch(config, std::move(link));
}

bool AdtHost::sendAudioBootstrap(AdtAudioBoot which, std::string& error, AdtAudioBootFile* sent)
{
    if (state_.load() != State::Serving || !audio_) {
        error = "Start the server on the sound card first.";
        return false;
    }
    AdtAudioBootFile file;
    if (!loadAdtAudioBootFile(which, file, error)) return false;
    if (!audio_->sendFile(file.bytes, adtaudio::kBootstrapLeaderCycles)) {
        error = "Another transmission is waiting to be played.";
        return false;
    }
    note("playing " + file.title + " (" + file.fileName + "): on the Apple II, " + file.readCommand());
    if (sent) *sent = std::move(file);
    return true;
}

bool AdtHost::launch(const AdtServer::Config& config, std::unique_ptr<AdtLink> link)
{
    // The thread is joined (stop(), by every caller) before the link it
    // used is replaced.
    link_ = std::move(link);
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
    const bool started = startGuardedThread(thread_, "ADT", [this] {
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
        const auto say = [this](const std::string& line) { note(line); };
        settle.ok = link_ ? server_->serveOn(config_, *link_, stop_, error, say)
                          : server_->serve(config_, stop_, error, say);
        if (!settle.ok) settle.error = error;
    });
    if (!started) {
        // Nothing will run serve(), which drops the claim: dropped here.
        server_->releaseClaims();
        const std::string refusal = "the system has no thread for the server";
        { std::lock_guard<std::mutex> lk(mutex_); error_ = refusal; }
        note(refusal);
        state_.store(State::Failed);
    }
    return started;
#else
    // The browser has neither serial devices nor threads: say so instead of
    // spawning one (a std::thread there aborts the whole module).
    (void)config;
    { std::lock_guard<std::mutex> lk(mutex_); error_ = "not available in the browser: no serial ports, sockets or audio input"; }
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

bool AdtHost::startLoader(std::string& error)
{
    if (state_.load() != State::Serving || !server_) {
        error = "Start the server first.";
        return false;
    }
    return server_->startLoader(error);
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

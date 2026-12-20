// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/AdtMachineTransport.h"

#include "adtpro/AdtVolumeClaim.h"

#include "SuperSerialCard.h"

#include "Logger.h"

#include <memory>
#include <string>
#include <vector>

namespace pom2 {
namespace {

// POM2's ADTPro server for the Apple II INSIDE POM2 — a peripheral of the
// MACHINE, not a peer in the world outside it (the host-pacing law,
// HostPacing.h). The card hands each byte over as it leaves the 6551,
// counted in the machine's cycles, and takes the answers back at the line's
// rate (SerialMachinePeer, SuperSerialCard::serviceMachinePeer).
//
// Until 2026-12-08 this was a VSDrive server only; it is now the whole
// ADTPro server (AdtEngine.h): VSDrive, the client's disk transfers and
// Speediboot, on the same line. What it does on the CPU thread is memory
// only: a VSDrive read or write answers from the volumes' memory copies at
// once (the same exchange, to the cycle, at any pacing), and a write is
// committed to its file by the engine's worker, in order, off the machine's
// lock — a failed commit retried every second, a file another program
// changed diverted to a `.guest-<timestamp>` copy (VsDriveProtocol::
// commitBlock). The disk transfers read and write files on that worker too:
// their answers arrive once the file work is done, a moment of host time
// the guest sees as the server's latency — as with any real server, whose
// disk is outside the machine.
class AdtMachineTransport final : public SuperSerialTransport, public SerialMachinePeer
{
public:
    explicit AdtMachineTransport(SuperSerialCard& card) : card_(card) {}
    ~AdtMachineTransport() override { stop(); }

    bool prepare(const AdtEngine::Config& config, std::string& error)
    {
        config_ = config;
        // Opened here (the volumes read whole), started in start().
        return open(error);
    }

    bool start(uint16_t) override
    {
#ifdef __EMSCRIPTEN__
        // No pthreads in the browser: the engine's worker would abort the
        // module. The window hides the server there.
        return false;
#else
        if (running_) return true;
        if (!engine_.isOpen()) {
            // A restart (a refused session load stops every host worker and
            // starts them again): the guest goes on with the volume it was
            // WRITING, which is the `.guest-…` copy once a drive was
            // diverted — not the file another program changed. Reopening
            // the name first given served the guest a volume its ProDOS
            // state did not come from (bug hunt 2026-12-08).
            for (std::size_t d = 0; d < config_.volumes.size(); ++d)
                if (!config_.volumes[d].empty())
                    if (std::string now = engine_.vsDrivePath(d); !now.empty())
                        config_.volumes[d] = now;
            std::string error;
            if (!open(error)) {
                log().warn("ADTPro", "the server could not restart: " + error);
                return false;
            }
        }
        running_ = true;
        card_.onTransportConnected();
        card_.attachMachinePeer(this);
        return true;
#endif
    }

    void stop() override
    {
        if (!running_ && !engine_.isOpen()) return;
        // The CPU thread stops reaching this peer before anything else goes.
        card_.attachMachinePeer(nullptr);
        engine_.close();   // every VSDrive write already answered is committed
        claim_.release();  // after the last commit: the files are free again
        if (running_) card_.onTransportDisconnected();
        running_ = false;
    }

    bool isListening() const override { return running_; }
    uint16_t port() const override { return 0; }
    bool isVsDrive() const override { return true; }
    std::string vsDrivePath(int drive) const override
    {
        // The copy once the drive is diverted: the settings then name the
        // guest's volume, as a diverted hard disk's key does.
        return drive >= 0 && drive < 2 ? engine_.vsDrivePath(static_cast<std::size_t>(drive))
                                       : std::string{};
    }
    bool vsDriveReadOnly(int drive) const override
    {
        // What the engine opened, not what was asked: a volume whose file
        // is read-only on the host is served read-only whatever the tick.
        return drive >= 0 && drive < 2 && engine_.vsDriveReadOnly(static_cast<std::size_t>(drive));
    }
    AdtEngine* adtEngine() override { return &engine_; }
    std::string adtFolder() const override { return config_.folder; }

    // SerialMachinePeer: the CPU thread, the card's buffer lock held.
    void receiveFromGuest(uint8_t byte, std::vector<uint8_t>&) override
    {
        engine_.feed(&byte, 1);
    }
    void pollToGuest(std::vector<uint8_t>& out, std::size_t room, double seconds) override
    {
        engine_.take(out, room, seconds);
    }
    std::size_t pendingToGuest() const override { return engine_.pendingAnswers(); }
    bool hostWorkInFlight() const override { return engine_.working(); }

private:
    /// Claim the volumes, then read them: one image, one writer
    /// (AdtVolumeClaim.h). Called off `stateMutex` by every caller — the
    /// window's Start, the launch restore, a restart after a refused
    /// session load — as the claim's lock files and the volumes' read ask.
    bool open(std::string& error)
    {
        if (!claim_.claim(config_.volumes, kServedBy, error)) return false;
        if (engine_.open(config_, error, [](const std::string& line) { log().info("ADTPro", line); }))
            return true;
        claim_.release();
        return false;
    }

    static constexpr const char* kServedBy =
        "the ADTPro Server (Tools > ADTPro Server), for the Apple II in POM2 (serial port)";

    SuperSerialCard& card_;
    AdtVolumeClaim claim_;
    AdtEngine::Config config_;
    AdtEngine engine_;
    bool running_ = false;
};

} // namespace

std::unique_ptr<SuperSerialTransport> makeAdtTransport(
    SuperSerialCard& card, const AdtEngine::Config& config, std::string& error)
{
    auto transport = std::make_unique<AdtMachineTransport>(card);
    if (!transport->prepare(config, error)) return {};
    return transport;
}

std::unique_ptr<SuperSerialTransport> makeVsDriveTransport(
    SuperSerialCard& card, const std::array<std::string, 2>& paths,
    std::string& error, const std::array<bool, 2>& readOnly)
{
    AdtEngine::Config config;
    config.volumes = paths;
    config.readOnly = readOnly;
    if (paths[0].empty() && paths[1].empty()) {
        error = "Select at least one ProDOS image.";
        return {};
    }
    return makeAdtTransport(card, config, error);
}

} // namespace pom2

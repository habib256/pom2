// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "VsDriveTransport.h"

#include "SuperSerialCard.h"
#include "ThreadGuard.h"
#include "VsDriveProtocol.h"

#include "Logger.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pom2 {
namespace {

// POM2's own VSDrive server — a peripheral of the MACHINE, not a peer in the
// world outside it (the host-pacing law, HostPacing.h). Until 2026-11-30 a
// thread drained the card's transmit ring on the host's clock and dropped
// the answer into the receive ring whenever it was ready: at x2 a block came
// back in half the guest's time, and the instant it arrived depended on the
// host. Now the card hands each byte over as it leaves the 6551, counted in
// the machine's cycles, and sends the answer back at the line's rate
// (SerialMachinePeer, SuperSerialCard::serviceMachinePeer): the same
// exchange, to the cycle, at any pacing.
//
// The images are served from memory (VsDriveProtocol::open reads them
// whole), so the CPU thread does no file I/O. A write lands in that copy at
// once and is committed to the file — flushed and synced — by this
// transport's writer thread, in order, off the machine's lock; a failed
// commit is retried every second and logged. The guest is told "written"
// when the block is in the copy: the same contract as the block devices'
// autosave (CLAUDE.md "HDV/CFFA/SmartPort block images autosave"), and the
// same answer when the file was changed by another program meanwhile: it is
// never written, and the drive is diverted — the memory copy, every write
// already answered included, goes whole to `<name>.guest-<timestamp><ext>`
// beside it, and the queue goes on into that copy (VsDriveProtocol::
// commitBlock). Until 2026-12-04 the drive refused writes instead, and the
// ones still queued — answered "written" — were dropped. A transport stopped
// while commits still fail saves the volume a last time (MediaRescue.h).
class VsDriveTransport final : public SuperSerialTransport, public SerialMachinePeer
{
public:
    explicit VsDriveTransport(SuperSerialCard& card) : card_(card) {}
    ~VsDriveTransport() override { stop(); }

    bool prepare(const std::array<std::string, 2>& paths,
                 const std::array<bool, 2>& readOnly, std::string& error)
    {
        if (!protocol_.open(paths, readOnly, error)) return false;
        protocol_.setWriteSink([this](std::size_t drive, uint32_t block, const uint8_t* data) {
            Pending p;
            p.drive = drive;
            p.block = block;
            std::copy_n(data, p.data.size(), p.data.begin());
            {
                std::lock_guard<std::mutex> lk(writeMtx_);
                writes_.push_back(p);
            }
            writeCv_.notify_one();
            return true;
        });
        return true;
    }

    bool start(uint16_t) override
    {
#ifdef __EMSCRIPTEN__
        // No pthreads in the browser: std::thread throws into a build with
        // no landing pads and abort()s the module. The panel hides VSDrive
        // there, and this keeps any other caller (DevicePanelCoordinator's
        // start command) from reaching the spawn (key_chord_policy scan).
        return false;
#else
        if (running_) return true;
        protocol_.resetPacket();
        {
            std::lock_guard<std::mutex> lk(writeMtx_);
            stopRequested_ = false;
        }
        running_ = true;
        card_.onTransportConnected();
        card_.attachMachinePeer(this);
        writer_ = guardedThread("VSDrive", [this] { runWriter(); });
        return true;
#endif
    }

    void stop() override
    {
        if (!running_ && !writer_.joinable()) return;
        // The CPU thread stops reaching this peer before anything else goes.
        card_.attachMachinePeer(nullptr);
        {
            std::lock_guard<std::mutex> lk(writeMtx_);
            stopRequested_ = true;
        }
        writeCv_.notify_all();
        if (writer_.joinable()) writer_.join();   // every queued block committed (or reported)
        card_.onTransportDisconnected();
        running_ = false;
    }

    bool isListening() const override { return running_; }
    uint16_t port() const override { return 0; }
    bool isVsDrive() const override { return true; }
    std::string vsDrivePath(int drive) const override
    {
        // The copy once the drive is diverted: the settings then name the
        // guest's volume, as a diverted hard disk's key does.
        return drive >= 0 && drive < 2 ? protocol_.servedPath(static_cast<std::size_t>(drive))
                                       : std::string{};
    }
    bool vsDriveReadOnly(int drive) const override
    {
        return drive >= 0 && drive < 2 && protocol_.readOnly()[drive];
    }

    // SerialMachinePeer: the CPU thread, the card's buffer lock held.
    void receiveFromGuest(uint8_t byte, std::vector<uint8_t>& replies) override
    {
        protocol_.feed(&byte, 1, replies);
    }

private:
    struct Pending {
        std::size_t drive = 0;
        uint32_t block = 0;
        std::array<uint8_t, 512> data{};
    };

    void runWriter()
    {
        std::unique_lock<std::mutex> lk(writeMtx_);
        for (;;) {
            writeCv_.wait(lk, [this] { return stopRequested_ || !writes_.empty(); });
            if (writes_.empty()) {
                if (stopRequested_) break;
                continue;
            }
            const Pending p = writes_.front();
            lk.unlock();
            const bool ok = protocol_.commitBlock(p.drive, p.block, p.data.data());
            lk.lock();
            // A file another program changed is a commit like any other: the
            // protocol diverts the drive to a copy and writes the block
            // there (true), or could not write the copy (false: retried,
            // the guest's writes whole in the memory copy meanwhile).
            if (ok) {
                writes_.pop_front();
                failing_ = false;
                continue;
            }
            if (!failing_)
                log().warn("VSDrive", "drive " + std::to_string(p.drive + 1) + ": block " +
                                      std::to_string(p.block) +
                                      " could not be written to the image (retrying every second)");
            failing_ = true;
            if (stopRequested_) {
                // Not retried for ever: the blocks still queued were answered
                // "written", and the memory copy holds them. Each drive they
                // belong to goes, whole, to a last copy (MediaRescue.h: beside
                // its file or in the host's rescue folder, logged at ERROR).
                // The CPU thread no longer reaches the protocol (stop).
                std::array<bool, 2> owed{};
                for (const Pending& q : writes_)
                    if (q.drive < owed.size()) owed[q.drive] = true;
                writes_.clear();
                lk.unlock();
                for (std::size_t d = 0; d < owed.size(); ++d)
                    if (owed[d])
                        protocol_.rescueUnsaved(d, "VSDrive stopped while its writes still "
                                                   "could not be saved");
                lk.lock();
                break;
            }
            writeCv_.wait_for(lk, std::chrono::seconds(1), [this] { return stopRequested_; });
        }
    }

    SuperSerialCard& card_;
    VsDriveProtocol protocol_;
    std::atomic<bool> running_{false};
    std::thread writer_;
    std::mutex writeMtx_;
    std::condition_variable writeCv_;
    std::deque<Pending> writes_;
    bool stopRequested_ = false;   // writeMtx_
    bool failing_ = false;         // writeMtx_
};

} // namespace

std::unique_ptr<SuperSerialTransport> makeVsDriveTransport(
    SuperSerialCard& card, const std::array<std::string, 2>& paths,
    std::string& error, const std::array<bool, 2>& readOnly)
{
    auto transport = std::make_unique<VsDriveTransport>(card);
    if (!transport->prepare(paths, readOnly, error)) return {};
    return transport;
}

} // namespace pom2

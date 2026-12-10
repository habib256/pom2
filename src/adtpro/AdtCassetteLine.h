// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtCassetteLine — the ADTPro Server on the cassette jacks of the Apple II
// INSIDE POM2: ADTPro's "audio" transport with no sound in between. It is a
// CassetteLine (CassetteLine.h): the edges the guest writes at $C020 are
// timed in machine cycles and decoded (AdtAudioCodec.h), the engine's
// answers are encoded to edges and read back at $C060 — the deck is out of
// the circuit meanwhile. A peripheral of the MACHINE (the host-pacing law):
// every time here is the deck's cycle counter, never the host's clock.
//
// The exchange, as ADTPro's audio client makes it ([C] ADTPro 2.1.0
// `src/client/prodos/audio/audproto.asm` @ 3580637b): `aud_send` (:688-705)
// writes a short header, the sync bit, the request and a checksum with the
// Monitor's own routines, then `aud_receive` (:760-779) waits for an edge,
// lets 2 header units go by, and reads until the tone stops. So an answer
// starts at the first $C060 read after it is ready — the client is then in
// its wait, which has no timeout — and carries a 400-cycle leader (ADTPro's
// server sends 300; adtaudio::kPacketLeaderCycles says why).
// A bootstrap file (`sendFile`) starts the same way, at the Monitor's READ.
//
// THREADS. outputToggled / inputPositive: the CPU thread, `stateMutex` held,
// memory only. open / close: file I/O (the VSDrive volumes), with the lock
// RELEASED, before `CassetteDevice::setLine(this)` and after
// `setLine(nullptr)`. sendFile and status: any thread.

#ifndef POM2_ADT_CASSETTE_LINE_H
#define POM2_ADT_CASSETTE_LINE_H

#include "CassetteLine.h"
#include "adtpro/AdtAudioCodec.h"
#include "adtpro/AdtEngine.h"
#include "adtpro/AdtVolumeClaim.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace pom2 {

class AdtCassetteLine final : public CassetteLine
{
public:
    /// What the window shows; any thread.
    struct Status {
        uint64_t packetsIn = 0;        ///< transmissions decoded from the guest
        uint64_t packetsOut = 0;       ///< answers and files played to it
        uint64_t checksumErrors = 0;   ///< of packetsIn, with a bad tape checksum
        bool     sending = false;      ///< a transmission waits for the guest or is being read
        /// The transmission in hand is a FILE (`sendFile`), not an answer.
        bool     file = false;
        /// Its length and how much of it has gone by, in seconds of MACHINE
        /// time (0 and 0 when none; played stays 0 while the file waits for
        /// the Monitor's read). As of the guest's last look at the line.
        double   sendSeconds = 0.0, sentSeconds = 0.0;
    };

    /// `clockHz`: the cycles per second of the stamps the deck hands over —
    /// BEAM cycles, the crystal's clock, never an accelerated CPU's.
    explicit AdtCassetteLine(double clockHz = 1020484.0);
    ~AdtCassetteLine() override;

    bool open(const AdtEngine::Config& config, std::string& error);
    void close();
    AdtEngine&       engine() { return engine_; }
    const AdtEngine& engine() const { return engine_; }

    /// Play `bytes` to the guest as one tape transmission with a leader of
    /// `leaderCycles` 770 Hz cycles, from its next $C060 read on: a bootstrap
    /// file for the Monitor's `start.endR` (adtaudio::kBootstrapLeaderCycles).
    /// False while another transmission is waiting or playing.
    bool sendFile(const std::vector<uint8_t>& bytes, int leaderCycles);
    /// Give up the file waiting or being read (the user's Cancel): the line
    /// goes quiet, and the Monitor, if it was reading, ends in ERR or is
    /// stopped with Ctrl-Reset. Any thread.
    void cancelSend();
    Status status() const;
    /// The file VSDrive drive `drive` (0 or 1) is really served from — the
    /// `.guest-…` copy once diverted — and whether it is served read-only in
    /// effect (AdtEngine::vsDrivePath / vsDriveReadOnly). Any thread.
    std::string vsDrivePath(std::size_t drive) const { return engine_.vsDrivePath(drive); }
    bool        vsDriveReadOnly(std::size_t drive) const { return engine_.vsDriveReadOnly(drive); }

    // CassetteLine
    void outputToggled(uint64_t cycle) override;
    bool inputPositive(uint64_t cycle) override;

private:
    void startSending(std::vector<uint32_t> durations, uint64_t cycle, bool file);
    void dropSending();
    void feedEngine();
    /// The deck's counter moved back (a rewind, a Step Back landing or
    /// abandoned, an in-place session load, a CPU-side reset): every stamp
    /// above is in the old time. Drops what was in hand both ways.
    void noteTime(uint64_t cycle);

    const double clockHz_;
    AdtEngine    engine_;
    AdtVolumeClaim claim_;           // one image, one writer (AdtVolumeClaim.h)
    // From the guest (CPU thread).
    adtaudio::HalfCycleDecoder decoder_;
    uint64_t lastToggle_ = 0;
    bool     haveToggle_ = false;
    bool     heard_ = false;           // edges since the decoder was last told "silence"
    std::vector<uint8_t> scratch_;
    // To the guest (CPU thread).
    std::vector<uint32_t> tx_;         // half-cycles in machine cycles
    std::size_t txIndex_ = 0;
    uint64_t    txNextEdge_ = 0;
    bool        level_ = false;
    uint64_t    lastTake_ = 0;
    bool        haveTake_ = false;
    // A file queued by another thread, picked up at the next $C060 read.
    std::mutex            fileMutex_;
    std::vector<uint32_t> file_;
    std::atomic<bool>     fileWaiting_{false};
    // Counters.
    std::atomic<uint64_t> packetsIn_{0}, packetsOut_{0}, checksumErrors_{0};
    std::atomic<bool>     sending_{false};
    // The transmission in hand, for status(): its length and how far the
    // guest has read, in machine cycles; whether it is a file.
    uint64_t              txStart_ = 0;          // CPU thread
    std::atomic<uint64_t> sendTotal_{0}, sendPlayed_{0};
    std::atomic<bool>     fileInHand_{false};
    std::atomic<bool>     cancel_{false};        // cancelSend, taken by the CPU thread
    uint64_t              lastSeen_ = 0;         // the latest stamp seen (CPU thread)
    bool                  haveSeen_ = false;
};

} // namespace pom2

#endif // POM2_ADT_CASSETTE_LINE_H

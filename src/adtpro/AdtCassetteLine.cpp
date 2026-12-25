// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/AdtCassetteLine.h"

#include "HostIoEpoch.h"
#include "Logger.h"

#include <utility>

namespace pom2 {

AdtCassetteLine::AdtCassetteLine(double clockHz) : clockHz_(clockHz > 1.0 ? clockHz : 1020484.0) {}

AdtCassetteLine::~AdtCassetteLine() { close(); }

bool AdtCassetteLine::open(const AdtEngine::Config& config, std::string& error)
{
#ifdef __EMSCRIPTEN__
    // No pthreads in the browser: the engine's worker would abort the module.
    (void)config;
    error = "not available in the browser";
    return false;
#else
    // Claim the volumes, then read them (AdtVolumeClaim.h). Lock files and
    // whole-file reads: the caller is off `stateMutex`.
    if (!claim_.claim(config.volumes,
                      "the ADTPro Server (Tools > ADTPro Server), for the Apple II in POM2 (cassette sockets)", error)) return false;
    if (engine_.open(config, error, [](const std::string& line) { log().info("ADTPro", line); })) return true;
    claim_.release();
    return false;
#endif
}

void AdtCassetteLine::close()
{
    engine_.close();     // every VSDrive write already answered is committed
    claim_.release();    // after the last commit: the files are free again
}

AdtCassetteLine::Status AdtCassetteLine::status() const
{
    Status s;
    s.packetsIn = packetsIn_.load(std::memory_order_relaxed);
    s.packetsOut = packetsOut_.load(std::memory_order_relaxed);
    s.checksumErrors = checksumErrors_.load(std::memory_order_relaxed);
    const bool waiting = fileWaiting_.load(std::memory_order_relaxed);
    const bool playing = sending_.load(std::memory_order_relaxed) && !cancel_.load(std::memory_order_relaxed);
    s.sending = waiting || playing;
    if (s.sending) {
        s.file = fileInHand_.load(std::memory_order_relaxed);
        s.sendSeconds = static_cast<double>(sendTotal_.load(std::memory_order_relaxed)) / clockHz_;
        s.sentSeconds = playing ? static_cast<double>(sendPlayed_.load(std::memory_order_relaxed)) / clockHz_ : 0.0;
        if (s.sentSeconds > s.sendSeconds) s.sentSeconds = s.sendSeconds;
    }
    return s;
}

void AdtCassetteLine::cancelSend()
{
    std::lock_guard<std::mutex> lk(fileMutex_);
    // A file that waits is dropped here; one being read is dropped by the
    // CPU thread at the guest's next access (it owns the edges).
    file_.clear();
    fileWaiting_.store(false);
    if (sending_.load() && fileInHand_.load()) cancel_.store(true);
}

void AdtCassetteLine::dropSending()
{
    tx_.clear();
    txIndex_ = 0;
    sending_.store(false, std::memory_order_relaxed);
}

bool AdtCassetteLine::sendFile(const std::vector<uint8_t>& bytes, int leaderCycles)
{
    if (bytes.empty()) return false;
    std::vector<uint32_t> durations = adtaudio::toMachineCycles(
        adtaudio::encodeHalfCycles(bytes.data(), bytes.size(), leaderCycles), clockHz_);
    uint64_t total = 0;
    for (uint32_t d : durations) total += d;
    std::lock_guard<std::mutex> lk(fileMutex_);
    if (fileWaiting_.load() || (sending_.load() && !cancel_.load())) return false;
    file_ = std::move(durations);
    sendTotal_.store(total);
    sendPlayed_.store(0);
    fileInHand_.store(true);
    fileWaiting_.store(true);
    return true;
}

void AdtCassetteLine::noteTime(uint64_t cycle)
{
    if (haveSeen_ && cycle < lastSeen_) {
        // Every stamp is in the old time. Kept, a transmission waited for
        // the counter to climb back to its next edge — minutes to hours of
        // machine time — and refused every answer and file meanwhile (bug
        // hunt 2026-12-09). The guest's side retries; the user replays a file.
        if (fileInHand_.load(std::memory_order_relaxed) && sending_.load(std::memory_order_relaxed))
            log().info("ADTPro", "cassette: the machine went back in time; the file being played is dropped");
        dropSending();
        decoder_.reset();
        haveToggle_ = false;
        haveTake_ = false;
        heard_ = false;
    }
    lastSeen_ = cycle;
    haveSeen_ = true;
}

void AdtCassetteLine::outputToggled(uint64_t cycle)
{
    // A Step Back replay runs instructions the server already heard: it
    // must not hear them twice (HostIoEpoch.h) — but it counts what it
    // would have sent, so a replay across it is abandoned, and a recording
    // of host input ends (bug hunt 2026-12-09: the line counted nothing).
    noteHostIo();
    if (HostReplayMute::active()) return;
    noteTime(cycle);
    if (cancel_.exchange(false)) dropSending();
    // The guest's reader also toggles the output: its "delay" before a read
    // is the header routine ([C] $FF00-$FF02, audproto.asm:764-765). That is
    // a leader with no sync bit, which the decoder drops at the silence.
    // A transmission whose last edge alone was never fetched (the Monitor
    // stops reading at the checksum) is over once the guest writes.
    if (txIndex_ > 0 && txIndex_ >= tx_.size()) {
        tx_.clear();
        txIndex_ = 0;
    }
    if (haveToggle_ && cycle >= lastToggle_)
        decoder_.push(static_cast<double>(cycle - lastToggle_) / clockHz_);
    lastToggle_ = cycle;
    haveToggle_ = true;
    heard_ = true;
    feedEngine();
}

void AdtCassetteLine::feedEngine()
{
    // The bytes as they arrive (HalfCycleDecoder::drain): a request that
    // expects no answer is not followed by a read of the line.
    scratch_.clear();
    decoder_.drain(scratch_);
    if (!scratch_.empty()) engine_.feed(scratch_.data(), scratch_.size());
    adtaudio::Packet p;
    while (decoder_.take(p)) {
        packetsIn_.fetch_add(1, std::memory_order_relaxed);
        // A bad tape checksum is counted, and the bytes are read all the
        // same, as ADTPro's server reads them ([D] CaptureThread has no
        // checksum test @ 3580637b): the protocol's own checks decide, and
        // a damaged data packet ends the copy (endOfPacket).
        if (!p.checksumOk) checksumErrors_.fetch_add(1, std::memory_order_relaxed);
        if (p.streamed < p.bytes.size())
            engine_.feed(p.bytes.data() + p.streamed, p.bytes.size() - p.streamed);
        engine_.endOfPacket();
    }
}

void AdtCassetteLine::startSending(std::vector<uint32_t> durations, uint64_t cycle, bool file)
{
    tx_ = std::move(durations);
    txIndex_ = 0;
    if (tx_.empty()) return;
    uint64_t total = 0;
    for (uint32_t d : tx_) total += d;
    txStart_ = cycle;
    sendTotal_.store(total, std::memory_order_relaxed);
    sendPlayed_.store(0, std::memory_order_relaxed);
    fileInHand_.store(file, std::memory_order_relaxed);
    txNextEdge_ = cycle + tx_[0];
    txIndex_ = 1;
    sending_.store(true, std::memory_order_relaxed);
    packetsOut_.fetch_add(1, std::memory_order_relaxed);
}

bool AdtCassetteLine::inputPositive(uint64_t cycle)
{
    if (HostReplayMute::active()) {
        // See outputToggled. A transmission in hand is bytes coming IN from
        // the server: the original run took them here.
        if (txIndex_ > 0 && !tx_.empty()) noteHostExchange();
        return level_;
    }
    noteTime(cycle);
    if (cancel_.exchange(false)) dropSending();
    // 1. The guest stopped writing: what it sent is a packet.
    if (heard_ && haveToggle_ && cycle >= lastToggle_ &&
        static_cast<double>(cycle - lastToggle_) / clockHz_ > adtaudio::HalfCycleDecoder::kQuiet) {
        decoder_.silence();
        heard_ = false;
        haveToggle_ = false;
        feedEngine();
    }

    // 2. A transmission in hand: the edges due by now.
    if (txIndex_ > 0 && !tx_.empty()) {
        while (cycle >= txNextEdge_) {
            level_ = !level_;
            noteHostExchange();      // an edge of the server's answer reached the guest
            if (txIndex_ >= tx_.size()) {
                tx_.clear();
                txIndex_ = 0;
                sending_.store(false, std::memory_order_relaxed);
                break;
            }
            txNextEdge_ += tx_[txIndex_++];
            // Only the tail's edge is left: the reader has all it wanted
            // (the Monitor stops reading at the checksum and may never
            // look again), so the line is free for the next transmission.
            if (txIndex_ >= tx_.size()) sending_.store(false, std::memory_order_relaxed);
        }
        sendPlayed_.store(cycle >= txStart_ ? cycle - txStart_ : 0, std::memory_order_relaxed);
        lastTake_ = cycle;
        haveTake_ = true;
        return level_;
    }

    // 3. Nothing playing: a file queued for the Monitor, else the engine's
    //    next answer, told how much MACHINE time went by.
    if (fileWaiting_.load(std::memory_order_relaxed)) {
        // Taken and started under one lock: a Cancel then sees the file
        // either waiting or in hand. Started after the unlock, a Cancel in
        // between saw neither and the whole file played (bug hunt 2026-12-09).
        std::lock_guard<std::mutex> lk(fileMutex_);
        std::vector<uint32_t> durations = std::move(file_);
        file_.clear();
        fileWaiting_.store(false);
        // Dropped by a Cancel between the test and the lock: nothing to play.
        if (durations.empty()) return level_;
        startSending(std::move(durations), cycle, true);
        noteHostExchange();
        return level_;
    }
    const double seconds =
        haveTake_ && cycle >= lastTake_ ? static_cast<double>(cycle - lastTake_) / clockHz_ : 0.0;
    lastTake_ = cycle;
    haveTake_ = true;
    if (!engine_.isOpen()) return level_;
    std::vector<uint8_t> out;
    engine_.take(out, 1u << 16, seconds);
    if (!out.empty()) noteHostExchange();
    if (!out.empty())
        startSending(adtaudio::toMachineCycles(
                         adtaudio::encodeHalfCycles(out.data(), out.size(), adtaudio::kPacketLeaderCycles),
                         clockHz_),
                     cycle, false);
    return level_;
}

} // namespace pom2

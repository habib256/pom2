// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/AdtAudioLink.h"

#include "AudioCaptureDevice.h"
#include "AudioLineOutput.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

namespace pom2 {

// ── the host's sound card ────────────────────────────────────────────────

namespace {

class HostAudioPort final : public AdtAudioPort
{
public:
    HostAudioPort(std::string in, std::string out) : inName_(std::move(in)), outName_(std::move(out)) {}
    ~HostAudioPort() override { close(); }

    bool open(std::string& error) override
    {
        if (!output_.open(outName_, 0, error)) return false;
        if (!input_.open(inName_, 0, error)) {
            output_.close();
            return false;
        }
        return true;
    }
    void close() override
    {
        input_.close();
        output_.close();
    }
    uint32_t inputRate() const override { return input_.sampleRate(); }
    uint32_t outputRate() const override { return output_.sampleRate(); }
    std::string inputName() const override { return input_.deviceName(); }
    std::string outputName() const override { return output_.deviceName(); }
    std::size_t read(float* out, std::size_t max) override { return input_.read(out, max); }
    std::size_t write(const float* samples, std::size_t count) override { return output_.write(samples, count); }
    std::size_t pendingOutput() const override { return output_.pending(); }
    bool lost(std::string& why) const override
    {
        if (input_.lost()) { why = "the audio input \"" + input_.deviceName() + "\" went away"; return true; }
        if (output_.lost()) { why = "the audio output \"" + output_.deviceName() + "\" went away"; return true; }
        return false;
    }
    bool inputDigitallySilent() const override { return input_.onlyDigitalSilence(); }

private:
    std::string        inName_, outName_;
    AudioCaptureDevice input_;
    AudioLineOutput    output_;
};

} // namespace

std::unique_ptr<AdtAudioPort> makeAdtHostAudioPort(const std::string& inputDevice,
                                                   const std::string& outputDevice)
{
    return std::make_unique<HostAudioPort>(inputDevice, outputDevice);
}

// ── the link ─────────────────────────────────────────────────────────────

AdtAudioLink::AdtAudioLink(const Config& config, std::unique_ptr<AdtAudioPort> port)
    : config_(config), port_(std::move(port))
{
    config_.volume = std::clamp(config_.volume, 0.01f, 1.0f);
}

AdtAudioLink::~AdtAudioLink() { close(); }

AdtAudioLink::Status AdtAudioLink::status() const
{
    std::lock_guard<std::mutex> lk(mutex_);
    return status_;
}

bool AdtAudioLink::sendFile(const std::vector<uint8_t>& bytes, int leaderCycles)
{
    if (bytes.empty()) return false;
    std::lock_guard<std::mutex> lk(mutex_);
    if (fileWaiting_ || !status_.open) return false;
    file_ = bytes;
    fileLeader_ = leaderCycles;
    fileWaiting_ = true;
    return true;
}

void AdtAudioLink::cancelSend()
{
    // Cancel is for a FILE (the window's bar): one that waits is dropped
    // here, one being played by the pump. An engine answer in hand plays
    // out — cut, it left the Apple II a truncated packet while the waiting
    // bootstrap played in full after it (bug hunt 2026-12-09).
    std::lock_guard<std::mutex> lk(mutex_);
    file_.clear();
    fileWaiting_ = false;
    cancel_.store(true);
}

bool AdtAudioLink::open(std::string& error, const AdtEngine::Log& log)
{
    close();
    log_ = log;
    if (!port_) {
        error = "no sound card";
        return false;
    }
    if (!port_->open(error)) return false;
    if (port_->inputRate() == 0 || port_->outputRate() == 0) {
        error = "the sound card gave no sample rate";
        port_->close();
        return false;
    }
    slicer_ = std::make_unique<adtaudio::SampleSlicer>(port_->inputRate());
    decoder_.reset();
    tx_.clear();
    txPos_ = 0;
    turnaround_ = 0.0;
    lastPending_ = 0;
    stalled_ = 0.0;
    playing_ = false;
    saidSilent_ = false;
    cancel_.store(false);
    {
        std::lock_guard<std::mutex> lk(mutex_);
        status_ = Status{};
        status_.open = true;
        status_.input = port_->inputName();
        status_.output = port_->outputName();
        status_.inputRate = port_->inputRate();
        status_.outputRate = port_->outputRate();
        fileWaiting_ = false;
    }
    if (log_)
        log_("listening on \"" + port_->inputName() + "\" (" + std::to_string(port_->inputRate()) +
             " Hz), playing on \"" + port_->outputName() + "\" (" + std::to_string(port_->outputRate()) + " Hz)");
    return true;
}

void AdtAudioLink::tellPlaying(bool playing)
{
    if (playing == toldPlaying_) return;
    toldPlaying_ = playing;
    if (config_.onPlaying) config_.onPlaying(playing);
}

void AdtAudioLink::close()
{
    tellPlaying(false);
    playing_ = false;
    if (port_) port_->close();
    slicer_.reset();
    std::lock_guard<std::mutex> lk(mutex_);
    status_.open = false;
    status_.playing = status_.carrier = status_.receiving = false;
    fileWaiting_ = false;
}

bool AdtAudioLink::pump(AdtEngine& engine, double seconds, const std::atomic<bool>&, std::string& error)
{
    if (!port_ || !slicer_) {
        error = "the sound card is not open";
        return false;
    }
    if (std::string why; port_->lost(why)) {
        error = why;
        return false;
    }

    // 1. What the input heard. It is always sliced — the level meter lives
    //    on it — and thrown away while POM2 itself plays.
    float buf[4096];
    bool heard = false;
    for (int i = 0; i < 64; ++i) {
        const std::size_t n = port_->read(buf, sizeof buf / sizeof buf[0]);
        if (n == 0) break;
        heard = true;
        slicer_->push(buf, n, decoder_);
    }
    uint64_t in = 0, bad = 0;
    adtaudio::Packet p;
    if (!playing_) {
        // The bytes as they arrive, then what a finished transmission
        // still holds (HalfCycleDecoder::drain).
        std::vector<uint8_t> early;
        decoder_.drain(early);
        if (!early.empty()) engine.feed(early.data(), early.size());
    }
    while (decoder_.take(p)) {
        // Heard under POM2's own sound: not a request — unless its bytes
        // were already handed over before POM2 began to play, which is the
        // usual case of a request answered at once: its answer starts on
        // its checksum byte, 3 ms before the silence that ends it here.
        if (playing_ && p.streamed == 0) continue;
        ++in;
        // Read whatever its tape checksum says (AdtCassetteLine.cpp has why).
        if (!p.checksumOk) ++bad;
        if (playing_) continue;
        if (p.streamed < p.bytes.size()) engine.feed(p.bytes.data() + p.streamed, p.bytes.size() - p.streamed);
        engine.endOfPacket();
    }

    // 2. What POM2 plays: the transmission in hand, a piece at a time.
    if (cancel_.exchange(false) && playing_ && playingFile_) {
        tx_.clear();
        txPos_ = 0;
    }
    uint64_t out = 0;
    if (playing_) {
        // An output that stopped calling back without a word (a stalled
        // driver; AudioLineOutput::lost watches its callbacks too) leaves
        // its queue where it is: playing would never end, and nothing would
        // be heard again. Measured from what was queued after the last
        // writes, so a queue kept full by a long file still moves.
        const std::size_t queued = port_->pendingOutput();
        stalled_ = (lastPending_ > 0 && queued >= lastPending_) ? stalled_ + seconds : 0.0;
        if (stalled_ >= kOutputStallSeconds) {
            error = "the audio output \"" + port_->outputName() + "\" stopped playing: nothing of "
                    "the transmission left it for " + std::to_string(static_cast<int>(kOutputStallSeconds)) + " s";
            return false;
        }
        if (txPos_ < tx_.size()) txPos_ += port_->write(tx_.data() + txPos_, tx_.size() - txPos_);
        if (txPos_ >= tx_.size()) {
            if (port_->pendingOutput() > 0) turnaround_ = kTurnaroundSeconds;
            else turnaround_ -= seconds;
            if (turnaround_ <= 0.0) {
                playing_ = false;
                tx_.clear();
                tx_.shrink_to_fit();
                txPos_ = 0;
                decoder_.reset();          // what was heard meanwhile is not a request
                while (decoder_.take(p)) {}
            }
        }
    }
    std::vector<uint8_t> bytes;
    int leader = adtaudio::kPacketLeaderCycles;
    bool fromFile = false;
    if (!playing_) {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (fileWaiting_) {
                bytes = std::move(file_);
                file_.clear();
                leader = fileLeader_;
                fileWaiting_ = false;
                fromFile = !bytes.empty();
            }
        }
        if (bytes.empty()) engine.take(bytes, 1u << 16, seconds);
    } else {
        // Playing is not the Apple's silence (a 4-block packet lasts 12 s, the
        // limit was 15): nothing is taken, and no time passes.
        engine.take(bytes, 0, 0.0);
    }
    if (!bytes.empty()) {
        tx_.clear();
        // No silence after it: the client stops reading ~7 ms after the
        // last edge it hears (RDBIT's TIMEY runs out: 255 samples of 27
        // cycles, [C] audproto.asm:781-813 @ v_2_1_0), and its next
        // transmission's header (`aud_send`, HEADR with A=2, :688-690)
        // lasts 0.18-0.35 s before the sync bit, 256 long half-cycles at the
        // least (HalfCycleDecoder::kMinLeader): POM2 must be listening by
        // then (kTurnaroundSeconds).
        adtaudio::renderSamples(adtaudio::encodeHalfCycles(bytes.data(), bytes.size(), leader),
                                port_->outputRate(), config_.volume, tx_, 0.02, 0.0);
        txPos_ = port_->write(tx_.data(), tx_.size());
        turnaround_ = kTurnaroundSeconds;
        playing_ = true;
        playingFile_ = fromFile;
        stalled_ = 0.0;
        ++out;
    }
    lastPending_ = playing_ ? port_->pendingOutput() : 0;

    tellPlaying(playing_);

    // 3. What the window shows.
    const bool silent = port_->inputDigitallySilent();
    {
        std::lock_guard<std::mutex> lk(mutex_);
        status_.level = slicer_->level();
        status_.peak = std::max(status_.peak, status_.level);
        status_.carrier = !playing_ && decoder_.leaderSeen() >= adtaudio::HalfCycleDecoder::kMinLeader;
        status_.receiving = !playing_ && decoder_.receiving();
        status_.playing = playing_;
        status_.playSeconds = playing_ ? static_cast<double>((tx_.size() - txPos_) + port_->pendingOutput()) /
                                             static_cast<double>(port_->outputRate())
                                       : 0.0;
        status_.inputSilent = silent;
        status_.packetsIn += in;
        status_.packetsOut += out;
        status_.checksumErrors += bad;
    }
    if (silent && !saidSilent_) {
        saidSilent_ = true;
        if (log_)
            log_("the audio input delivers pure silence: it is muted, or POM2 has no permission to "
                 "listen (macOS: System Settings > Privacy & Security > Microphone)");
    }

    // Nothing arrived: wait for the device's next buffer instead of spinning.
    if (!heard) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return true;
}

} // namespace pom2

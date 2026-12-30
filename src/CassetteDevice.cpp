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

// Apple II built-in cassette interface, ported from POM1's ACI.

#include "CassetteDevice.h"
#include "AtomicFileReplace.h"

// miniaudio is compiled via AudioDevice.cpp (MINIAUDIO_IMPLEMENTATION lives
// there). We only need the function prototypes here.
#include "third_party/miniaudio.h"
#include "Utf8Path.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <type_traits>
#include <vector>

namespace {

// .aci magic — kept identical to POM1 so cassettes recorded on either
// emulator can round-trip. The format (8-byte magic + 1 version byte +
// 1 initial-level byte + 2 padding + 4 LE count + count×4 LE durations)
// is structural to the pulse-stream representation, not Apple-specific.
constexpr char kAciMagic[] = "POM1ACI1";
constexpr uint32_t kMaxRealtimeGapCycles = 50000;
constexpr uint32_t kAudioRampInSamples = 64;
constexpr std::size_t kStreamReadFrames = 1024;

template <typename Emit>
bool writeTapeAtomic(const std::string& path, std::string& error, Emit&& emit)
{
    namespace fs = std::filesystem;
    const fs::path target(pom2::fsPath(path));
    // Independent saves can target the same tape. Stage each one beside the
    // resolved destination so its final rename stays on that filesystem.
    const fs::path tmp = pom2::tempSiblingPath(target);
    std::error_code permEc;
    const fs::perms perms = fs::status(target, permEc).permissions();
    const bool havePerms = !permEc;
    std::error_code tmpEc;
    if (!pom2::prepareTempPath(tmp, tmpEc)) {
        error = "Cannot use temp tape file " + pom2::utf8(tmp) + ": " + tmpEc.message();
        return false;
    }
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) { error = "Cannot write tape file: " + pom2::utf8(tmp); return false; }
        emit(out);
        out.flush();
        out.close();
        if (!out) {
            error = "Short write on tape file: " + pom2::utf8(tmp);
            std::error_code ignored;
            fs::remove(tmp, ignored);
            return false;
        }
    }
    std::error_code ec;
    if (havePerms) {
        fs::permissions(tmp, perms, ec);
        ec.clear();
    }
    if (!pom2::replaceFileAtomic(tmp, target, ec)) {
        error = "Cannot replace tape file " + path + ": " + ec.message();
        std::error_code ignored;
        fs::remove(tmp, ignored);
        return false;
    }
    return true;
}

uint16_t readLe16(const uint8_t* d)
{
    return static_cast<uint16_t>(d[0] | (static_cast<uint16_t>(d[1]) << 8));
}

uint32_t readLe32(const uint8_t* d)
{
    return static_cast<uint32_t>(d[0]) |
           (static_cast<uint32_t>(d[1]) << 8) |
           (static_cast<uint32_t>(d[2]) << 16) |
           (static_cast<uint32_t>(d[3]) << 24);
}

void writeLe16(std::ofstream& f, uint16_t v)
{
    const uint8_t b[2] = { static_cast<uint8_t>(v & 0xFF),
                           static_cast<uint8_t>((v >> 8) & 0xFF) };
    f.write(reinterpret_cast<const char*>(b), 2);
}

void writeLe32(std::ofstream& f, uint32_t v)
{
    const uint8_t b[4] = { static_cast<uint8_t>(v & 0xFF),
                           static_cast<uint8_t>((v >> 8) & 0xFF),
                           static_cast<uint8_t>((v >> 16) & 0xFF),
                           static_cast<uint8_t>((v >> 24) & 0xFF) };
    f.write(reinterpret_cast<const char*>(b), 4);
}

std::string lowerExtension(const std::string& path)
{
    std::string ext = pom2::utf8(pom2::fsPath(path).extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

struct PcmDurationDecoder {
    uint32_t sampleRate = 0;
    // Comparator threshold. Zero is the ideal-signal answer; both loaders
    // pre-measure the file and set the DC average here: a line-in capture of a real
    // tape rides on the sound card's DC bias, and when that bias exceeds the
    // signal amplitude a sign-only detector sees zero zero-crossings — the
    // tape "loads" with one transition and plays silence, with loadTape
    // returning true and no error to show for it.
    float threshold = 0.0f;
    // Schmitt band, half-width around `threshold`: the level flips only once
    // the sample leaves the band on the other side. A bare sign comparator
    // turned every wobble of tape hiss into a transition — ~17 k/s ([F] a
    // simulation, not a capture), so a minute of a real rip's quiet filled the 1 M-transition cap and the
    // whole tape was refused. 0 = the old comparator. Set by PcmLevelStats.
    float hysteresis = 0.0f;
    bool foundSignal = false;
    bool initialLevel = false;
    bool currentLevel = false;
    uint64_t heldSamples = 0;
    std::vector<uint32_t> durations;
};

// One linear pass over the waveform, before decoding it.
struct PcmLevelStats {
    long double sum = 0.0L, sumSq = 0.0L;
    float peak = 0.0f;
    size_t n = 0;
    void add(float v) { sum += v; sumSq += static_cast<long double>(v) * v; peak = std::max(peak, std::fabs(v)); ++n; }
    // Threshold: the DC mean, clamped inside the signal's own band — a
    // line-in rip rides on the sound card's bias, and past |bias| > amplitude
    // a sign-only comparator finds no crossings at all; a clean file keeps
    // threshold ~ 0. Band: [F] tuned, not measured — min(10 % of the peak
    // swing, 25 % of the RMS about the mean). The RMS term keeps a loud click
    // from widening the band past the signal, the peak term keeps a file that
    // is all signal from a band a quarter of its swing. Settled by: real rips
    // of several decks. The Apple's own comparator, for scale: [B] W.
    // Gayler, The Apple II Circuit Description (Sams 1983) pp. 94-96 (OCR
    // of the archive.org scan): input "attenuated to 50% by R17 and R30",
    // "R15 provides about 100 mV of hysteresis at the input of the
    // comparator", minimum input "about 1 volt peak-peak"; [B] Sather,
    // Understanding the Apple II (1983) p. 7-11 (page image) gives
    // thresholds of "±.15 volt (very approximately)" at the 741's pin 2 — a
    // band about three times Gayler's. [A] Applefritter node/32657 (2022,
    // "Part 4"), a real //e on a scope: 87.6 mV of hysteresis at the
    // comparator's input (photograph), so about 175 mV at the jack; a ][
    // clone, 81.4 mV. That is Gayler's figure, not Sather's. [B] Apple II Reference Manual (1979) p. 103 (page
    // image): input "1 volt peak-to-peak (nominal)", "12K Ohms"; the PAL //e
    // the same, Apple //e Manuel de référence (1982) p. 170 (text layer). That band
    // is ABSOLUTE (a voltage), this one relative to the file: they do not
    // map.
    void calibrate(PcmDurationDecoder& d) const
    {
        if (n == 0) return;
        const long double meanL = sum / static_cast<long double>(n);
        const float mean = static_cast<float>(meanL);
        const float limit = peak * 0.9f;
        d.threshold = std::max(-limit, std::min(limit, mean));
        const long double var = sumSq / static_cast<long double>(n) - meanL * meanL;
        const float rms = var > 0.0L ? static_cast<float>(std::sqrt(var)) : 0.0f;
        d.hysteresis = std::min(0.10f * std::max(0.0f, peak - std::fabs(mean)), 0.25f * rms);
    }
};

bool emitPcmDuration(PcmDurationDecoder& d, std::string& error,
                     size_t maxTransitions)
{
    if (d.durations.size() >= maxTransitions) {
        error = "Audio tape exceeds the transition limit";
        return false;
    }
    const long double scaled = static_cast<long double>(d.heldSamples) *
        static_cast<long double>(POM2_CPU_CLOCK_HZ) /
        static_cast<long double>(d.sampleRate);
    const uint64_t rounded = static_cast<uint64_t>(std::llround(scaled));
    d.durations.push_back(static_cast<uint32_t>(std::max<uint64_t>(
        1, std::min<uint64_t>(rounded, std::numeric_limits<uint32_t>::max()))));
    return true;
}

bool consumePcm(PcmDurationDecoder& d, const float* samples, size_t count,
                std::string& error, size_t maxTransitions)
{
    for (size_t i = 0; i < count; ++i) {
        const float sample = samples[i] - d.threshold;
        const bool above = sample > d.hysteresis, below = sample < -d.hysteresis;
        if (!d.foundSignal) {
            if (!above && !below) continue;
            d.foundSignal = true;
            d.initialLevel = d.currentLevel = above;
            d.heldSamples = 1;
            continue;
        }
        const bool newLevel = above ? true : below ? false : d.currentLevel;
        if (newLevel == d.currentLevel) {
            ++d.heldSamples;
            continue;
        }
        if (!emitPcmDuration(d, error, maxTransitions)) return false;
        d.currentLevel = newLevel;
        d.heldSamples = 1;
    }
    return true;
}

bool finishPcm(PcmDurationDecoder& d, std::string& error,
               size_t maxTransitions)
{
    if (!d.foundSignal) {
        error = "Audio file does not contain a detectable cassette signal";
        return false;
    }
    return emitPcmDuration(d, error, maxTransitions);
}

} // namespace

std::string CassetteDevice::lookupTapeInfo(const std::string& path)
{
    namespace fs = std::filesystem;
    const fs::path tapePath(pom2::fsPath(path));
    const fs::path dir = tapePath.parent_path();
    if (dir.empty()) return {};

    const fs::path infoFile = dir / "tapeinfo.txt";
    std::ifstream file(infoFile);
    if (!file.is_open()) return {};

    const std::string baseName = pom2::utf8(tapePath.filename());
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        while (!key.empty() && key.back() == ' ') key.pop_back();
        while (!val.empty() && val.front() == ' ') val.erase(val.begin());
        if (key == baseName) return val;
    }
    return {};
}

CassetteDevice::CassetteDevice()
{
    // Threading-discipline guard: these flags cross the UI ↔ audio-callback
    // thread boundary (audioStreamMode is read lock-free in fillAudioBuffer;
    // the ramp counter is touched under two different mutexes). They MUST stay
    // atomic — reverting either to a plain type breaks the build here on
    // purpose (this is the pin for the round-8 data-race fix).
    static_assert(std::is_same_v<decltype(audioStreamMode), std::atomic<bool>>,
                  "audioStreamMode must be atomic (cross-thread flag)");
    static_assert(std::is_same_v<decltype(audioRampInSamplesRemaining),
                                 std::atomic<uint32_t>>,
                  "audioRampInSamplesRemaining must be atomic (cross-thread)");
    static_assert(std::is_same_v<decltype(playbackActive), std::atomic<bool>>,
                  "playbackActive must be atomic (written from the audio callback)");
    reset();
}

// See the declaration: the stream decoder is a miniaudio allocation that only
// closeAudioStream() frees, and every other caller of it is an operational
// path. Destroying a deck with a tape open therefore leaked it.
CassetteDevice::~CassetteDevice()
{
    closeAudioStream();
}

void CassetteDevice::fillAudioBuffer(float* output, int frameCount)
{
    if (frameCount <= 0) return;
    // Stream mode — direct decode + resample via miniaudio.
    if (audioStreamMode) {
        std::lock_guard<std::mutex> lock(audioStreamMutex);
        if (!audioStreamDecoder || !playbackActive ||
            playbackPaused.load(std::memory_order_acquire)) {
            std::fill_n(output, frameCount, 0.0f);
            return;
        }
        const double k = hostPacing_.load(std::memory_order_relaxed) *
                         audioStreamRate / audioOutputSampleRate.load(std::memory_order_relaxed);
        const int consumed = readStreamPaced(output, frameCount, k);

        constexpr float kStreamGain = 0.71f;
        const float vol = muted.load(std::memory_order_relaxed)
            ? 0.0f
            : volume.load(std::memory_order_relaxed);
        for (int i = 0; i < consumed; ++i) {
            output[i] *= kStreamGain * vol;
            if (audioRampInSamplesRemaining > 0) {
                const float ramp = 1.0f - (static_cast<float>(audioRampInSamplesRemaining) /
                                           static_cast<float>(kAudioRampInSamples));
                output[i] *= ramp;
                audioRampInSamplesRemaining--;
            }
        }
        std::fill_n(output + consumed, frameCount - consumed, 0.0f);
        // Mix the mode-transition clunk on top.
        {
            std::lock_guard<std::mutex> clickLock(audioMutex);
            if (clickCursor < clickBuffer.size()) {
                const int mix = std::min<int>(frameCount,
                    static_cast<int>(clickBuffer.size() - clickCursor));
                for (int i = 0; i < mix; ++i) {
                    output[i] += clickBuffer[clickCursor++] * vol;
                }
            }
        }
        return;
    }

    // Pulse mode — drain the segment queue at the device sample rate.
    static constexpr float kFilterAlpha = 0.33f;
    std::lock_guard<std::mutex> lock(audioMutex);
    if (playbackPaused.load(std::memory_order_acquire)) {
        std::fill_n(output, frameCount, 0.0f);
        audioPlaybackSample = 0.0f;
        return;
    }
    const float vol = muted.load(std::memory_order_relaxed)
        ? 0.0f
        : volume.load(std::memory_order_relaxed);
    const uint64_t lead = static_cast<uint64_t>(audioOutputSampleRate * kMonitorLeadSecs);
    for (int i = 0; i < frameCount; ++i) {
        float targetSample = 0.0f;
        // A tape that stopped (its end, or STOP) owes what it queued, even
        // short of the lead: a 30 ms tape was otherwise never heard.
        if (!monitorPrimed_ && !audioQueue.empty() &&
            (queuedSamples_ >= lead || !playbackActive.load(std::memory_order_relaxed)))
            monitorPrimed_ = true;
        if (monitorPrimed_ && audioQueue.empty()) monitorPrimed_ = false;   // ran dry: re-prime
        if (monitorPrimed_) {
            targetSample = audioQueue.front().sampleValue;
            if (audioQueue.front().remainingSamples > 0) {
                audioQueue.front().remainingSamples--;
                if (queuedSamples_ > 0) --queuedSamples_;
            }
            if (audioQueue.front().remainingSamples == 0)
                audioQueue.pop_front();
        }
        if (audioRampInSamplesRemaining > 0) {
            const float ramp = 1.0f - (static_cast<float>(audioRampInSamplesRemaining) /
                                       static_cast<float>(kAudioRampInSamples));
            targetSample *= ramp;
            audioRampInSamplesRemaining--;
        }
        audioPlaybackSample += (targetSample - audioPlaybackSample) * kFilterAlpha;
        float s = audioPlaybackSample * vol;
        if (clickCursor < clickBuffer.size())
            s += clickBuffer[clickCursor++] * vol;
        output[i] = s;
    }
}

void CassetteDevice::setHostPacing(double k)
{
    if (!(k > 0.0) || !std::isfinite(k)) k = 1.0;
    hostPacing_.store(std::clamp(k, 1e-3, 1e3), std::memory_order_relaxed);
}

void CassetteDevice::resetStreamRead(uint64_t frame)
{
    audioStreamCursor = frame;
    streamBuf_.clear();
    streamBufPos_ = 0;
    streamFrac_ = 0.0;
    streamPrimed_ = false;
    streamHasNext_ = false;
}

int CassetteDevice::readStreamPaced(float* output, int frameCount, double k)
{
    // Keep a single interpolation cursor at every speed, including 1x.
    // The decoder can read ahead without moving the audible tape position.
    if (audioStreamTotalFrames && audioStreamCursor >= audioStreamTotalFrames) {
        playbackActive = false;
        return 0;
    }
    auto next = [this](float& out) -> bool {
        if (streamBufPos_ >= streamBuf_.size()) {
            streamBuf_.resize(kStreamReadFrames);
            ma_uint64 got = 0;
            ma_decoder_read_pcm_frames(audioStreamDecoder.get(), streamBuf_.data(),
                                       static_cast<ma_uint64>(streamBuf_.size()), &got);
            streamBuf_.resize(static_cast<std::size_t>(got));
            streamBufPos_ = 0;
            if (got == 0) return false;
        }
        out = streamBuf_[streamBufPos_++];
        return true;
    };
    int written = 0;
    if (!streamPrimed_) {
        if (!next(streamPrev_)) {
            playbackActive = false;
            return 0;
        }
        streamHasNext_ = next(streamNext_);
        streamPrimed_ = true;
    }
    while (written < frameCount) {
        // Hold the final sample through its interval, including at <1x.
        output[written++] = streamHasNext_
            ? streamPrev_ + static_cast<float>(streamFrac_) * (streamNext_ - streamPrev_)
            : streamPrev_;
        streamFrac_ += k;
        while (streamFrac_ >= 1.0 && streamHasNext_) {
            streamPrev_ = streamNext_;
            streamHasNext_ = next(streamNext_);
            streamFrac_ -= 1.0;
            ++audioStreamCursor;
        }
        if (streamFrac_ >= 1.0) {
            resetStreamRead(audioStreamCursor + 1);
            playbackActive = false;
            break;
        }
    }
    return written;
}

void CassetteDevice::setVolume(float v)
{
    if (v < 0.0f) v = 0.0f;
    if (v > 2.0f) v = 2.0f;
    volume.store(v, std::memory_order_relaxed);
}

void CassetteDevice::resetPlaybackState()
{
    // Always leave the deck DISARMED. Arming is the user's responsibility
    // (PLAY button only).
    playbackArmed   = false;
    playbackActive  = false;
    playbackIndex   = 0;
    cyclesUntilInputToggle = 0;
    inputLevel      = loadedInitialLevel;
    rewinding       = false;
    rewCarryCycles  = 0;
    lastTapeInputCycle = currentCycle;
}

void CassetteDevice::clearLiveAudioState()
{
    std::lock_guard<std::mutex> lock(audioMutex);
    audioSampleRemainder = 0.0;
    audioPlaybackSample  = 0.0f;
    audioRampInSamplesRemaining = kAudioRampInSamples;
    audioQueue.clear();
    queuedSamples_ = 0;
    monitorPrimed_ = false;
}

void CassetteDevice::stopPulseAudio()
{
    clearLiveAudioState();
}

void CassetteDevice::playMechanicalClick()
{
    // ~70 ms damped thud + noise burst, mixed on top of the deck output.
    std::lock_guard<std::mutex> lock(audioMutex);
    const uint32_t rate = std::max<uint32_t>(1, audioOutputSampleRate);
    const uint32_t durSamples = rate / 14;
    clickBuffer.assign(durSamples, 0.0f);
    uint32_t lcg = 0xC7E5A5B7u;
    constexpr float kTwoPi = 6.28318530718f;
    for (uint32_t i = 0; i < durSamples; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(rate);
        const float attack = std::min(1.0f, t * 400.0f);
        const float decay  = std::exp(-t * 30.0f);
        lcg = lcg * 1664525u + 1013904223u;
        const float noise = (static_cast<float>(static_cast<int32_t>(lcg)) / 2147483648.0f);
        const float thud = std::sin(kTwoPi * 95.0f * t);
        const float tick = std::sin(kTwoPi * 1300.0f * t) * std::exp(-t * 120.0f);
        clickBuffer[i] = (0.45f * thud + 0.30f * tick + 0.25f * noise) * attack * decay * 0.35f;
    }
    clickCursor = 0;
}

void CassetteDevice::fireClickIfModeChanged()
{
    const DeckMode m = getDeckMode();
    if (m == lastDeckMode) return;
    lastDeckMode = m;
    playMechanicalClick();
}

void CassetteDevice::reset()
{
    currentCycle = 0;
    outputLevel  = false;
    recordedInitialLevel = false;
    recordingStarted = false;
    lastOutputToggleCycle = 0;
    recordedDurations.clear();
    ++recordGen_;
    recordRedo_.clear();
    recordingOverflow = false;
    playbackPaused.store(false, std::memory_order_release);
    resetPlaybackState();
    stopPulseAudio();
}

void CassetteDevice::resetCpuSide()
{
    // POWER-ON, not RESET. [B] //e: Apple drawing SK3518-00 sheet 1, CASSO is
    // cleared by /POC; ][+: Reference Manual addendum, 74LS74 J13, S and R tied high
    // (level undefined). Drops it and the timebase. Tape position, recording buffer and
    // mechanical state survive — a real deck doesn't rewind because the
    // computer was reset.
    // Mid-recording, the forced drop of a HIGH output is an edge like any
    // other: recorded, or the alternation broke and the rest of the capture
    // played inverted. The half-cycle already under way keeps its length.
    const uint64_t since = currentCycle > lastOutputToggleCycle
        ? std::min<uint64_t>(currentCycle - lastOutputToggleCycle, UINT32_MAX) : 0;
    uint64_t keep = since;
    if (outputLevel && recordingStarted) {
        recordRedo_.clear();
        if (recordedDurations.size() < kMaxRecordedTransitions)
            recordedDurations.push_back(std::max<uint32_t>(1, deckToFile(since)));
        else
            recordingOverflow = true;
        keep = 0;
    }
    currentCycle = keep;
    outputLevel  = false;
    lastOutputToggleCycle = 0;
    // Re-base the input-side stamp too: it is compared against
    // `currentCycle` with unsigned subtraction (leader-rewind gap check),
    // so leaving it at the pre-reset value would wrap to a huge gap.
    lastTapeInputCycle = keep;
}

void CassetteDevice::resetForTimeJump()
{
    // See the header. Same re-base as resetCpuSide (the stamps are compared
    // with unsigned subtraction, so a backwards CPU jump wraps them), plus a
    // drop of the live audio queue, which holds segments generated for cycles
    // that are no longer going to happen.
    // The output LEVEL and the time already spent since the last toggle are
    // kept: a rewind overrides both from its mark right after
    // (rewindRecordingTo), a session load from the file, and the debugger's
    // in-place assembler (time does not move at all) used to force the line
    // low mid-SAVE — an unrecorded edge that inverted the rest of the capture.
    const uint64_t since = currentCycle > lastOutputToggleCycle
        ? std::min<uint64_t>(currentCycle - lastOutputToggleCycle, (1u << 30) - 1) : 0;
    currentCycle          = since;
    lastOutputToggleCycle = 0;
    lastTapeInputCycle    = since;
    stopPulseAudio();
}

// Packed into the ring's 64-bit side mark: recorded count (32 bits), cycles
// since the last toggle (29 bits, clamped — a longer gap is a silence the
// next toggle clamps anyway), overflow (bit 61: a scrub back below the cap
// and forward again lost it, and the save wrote a truncated tape), output
// level, recording started.
uint64_t CassetteDevice::recordMark() const
{
    const uint64_t count = std::min<uint64_t>(recordedDurations.size(), UINT32_MAX);
    const uint64_t since = recordingStarted && currentCycle > lastOutputToggleCycle
        ? std::min<uint64_t>(currentCycle - lastOutputToggleCycle, (1u << 29) - 1) : 0;
    return count | (since << 32) | (uint64_t(recordingOverflow) << 61) |
           (uint64_t(outputLevel) << 62) |
           (uint64_t(recordingStarted) << 63);
}

void CassetteDevice::rewindRecordingTo(uint64_t mark)
{
    const size_t count   = size_t(mark & 0xFFFFFFFFu);
    const uint64_t since = (mark >> 32) & ((1u << 29) - 1);
    ++recordGen_;
    if (count < recordedDurations.size()) {
        // Back: the tail goes to the FRONT of the redo buffer, which holds
        // the abandoned future in order.
        recordRedo_.insert(recordRedo_.begin(), recordedDurations.begin() + count,
                           recordedDurations.end());
        recordedDurations.resize(count);
    } else if (count > recordedDurations.size()) {
        // Forward again within the same scrub: put back what the redo holds.
        const size_t want = std::min(count - recordedDurations.size(), recordRedo_.size());
        recordedDurations.insert(recordedDurations.end(), recordRedo_.begin(),
                                 recordRedo_.begin() + want);
        recordRedo_.erase(recordRedo_.begin(), recordRedo_.begin() + want);
    }
    // Toggles were dropped only once the recording sat at the cap, so only a
    // mark from BELOW the cap is from before the loss. A short scrub that
    // stayed past it used to clear the flag, and the save then wrote a
    // silently truncated tape instead of refusing it.
    recordingOverflow = (mark >> 61) & 1;
    recordingStarted = (mark >> 63) & 1;
    outputLevel      = (mark >> 62) & 1;
    // resetForTimeJump re-based the deck's clock to 0; place the last toggle
    // `since` cycles back so the next duration counts the silence the frame
    // was already in.
    currentCycle          = since;
    lastOutputToggleCycle = 0;
    lastTapeInputCycle    = since;
}

void CassetteDevice::setPlaybackPaused(bool paused)
{
    const bool prev = playbackPaused.exchange(paused, std::memory_order_acq_rel);
    if (prev == paused || paused) return;
    if (audioStreamMode) {
        std::lock_guard<std::mutex> lock(audioStreamMutex);
        audioRampInSamplesRemaining = kAudioRampInSamples;
    } else {
        std::lock_guard<std::mutex> lock(audioMutex);
        audioRampInSamplesRemaining = kAudioRampInSamples;
    }
}

void CassetteDevice::seekRelativeSeconds(double deltaSeconds)
{
    if (!audioStreamMode || !std::isfinite(deltaSeconds)) return;
    std::lock_guard<std::mutex> lock(audioStreamMutex);
    if (!audioStreamDecoder) return;

    const double offset = deltaSeconds * audioStreamRate;
    const double target = static_cast<double>(audioStreamCursor) + streamFrac_ + offset;
    const double last = audioStreamTotalFrames ? static_cast<double>(audioStreamTotalFrames - 1)
                                              : std::nextafter(static_cast<double>(INT64_MAX), 0.0);
    const auto newFrame = static_cast<uint64_t>(std::clamp(std::round(target), 0.0, last));
    if (ma_decoder_seek_to_pcm_frame(audioStreamDecoder.get(), newFrame) != MA_SUCCESS) return;
    resetStreamRead(newFrame);
    audioRampInSamplesRemaining = kAudioRampInSamples;
}

double CassetteDevice::getPlaybackPositionSeconds() const
{
    if (!audioStreamMode) return 0.0;
    std::lock_guard<std::mutex> lock(audioStreamMutex);
    if (audioStreamRate == 0) return 0.0;
    return (static_cast<double>(audioStreamCursor) + streamFrac_) / audioStreamRate;
}

double CassetteDevice::getPlaybackTotalSeconds() const
{
    if (!audioStreamMode) return 0.0;
    std::lock_guard<std::mutex> lock(audioStreamMutex);
    if (audioStreamRate == 0) return 0.0;
    return static_cast<double>(audioStreamTotalFrames) / audioStreamRate;
}

void CassetteDevice::queueAudioSegment(uint32_t cycles, bool level)
{
    if (!audioAvailable || cycles == 0) return;

    const double totalSamples = audioSampleRemainder +
        (static_cast<double>(cycles) * static_cast<double>(audioOutputSampleRate) /
         realtimeTimebaseHz_.load(std::memory_order_relaxed));
    // Past 2^32 samples the conversion below is undefined behaviour (a long
    // segment in deep slow motion): nothing to hear there, drop it.
    if (!(totalSamples < 4294967295.0)) { audioSampleRemainder = 0.0; return; }
    const uint32_t sampleCount = static_cast<uint32_t>(totalSamples);
    audioSampleRemainder = totalSamples - static_cast<double>(sampleCount);

    if (sampleCount == 0) return;

    const float sampleValue = level ? 0.22f : -0.22f;
    std::lock_guard<std::mutex> lock(audioMutex);
    if (!audioQueue.empty() && audioQueue.back().sampleValue == sampleValue) {
        audioQueue.back().remainingSamples += sampleCount;
    } else {
        audioQueue.push_back({sampleCount, sampleValue});
    }
    queuedSamples_ += sampleCount;

    static constexpr size_t kMaxQueuedSegments = 8192;
    // Bounded in TIME as well as in segments: after MAX (k = 1 for sound,
    // the producer ~50x faster) the count cap kept 2-5 s queued, and the
    // tape was heard that far behind the machine for the rest of it (bug
    // hunt 2026-12-09). What the host cannot play in time is dropped
    // (HostPacing.h), oldest first, keeping the lead and a margin.
    const uint64_t maxQueued = static_cast<uint64_t>(
        audioOutputSampleRate.load(std::memory_order_relaxed) * (kMonitorLeadSecs + 0.25));
    while (audioQueue.size() > kMaxQueuedSegments ||
           (audioQueue.size() > 1 && queuedSamples_ > maxQueued)) {
        const uint64_t dropped = audioQueue.front().remainingSamples;
        queuedSamples_ = queuedSamples_ > dropped ? queuedSamples_ - dropped : 0;
        audioQueue.pop_front();
    }
}

void CassetteDevice::advancePlayback(uint32_t cycles)
{
    if (rewinding) { advanceRewind(cycles); return; }
    if (!playbackActive || loadedDurations.empty() || cycles == 0) return;
    if (playbackPaused.load(std::memory_order_acquire)) return;

    uint64_t remaining = cycles;
    while (remaining > 0 && playbackActive) {
        if (cyclesUntilInputToggle == 0) {
            if (playbackIndex >= loadedDurations.size()) {
                playbackActive = false;
                break;
            }
            cyclesUntilInputToggle = std::max<uint32_t>(1, fileToDeck(loadedDurations[playbackIndex++]));
        }
        if (remaining < cyclesUntilInputToggle) {
            cyclesUntilInputToggle -= remaining;
            break;
        }
        remaining -= cyclesUntilInputToggle;
        // A long held level (a gap between programs) is silence, as the
        // capture side treats it: queued, 90 s in 0.1 % slow motion passed
        // 2^32 samples (bug hunt 2026-12-09).
        const uint32_t seg = std::max<uint32_t>(1, fileToDeck(loadedDurations[playbackIndex - 1]));
        if (seg > kMaxRealtimeGapCycles) clearLiveAudioState();
        else queueAudioSegment(seg, inputLevel);
        cyclesUntilInputToggle = 0;
        inputLevel = !inputLevel;
        if (playbackIndex >= loadedDurations.size()) playbackActive = false;
    }
}

void CassetteDevice::advanceRewind(uint32_t cycles)
{
    if (playbackPaused.load(std::memory_order_acquire)) return;
    if (!loadedTapeReady || loadedDurations.empty() || playbackIndex == 0) {
        rewinding = false;
        rewCarryCycles = 0;
        resetPlaybackState();
        return;
    }
    uint64_t budget = static_cast<uint64_t>(cycles) * kRewSpeedFactor + rewCarryCycles;
    while (playbackIndex > 0) {
        const uint32_t segDur = std::max<uint32_t>(1, fileToDeck(loadedDurations[playbackIndex - 1]));
        if (budget < segDur) {
            rewCarryCycles = budget;
            return;
        }
        budget -= segDur;
        --playbackIndex;
        inputLevel = !inputLevel;
    }
    resetPlaybackState();
    clearLiveAudioState();
}

void CassetteDevice::beginRecordingIfNeeded()
{
    if (!recordingStarted) {
        clearLiveAudioState();
        recordedInitialLevel = outputLevel;
        lastOutputToggleCycle = currentCycle;
        recordingStarted = true;
    }
}

uint8_t CassetteDevice::toggleOutput()
{
    if (line_) {
        // The deck is out of the circuit (CassetteLine.h): the edge goes to
        // the line, nothing is recorded.
        line_->outputToggled(currentCycle);
        outputLevel = !outputLevel;
        return outputLevel ? 0x80 : 0x00;
    }
    if (!captureEnabled_) {
        // Heard, not captured (setCaptureEnabled): the monitor plays the
        // segment the edge closes, a long gap as silence, as below.
        if (currentCycle > lastOutputToggleCycle) {
            const uint64_t delta = currentCycle - lastOutputToggleCycle;
            if (delta <= kMaxRealtimeGapCycles)
                queueAudioSegment(static_cast<uint32_t>(delta), outputLevel);
            else
                clearLiveAudioState();
        }
        lastOutputToggleCycle = currentCycle;
        outputLevel = !outputLevel;
        return outputLevel ? 0x80 : 0x00;
    }
    beginRecordingIfNeeded();
    // A new edge writes a new future: the one a rewind set aside is gone.
    if (!recordRedo_.empty()) recordRedo_.clear();

    // Equal cycles mid-recording: two $C020 accesses inside one instruction
    // (the NMOS `STA $C020,X` dummy read, then its write). Real edges, one
    // cycle apart; skipping the segment while the level still flipped broke
    // the alternation, and every later segment played inverted. Record the
    // 1-cycle pulse (the clamp below).
    if (currentCycle > lastOutputToggleCycle ||
        (currentCycle == lastOutputToggleCycle && !recordedDurations.empty())) {
        const uint64_t delta = currentCycle - lastOutputToggleCycle;
        if (!(recordedDurations.empty() && delta == 0)) {
            const uint32_t clamped = static_cast<uint32_t>(
                std::min<uint64_t>(UINT32_MAX, std::max<uint64_t>(1, delta)));
            if (recordedDurations.size() < kMaxRecordedTransitions)
                recordedDurations.push_back(std::max<uint32_t>(1, deckToFile(clamped)));
            else
                recordingOverflow = true;
            if (clamped > kMaxRealtimeGapCycles) {
                clearLiveAudioState();
            } else {
                queueAudioSegment(clamped, outputLevel);
            }
        }
    } else if (recordedDurations.empty()) {
        // No time has elapsed since the recording baseline, so this toggle
        // has no segment to emit — and that is the NORMAL case, because
        // beginRecordingIfNeeded() above sets the baseline to `currentCycle`
        // when the capture auto-starts on the very first $C020 access.
        // `recordedInitialLevel` names the level of durations[0]; leaving it
        // at the PRE-toggle value made that first (and by alternation every
        // following) segment the inverse of what the line really did, so an
        // auto-started capture came out 180° out of phase with the same
        // waveform captured after REC (armRecording, which sets the baseline
        // before any toggle and is correct). Roll the baseline level forward
        // with the flip instead.
        recordedInitialLevel = !outputLevel;
    }

    lastOutputToggleCycle = currentCycle;
    outputLevel = !outputLevel;
    return outputLevel ? 0x80 : 0x00;
}

void CassetteDevice::armPlaybackAtStart()
{
    playbackIndex = 0;
    cyclesUntilInputToggle = 0;
    inputLevel = loadedInitialLevel;
    const bool becameActive = loadedTapeReady && !loadedDurations.empty();
    playbackActive = becameActive;
    playbackArmed  = false;
    clearLiveAudioState();
}

void CassetteDevice::startPlaybackHere()
{
    // PLAY's arming, released by the first READ: the tape moves from where
    // it stands — the half-cycle under the head (`cyclesUntilInputToggle`)
    // and its level included. At the end of the tape it does not move.
    playbackActive = loadedTapeReady && playbackIndex < loadedDurations.size();
    playbackArmed  = false;
    clearLiveAudioState();
}

uint8_t CassetteDevice::readTapeInput()
{
    // During REW, freeze the tape input — REW flips inputLevel as it walks
    // playbackIndex backward, the read sees that frozen state.
    // Polarity: a POSITIVE input reads bit 7 = 0, a negative one 1. With no
    // signal the comparator keeps its last state (0 V is between its two
    // thresholds). [F] Its state at power-on, 1 here; settled by: $C060 read
    // on a cold machine with nothing in the jack. [B] Sather, Understanding the Apple II (1983) p. 7-11 (page
    // image): pin 2 above +.15 V drives the 741's pin 6 to -4.3 V, so H14-4
    // (D7) reads ~0 V; [B] Gayler p. 96 (OCR): "the signal is inverted by
    // K13"; [D] MAME apple2.cpp:419 / apple2e.cpp:2134 @ mame0289
    // `input() > 0.0 ? 0 : 0x80`; [D] AppleWin Tape.cpp:45 @ d3c98bae
    // (citing Understanding the Apple IIe pp. 7-5/7-6). POM2 had it
    // inverted, and an idle deck read $00, not $80.
    if (line_) return line_->inputPositive(currentCycle) ? 0x00 : 0x80;   // CassetteLine.h
    if (rewinding) return inputLevel ? 0x00 : 0x80;

    // Leader-preservation (POM2-only, opt-in): if the Monitor's READ
    // routine ($FEFD) hasn't polled $C060 for a long while, assume the
    // user was typing in BASIC / Monitor (which doesn't touch the
    // cassette input). Rewind + reactivate so the next READ sees the
    // leader from the start and can synchronise to the 770 Hz sync
    // tone. MAME never rewinds; some custom loaders (Penguin Software
    // fast loaders, etc.) poll $C060 sporadically and are broken by
    // this re-arm. Gated behind `autoRewindEnabled`, default off.
    constexpr uint64_t kLeaderRewindGapCycles = POM2_CPU_CLOCK_HZ / 2;  // 500 ms
    const bool leaderRewind =
        autoRewindEnabled &&
        loadedTapeReady && !loadedDurations.empty() && playbackIndex > 0 &&
        (currentCycle - lastTapeInputCycle) > kLeaderRewindGapCycles;
    if (leaderRewind) armPlaybackAtStart();
    else if (playbackArmed) startPlaybackHere();
    lastTapeInputCycle = currentCycle;
    return inputLevel ? 0x00 : 0x80;
}

void CassetteDevice::rewindTape()
{
    if (audioStreamMode) {
        std::lock_guard<std::mutex> lock(audioStreamMutex);
        if (!audioStreamDecoder || ma_decoder_seek_to_pcm_frame(audioStreamDecoder.get(), 0) != MA_SUCCESS)
            return;
        resetStreamRead(0);
        playbackActive = false;
        clearLiveAudioState();
        return;
    }
    if (!loadedTapeReady || loadedDurations.empty() || playbackIndex == 0) {
        resetPlaybackState();
        stopPulseAudio();
        return;
    }
    // REW is already down: pressing it again changes nothing. Starting over
    // dropped `rewCarryCycles`, the part of a half-cycle already wound back,
    // so each extra press moved the head forward again by that much (bug
    // hunt 2026-12-23).
    if (rewinding) return;
    rewinding = true;
    rewCarryCycles = 0;
    // The forward segment's countdown means nothing once the head moves
    // back, and it is saved with the session: left set, a session taken
    // mid-rewind failed its own reader's check (remaining > the segment now
    // under the head) and the whole session was refused (bug hunt
    // 2026-10-23).
    // From the middle of a half-cycle the head stands IN segment index-1,
    // at that segment's level; the walk below expects a boundary, where the
    // level is the NEXT segment's. So take the level across the boundary
    // and credit the part not yet played: the walk then rewinds exactly what
    // was played (a segment not started at all is simply given back). Before,
    // a REW stopped part-way left the input inverted, which PLAY now resumes
    // from (2026-12-22). The credit stays below the segment, as the session
    // reader requires of a carry.
    if (cyclesUntilInputToggle > 0) {
        const uint32_t seg = std::max<uint32_t>(1, fileToDeck(loadedDurations[playbackIndex - 1]));
        if (cyclesUntilInputToggle >= seg) {
            --playbackIndex;
        } else {
            rewCarryCycles = cyclesUntilInputToggle;   // the unplayed part, credited
            inputLevel = !inputLevel;
        }
    }
    cyclesUntilInputToggle = 0;
    playbackActive = false;
    playbackArmed  = false;
    stopPulseAudio();
}

void CassetteDevice::finishRewind()
{
    if (!rewinding) return;
    resetPlaybackState();
    clearLiveAudioState();
}

void CassetteDevice::playTape()
{
    if (!loadedTapeReady) return;
    playbackPaused.store(false, std::memory_order_release);
    if (audioStreamMode) {
        std::lock_guard<std::mutex> lock(audioStreamMutex);
        if (!audioStreamDecoder) return;
        playbackActive = true;
        playbackArmed  = false;
        audioRampInSamplesRemaining = kAudioRampInSamples;
        return;
    }
    if (loadedDurations.empty()) return;
    // Pulse-mode PLAY: arms the deck but doesn't start advancing pulses.
    // The tape only begins moving when the Monitor's READ routine reads
    // $C060 for the first time (readTapeInput's armed→active transition).
    // Without this, advancePlayback would chew through the whole tape on
    // every CPU slice regardless of whether the routine was actually
    // reading — a 30 s tape would disappear in <1 s at MAX speed while
    // the user was typing the address range.
    //
    // Where it moves FROM is the tape's position (2026-12-22): a deck's PLAY
    // key engages the capstan where the tape stands, and only REW takes it
    // back — so STOP then PLAY reaches the next program of a multi-program
    // tape, as on the real thing (a streamed tape already resumed). Loading a
    // tape puts it at its start, so `--tape` and an insert + PLAY still begin
    // there. Set the constant false to restore the old rule, PLAY from the
    // start every time (owner decision; its one revert point).
    constexpr bool kPlayResumesWhereStopped = true;
    if (!kPlayResumesWhereStopped) {
        resetPlaybackState();
    } else {
        playbackActive = false;
        haltRewind();                // PLAY releases REW
    }
    playbackArmed = true;
}

void CassetteDevice::haltRewind()
{
    // A REW let go between two boundaries: the walk had wound `rewCarryCycles`
    // back into segment index-1, so the head stands in that segment, at its
    // level, with that much of it still to play (the inverse of rewindTape's
    // mid-segment step).
    if (rewinding && rewCarryCycles > 0 && playbackIndex > 0) {
        cyclesUntilInputToggle = rewCarryCycles;
        inputLevel = !inputLevel;
    }
    rewinding      = false;
    rewCarryCycles = 0;
}

void CassetteDevice::stopTape()
{
    // The head stays where it is, mid-half-cycle included: zeroing the
    // countdown here (before 2026-12-22) cost nothing while PLAY restarted
    // the tape, but a PLAY that resumes would fetch the NEXT half-cycle at
    // the level of this one, and play the rest of the tape inverted.
    playbackActive = false;
    playbackArmed  = false;
    haltRewind();
    stopPulseAudio();
}

void CassetteDevice::ejectTape()
{
    closeAudioStream();
    stopPulseAudio();
    audioStreamMode = false;
    loadedDurations.clear();
    ++loadedGen_;
    loadedTapePath.clear();
    loadInfo.clear();
    loadedTapeReady    = false;
    loadedInitialLevel = false;
    resetPlaybackState();
    fireClickIfModeChanged();
}

void CassetteDevice::clearRecordedTape()
{
    recordedDurations.clear();
    ++recordGen_;
    recordRedo_.clear();
    recordingOverflow = false;
    recordedInitialLevel = outputLevel;
    recordingStarted = false;
    lastOutputToggleCycle = 0;
    clearLiveAudioState();
}

bool CassetteDevice::loadPlaybackDurations(std::vector<uint32_t> durations,
                                           bool initialLevel,
                                           const std::string& path)
{
    if (durations.empty()) {
        lastError = "Tape file does not contain any signal transitions";
        return false;
    }
    // Candidate parsing happens before this commit point. Only now retire an
    // existing streaming decoder, so a corrupt replacement leaves the old
    // tape fully playable.
    closeAudioStream();
    stopPulseAudio();
    detachedSession_ = false;
    loadedDurations    = std::move(durations);
    ++loadedGen_;
    loadedInitialLevel = initialLevel;
    loadedTapePath     = path;
    loadedTapeReady    = true;
    audioStreamMode    = false;
    resetPlaybackState();
    fireClickIfModeChanged();
    lastError.clear();
    return true;
}

double CassetteDevice::tapePositionSeconds() const
{
    if (audioStreamMode) return getPlaybackPositionSeconds();
    const size_t index = std::min(playbackIndex, loadedDurations.size());
    if (playedGen_ != loadedGen_ || playedIndex_ > index) {
        playedGen_ = loadedGen_;
        playedIndex_ = 0;
        playedSum_ = 0;
    }
    for (; playedIndex_ < index; ++playedIndex_) playedSum_ += loadedDurations[playedIndex_];
    // The half under the head was counted whole when it was fetched: take
    // back what is still to come of it.
    uint64_t played = playedSum_;
    if (index > 0 && cyclesUntilInputToggle > 0)
        played -= std::min<uint64_t>(played, deckToFile(cyclesUntilInputToggle));
    return static_cast<double>(played) / kTapeFileTimebaseHz;
}

double CassetteDevice::recordedSeconds() const
{
    if (recSumGen_ != recordGen_ || recSumCount_ > recordedDurations.size()) {
        recSumGen_ = recordGen_;
        recSumCount_ = 0;
        recSum_ = 0;
    }
    for (; recSumCount_ < recordedDurations.size(); ++recSumCount_)
        recSum_ += recordedDurations[recSumCount_];
    uint64_t total = recSum_;
    if (recordingStarted && currentCycle > lastOutputToggleCycle)
        total += deckToFile(currentCycle - lastOutputToggleCycle);
    return static_cast<double>(total) / kTapeFileTimebaseHz;
}

bool CassetteDevice::decodeTapeFile(const std::string& path, DecodedTape& out,
                                    std::string& error)
{
    const std::string ext = lowerExtension(path);
    std::vector<uint32_t> durations;
    bool initialLevel = false;
    bool ok = false;
    if (ext == ".aci") ok = decodeAciTape(path, durations, initialLevel, error);

    // Default: program tape via pulse extraction. .wav routes through the
    // hand-rolled WAV loader (no decoder dependency); the rest go through
    // miniaudio (mp3/ogg/flac).
    else if (ext == ".wav") ok = decodeWavTape(path, durations, initialLevel, error);
    else if (ext == ".mp3" || ext == ".ogg" || ext == ".flac")
        ok = decodeMiniaudioTape(path, durations, initialLevel, error);
    else
        error = "Unsupported tape extension (expected .aci/.wav/.mp3/.ogg/.flac).";
    if (!ok) return false;
    if (durations.empty()) {
        error = "Tape file does not contain any signal transitions";
        return false;
    }
    out.durations    = std::move(durations);
    out.initialLevel = initialLevel;
    out.path         = path;
    out.info         = lookupTapeInfo(path);   // file I/O too: still phase 1
    error.clear();
    return true;
}

bool CassetteDevice::commitDecodedTape(DecodedTape&& tape)
{
    // loadPlaybackDurations refuses an empty list before it changes
    // anything, so a refused commit leaves the previous tape and its info.
    if (!loadPlaybackDurations(std::move(tape.durations), tape.initialLevel, tape.path))
        return false;
    loadInfo = std::move(tape.info);
    return true;
}

bool CassetteDevice::loadTape(const std::string& path)
{
    DecodedTape decoded;
    std::string error;
    if (!decodeTapeFile(path, decoded, error)) {
        lastError = error;          // the previous tape and its info stay
        return false;
    }
    return commitDecodedTape(std::move(decoded));
}

bool CassetteDevice::saveTape(const std::string& path) const
{
    return saveRecording(copyRecording(), path, lastError);
}

bool CassetteDevice::saveRecording(const RecordingCopy& rec, const std::string& path,
                                   std::string& error)
{
    const std::string ext = lowerExtension(path);
    if (ext == ".wav") return saveWavTape(rec, path, error);
    return saveAciTape(rec, path, error);
}

bool CassetteDevice::decodeAciTape(const std::string& path, std::vector<uint32_t>& durations,
                                   bool& initialLevel, std::string& error)
{
    std::ifstream file(pom2::fsPath(path), std::ios::binary);
    if (!file.is_open()) { error = "Cannot open tape file: " + path; return false; }
    uint8_t header[16]{};
    file.read(reinterpret_cast<char*>(header), sizeof(header));
    if (file.gcount() != static_cast<std::streamsize>(sizeof(header)) ||
        std::memcmp(header, kAciMagic, 8) != 0) {
        error = "Invalid .aci tape file";
        return false;
    }
    if (header[8] != 1) {
        error = "Unsupported .aci tape version";
        return false;
    }
    initialLevel = header[9] != 0;
    const uint32_t count = readLe32(header + 12);
    if (count > kMaxRecordedTransitions) {
        error = ".aci tape exceeds the transition limit";
        return false;
    }

    durations.clear();
    durations.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t raw[4];
        file.read(reinterpret_cast<char*>(raw), sizeof(raw));
        if (file.gcount() != static_cast<std::streamsize>(sizeof(raw))) {
            error = "Truncated .aci tape file";
            return false;
        }
        durations.push_back(std::max<uint32_t>(1, readLe32(raw)));
    }
    return true;
}

bool CassetteDevice::saveAciTape(const RecordingCopy& rec, const std::string& path,
                                 std::string& error)
{
    if (rec.durations.empty()) {
        error = "No cassette output has been recorded yet";
        return false;
    }
    if (rec.overflow) {
        error = "Cassette recording exceeded the transition limit";
        return false;
    }
    if (!writeTapeAtomic(path, error, [&](std::ofstream& file) {
            file.write(kAciMagic, 8);
            file.put(1);
            file.put(rec.initialLevel ? 1 : 0);
            file.put(0); file.put(0);
            writeLe32(file, static_cast<uint32_t>(rec.durations.size()));
            for (uint32_t d : rec.durations) writeLe32(file, d);
        })) return false;

    error.clear();
    return true;
}

bool CassetteDevice::decodeWavTape(const std::string& path, std::vector<uint32_t>& durations,
                                   bool& initialLevel, std::string& error)
{
    std::ifstream file(pom2::fsPath(path), std::ios::binary);
    if (!file.is_open()) { error = "Cannot open tape file: " + path; return false; }
    // Bounded streaming read, including non-seekable/special files. A prior
    // seek/tell gate still fed an endless FIFO or /dev/zero to an unbounded
    // istreambuf_iterator when tellg() returned -1.
    constexpr size_t kMaxTapeBytes = 64u * 1024u * 1024u;
    std::vector<uint8_t> bytes;
    bytes.reserve(64u * 1024u);
    uint8_t readChunk[64u * 1024u];
    while (file) {
        file.read(reinterpret_cast<char*>(readChunk), sizeof(readChunk));
        const size_t got = static_cast<size_t>(file.gcount());
        if (got > kMaxTapeBytes - bytes.size()) {
            error = "WAV tape exceeds 64 MiB: " + path;
            return false;
        }
        bytes.insert(bytes.end(), readChunk, readChunk + got);
        if (got < sizeof(readChunk)) break;
    }
    if (bytes.size() < 44 || std::memcmp(bytes.data(), "RIFF", 4) != 0 ||
        std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
        error = "Invalid WAV file";
        return false;
    }

    uint16_t audioFormat = 0, channels = 0, bitsPerSample = 0, blockAlign = 0;
    uint32_t sampleRate = 0;
    const uint8_t* dataChunk = nullptr;
    uint32_t dataSize = 0;

    size_t offset = 12;
    while (offset + 8 <= bytes.size()) {
        const uint8_t* chunk = bytes.data() + offset;
        const uint32_t chunkSize = readLe32(chunk + 4);
        offset += 8;
        const size_t avail = bytes.size() - offset;
        const bool isData = std::memcmp(chunk, "data", 4) == 0;
        // A `data` header claiming more bytes than the file holds is the
        // normal shape of BOTH a truncated recording and every WAV a writer
        // streamed to a pipe (it never seeks back to patch the placeholder
        // size). Refusing the whole tape there threw away a perfectly
        // readable waveform and blamed it on a "missing data chunk"; decode
        // what is actually present instead. Any OTHER over-long chunk is
        // still a stop: we cannot know where the next header begins.
        if (chunkSize > avail && !isData) break;
        const uint32_t usable =
            static_cast<uint32_t>(std::min<size_t>(chunkSize, avail));
        if (std::memcmp(chunk, "fmt ", 4) == 0 && usable >= 16) {
            audioFormat   = readLe16(bytes.data() + offset + 0);
            channels      = readLe16(bytes.data() + offset + 2);
            sampleRate    = readLe32(bytes.data() + offset + 4);
            blockAlign    = readLe16(bytes.data() + offset + 12);
            bitsPerSample = readLe16(bytes.data() + offset + 14);
            // WAVE_FORMAT_EXTENSIBLE ($FFFE) is what ffmpeg, Audacity and
            // every Windows capture app emit for float32, for >2 channels
            // and whenever a channel mask is written — the real encoding
            // lives in the first two bytes of the 16-byte SubFormat GUID
            // ([B] Microsoft, "Converting Between Format Tags and Subformat
            // GUIDs": {tag-0000-0010-8000-00AA00389B71}; fmt chunk >= 40
            // bytes, cbSize 22).
            // Reading only wFormatTag rejected those files outright.
            static const uint8_t kGuidTail[14] = {
                0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00,
                0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 };
            if (audioFormat == 0xFFFE && usable >= 40 &&
                std::memcmp(bytes.data() + offset + 26, kGuidTail, 14) == 0) {
                audioFormat = readLe16(bytes.data() + offset + 24);
            }
        } else if (isData) {
            dataChunk = bytes.data() + offset;
            dataSize  = usable;
        }
        const size_t padded = static_cast<size_t>(usable) + (usable & 1u);
        if (padded > avail) break;
        offset += padded;
    }
    if (!dataChunk || channels == 0 || sampleRate == 0) {
        error = "WAV file is missing format or data chunks";
        return false;
    }
    if (audioFormat != 1 && audioFormat != 3) {
        error = "Unsupported WAV format (only PCM and float are supported)";
        return false;
    }
    // 24- and 32-bit integer PCM are what a studio capture or a
    // high-resolution rip of a real tape produces (CASSETTE-002); they were
    // refused outright.
    const bool supportedSamples =
        (audioFormat == 1 && (bitsPerSample == 8 || bitsPerSample == 16 ||
                              bitsPerSample == 24 || bitsPerSample == 32)) ||
        (audioFormat == 3 && bitsPerSample == 32);
    if (!supportedSamples) {
        error = "Only WAV PCM 8/16/24/32-bit and float32 are supported";
        return false;
    }
    // [B] Microsoft WAVEFORMATEXTENSIBLE: wBitsPerSample is the container
    // width. Fewer valid PCM bits are left-aligned, so normalizing the full
    // container preserves the signal. Also accept legacy padded PCM frames
    // whose block alignment declares more storage than the width field.
    // [B] Microsoft/IBM Multimedia Programming Interface and Data
    // Specifications 1.0 (1991), "Data Format of the Samples" (retyped
    // edition, page image): PCM amplitude bits sit in the MOST significant
    // bits of the container, the rest zero; 1-8 bits unsigned, 9+ signed.
    const size_t declaredBytes = bitsPerSample / 8;
    size_t bytesPerSample = declaredBytes;
    if (blockAlign >= declaredBytes * channels && channels > 0 &&
        blockAlign % channels == 0 && blockAlign / channels <= 4)
        bytesPerSample = blockAlign / channels;
    if (bytesPerSample == 0 || dataSize < bytesPerSample * channels) {
        error = "Unsupported WAV sample format";
        return false;
    }

    const size_t frames = dataSize / (bytesPerSample * channels);
    const auto channelSample = [&](size_t f, uint16_t ch) -> float {
        const uint8_t* p = dataChunk + (f * channels + ch) * bytesPerSample;
        float v = 0.0f;
        if (audioFormat == 3) { if (bytesPerSample == 4) std::memcpy(&v, p, 4); }
        else if (bytesPerSample == 1) v = (static_cast<int>(p[0]) - 128) / 128.0f;
        else if (bytesPerSample == 2) v = static_cast<float>(static_cast<int16_t>(readLe16(p))) / 32768.0f;
        else if (bytesPerSample == 3) {
            const uint32_t u = uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16);
            v = static_cast<float>(static_cast<int32_t>(u << 8) >> 8) / 8388608.0f;
        }
        else if (bytesPerSample == 4) v = static_cast<float>(static_cast<int32_t>(readLe32(p)) / 2147483648.0);
        // A NaN/Inf in a float file pinned the DC threshold at 0.9 x peak
        // and swallowed most crossings.
        return std::isfinite(v) ? v : 0.0f;
    };
    // One channel, the strongest — not the average: a rip with the tape on
    // one side was halved, and a pair whose second channel is phase-inverted
    // cancelled to nothing.
    uint16_t tapeChannel = 0;
    if (channels > 1) {
        std::vector<float> peaks(channels, 0.0f);
        for (size_t f = 0; f < frames; ++f)
            for (uint16_t ch = 0; ch < channels; ++ch)
                peaks[ch] = std::max(peaks[ch], std::fabs(channelSample(f, ch)));
        for (uint16_t ch = 1; ch < channels; ++ch)
            if (peaks[ch] > peaks[tapeChannel]) tapeChannel = ch;
    }
    const auto frameSample = [&](size_t f) -> float { return channelSample(f, tapeChannel); };

    PcmDurationDecoder decoded;
    decoded.sampleRate = sampleRate;
    {   // Level pass: DC threshold + Schmitt band (PcmLevelStats).
        PcmLevelStats stats;
        for (size_t f = 0; f < frames; ++f) stats.add(frameSample(f));
        stats.calibrate(decoded);
    }
    decoded.durations.reserve(std::min<size_t>(frames / 16,
                                               kMaxRecordedTransitions));
    for (size_t f = 0; f < frames; ++f) {
        const float mono = frameSample(f);
        if (!consumePcm(decoded, &mono, 1, error,
                        kMaxRecordedTransitions)) return false;
    }
    if (!finishPcm(decoded, error, kMaxRecordedTransitions)) return false;
    durations    = std::move(decoded.durations);
    initialLevel = decoded.initialLevel;
    return true;
}

void CassetteDevice::StreamDecoderDeleter::operator()(ma_decoder* decoder) const
{
    ma_decoder_uninit(decoder);
    delete decoder;
}

CassetteDevice::StreamDecoder CassetteDevice::openStreamDecoder(const std::string& path, uint32_t rate)
{
    auto decoder = std::make_unique<ma_decoder>();
    const ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 1, rate);
#ifdef _WIN32   // miniaudio's narrow opener reads the ANSI code page (Utf8Path.h)
    const auto status = ma_decoder_init_file_w(pom2::fsPath(path).c_str(), &cfg, decoder.get());
#else
    const auto status = ma_decoder_init_file(path.c_str(), &cfg, decoder.get());
#endif
    if (status != MA_SUCCESS) return {};
    return StreamDecoder(decoder.release());
}

bool CassetteDevice::loadAudioStream(const std::string& path)
{
    std::lock_guard<std::mutex> lock(audioStreamMutex);
    const uint32_t rate = audioOutputSampleRate;
    auto decoder = openStreamDecoder(path, rate);
    if (!decoder) {
        lastError = "Cannot decode audio: " + path;
        return false;
    }
    ma_uint64 total = 0;
    if (ma_decoder_get_length_in_pcm_frames(decoder.get(), &total) != MA_SUCCESS) total = 0;
    streamBuf_.reserve(kStreamReadFrames);
    audioStreamDecoder = std::move(decoder);
    audioStreamRate = rate;
    audioStreamTotalFrames = total;
    resetStreamRead(0);
    loadedDurations.clear();
    ++loadedGen_;
    loadInfo.clear();
    loadedTapePath         = path;
    loadedTapeReady        = true;
    loadedInitialLevel     = false;
    detachedSession_       = false;
    resetPlaybackState();
    audioStreamMode        = true;
    stopPulseAudio();
    fireClickIfModeChanged();
    lastError.clear();
    return true;
}

void CassetteDevice::setAudioOutputSampleRate(uint32_t hz)
{
    const uint32_t rate = std::max<uint32_t>(1, hz);
    std::lock_guard<std::mutex> lock(audioStreamMutex);
    audioOutputSampleRate = rate;
    if (!audioStreamDecoder || rate == audioStreamRate) return;

    // Prepare the replacement at the audible position before closing the
    // original. If the file moved, the paced reader adapts the still-open
    // decoder's rate to the new host rate.
    auto decoder = openStreamDecoder(loadedTapePath, rate);
    if (!decoder) {
        lastError = "Cannot reopen audio at the new sample rate: " + loadedTapePath;
        return;
    }
    ma_uint64 total = 0;
    if (ma_decoder_get_length_in_pcm_frames(decoder.get(), &total) != MA_SUCCESS) total = 0;
    const double position = (static_cast<double>(audioStreamCursor) + streamFrac_) * rate / audioStreamRate;
    const auto limit = total ? static_cast<double>(total)
                             : std::nextafter(static_cast<double>(INT64_MAX), 0.0);
    const bool wasAtEnd = audioStreamTotalFrames && audioStreamCursor >= audioStreamTotalFrames;
    const auto frame = wasAtEnd && total
        ? static_cast<uint64_t>(total)
        : static_cast<uint64_t>(std::min(std::round(position), limit));
    const bool atEnd = total && frame == total;
    if (!atEnd && frame != 0 && ma_decoder_seek_to_pcm_frame(decoder.get(), frame) != MA_SUCCESS) {
        lastError = "Cannot restore the audio position at the new sample rate: " + loadedTapePath;
        return;
    }
    audioStreamDecoder = std::move(decoder);
    audioStreamRate = rate;
    audioStreamTotalFrames = total;
    resetStreamRead(frame);
    if (atEnd) playbackActive = false;
    audioRampInSamplesRemaining = kAudioRampInSamples;
    lastError.clear();
}

void CassetteDevice::closeAudioStream()
{
    std::lock_guard<std::mutex> lock(audioStreamMutex);
    audioStreamDecoder.reset();
    resetStreamRead(0);
    audioStreamRate = 0;
    audioStreamTotalFrames = 0;
}

bool CassetteDevice::decodeMiniaudioTape(const std::string& path, std::vector<uint32_t>& durations,
                                         bool& initialLevel, std::string& error)
{
    // Cap: 30 minutes' worth of frames at 96 kHz (the file's own rate is
    // decoded, so a 44.1 kHz file may run about 65 minutes) — same as POM1.
    static constexpr uint64_t kMaxFrames = 30ull * 60ull * 96000ull;

    // Every channel, and one of them kept: the strongest, as decodeWavTape (an
    // average cancels a pair whose second channel is phase-inverted).
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_decoder decoder;
#ifdef _WIN32   // miniaudio's narrow opener reads the ANSI code page (Utf8Path.h)
    if (ma_decoder_init_file_w(pom2::fsPath(path).c_str(), &cfg, &decoder) != MA_SUCCESS) {
#else
    if (ma_decoder_init_file(path.c_str(), &cfg, &decoder) != MA_SUCCESS) {
#endif
        error = "Cannot decode audio file: " + path;
        return false;
    }

    const uint32_t sampleRate = decoder.outputSampleRate;
    if (sampleRate == 0) {
        ma_decoder_uninit(&decoder);
        error = "Decoded audio reports an invalid sample rate";
        return false;
    }

    constexpr size_t kChunkFrames = 4096;
    const size_t channels = std::max<size_t>(1, decoder.outputChannels);
    std::vector<float> raw(kChunkFrames * channels);
    float chunk[kChunkFrames];
    size_t tapeChannel = 0;
    const auto readChunk = [&](ma_uint64& got) {
        const ma_result r = ma_decoder_read_pcm_frames(&decoder, raw.data(), kChunkFrames, &got);
        for (size_t i = 0; i < static_cast<size_t>(got); ++i) chunk[i] = raw[i * channels + tapeChannel];
        return r;
    };
    uint64_t totalFrames = 0;
    PcmDurationDecoder decoded;
    decoded.sampleRate = sampleRate;
    // Level pass, as decodeWavTape's, then back to the start (re-opened when
    // the decoder cannot seek).
    {
        std::vector<PcmLevelStats> level(channels);
        std::vector<float> peaks(channels, 0.0f);
        while (level[0].n < kMaxFrames) {
            ma_uint64 got = 0;
            const ma_result r = readChunk(got);
            for (size_t i = 0; i < static_cast<size_t>(got); ++i)
                for (size_t ch = 0; ch < channels; ++ch) {
                    const float v = raw[i * channels + ch];
                    const float finite = std::isfinite(v) ? v : 0.0f;
                    level[ch].add(finite);
                    peaks[ch] = std::max(peaks[ch], std::fabs(finite));
                }
            if (got == 0 || r != MA_SUCCESS) break;
        }
        for (size_t ch = 1; ch < channels; ++ch)
            if (peaks[ch] > peaks[tapeChannel]) tapeChannel = ch;
        if (ma_decoder_seek_to_pcm_frame(&decoder, 0) != MA_SUCCESS) {
            ma_decoder_uninit(&decoder);
#ifdef _WIN32   // miniaudio's narrow opener reads the ANSI code page (Utf8Path.h)
            if (ma_decoder_init_file_w(pom2::fsPath(path).c_str(), &cfg, &decoder) != MA_SUCCESS) {
#else
            if (ma_decoder_init_file(path.c_str(), &cfg, &decoder) != MA_SUCCESS) {
#endif
                error = "Cannot decode audio file: " + path;
                return false;
            }
        }
        level[tapeChannel].calibrate(decoded);
    }
    while (totalFrames < kMaxFrames) {
        ma_uint64 framesRead = 0;
        const ma_result r = readChunk(framesRead);
        if (framesRead == 0) {
            if (r != MA_SUCCESS && r != MA_AT_END) {
                ma_decoder_uninit(&decoder);
                error = "Error while decoding audio file: " + path;
                return false;
            }
            break;
        }
        if (!consumePcm(decoded, chunk, static_cast<size_t>(framesRead),
                        error, kMaxRecordedTransitions)) {
            ma_decoder_uninit(&decoder);
            return false;
        }
        totalFrames += framesRead;
        if (r != MA_SUCCESS && r != MA_AT_END) {
            ma_decoder_uninit(&decoder);
            error = "Error while decoding audio file: " + path;
            return false;
        }
        if (r == MA_AT_END) break;
    }
    ma_decoder_uninit(&decoder);

    if (totalFrames >= kMaxFrames) {
        error = "Audio file exceeds 30-minute tape limit";
        return false;
    }

    if (!finishPcm(decoded, error, kMaxRecordedTransitions)) return false;
    durations    = std::move(decoded.durations);
    initialLevel = decoded.initialLevel;
    return true;
}

bool CassetteDevice::saveWavTape(const RecordingCopy& rec, const std::string& path,
                                 std::string& error)
{
    if (rec.durations.empty()) {
        error = "No cassette output has been recorded yet";
        return false;
    }
    if (rec.overflow) {
        error = "Cassette recording exceeded the transition limit";
        return false;
    }
    constexpr uint64_t kMaxWavSamples =
        static_cast<uint64_t>(kWavFileSampleRate) * 30u * 60u;
    uint64_t sampleCount = kWavFileSampleRate / 10;
    // An idle stretch of the capture (minutes between two SAVEs, the time
    // before the first) is written as two seconds of silence: at full
    // length any capture past 30 minutes could not be exported at all,
    // though its data was seconds long (bug hunt 2026-12-09). The level
    // after each segment is unchanged, so the data is intact.
    constexpr uint32_t kMaxSilenceCycles = 2u * kTapeFileTimebaseHz;
    for (uint32_t full : rec.durations) {
        const uint32_t d = std::min(full, kMaxSilenceCycles);
        const uint64_t n = std::max<uint64_t>(1, static_cast<uint64_t>(
            std::llround(static_cast<double>(d) * kWavFileSampleRate /
                         static_cast<double>(kTapeFileTimebaseHz))));
        if (n > kMaxWavSamples - sampleCount) {
            error = "Recording exceeds the 30-minute WAV limit";
            return false;
        }
        sampleCount += n;
    }
    std::vector<int16_t> pcm;
    pcm.reserve(static_cast<size_t>(sampleCount));
    bool level = rec.initialLevel;
    for (uint32_t full : rec.durations) {
        const uint32_t d = std::min(full, kMaxSilenceCycles);
        const uint32_t n = std::max<uint32_t>(1, static_cast<uint32_t>(
            std::llround(static_cast<double>(d) * static_cast<double>(kWavFileSampleRate) /
                         static_cast<double>(kTapeFileTimebaseHz))));
        const int16_t s = level ? 14000 : -14000;
        pcm.insert(pcm.end(), n, s);
        level = !level;
    }
    pcm.insert(pcm.end(), kWavFileSampleRate / 10, level ? 14000 : -14000);

    const size_t fullSize = pcm.size() * sizeof(int16_t);
    if (fullSize > UINT32_MAX - 36) {
        error = "Recording too large to save as WAV";
        return false;
    }
    const uint32_t dataSize = static_cast<uint32_t>(fullSize);
    const uint32_t riffSize = 36 + dataSize;

    if (!writeTapeAtomic(path, error, [&](std::ofstream& f) {
            f.write("RIFF", 4); writeLe32(f, riffSize);
            f.write("WAVE", 4);
            f.write("fmt ", 4); writeLe32(f, 16);
            writeLe16(f, 1); writeLe16(f, 1);
            writeLe32(f, kWavFileSampleRate);
            writeLe32(f, kWavFileSampleRate * sizeof(int16_t));
            writeLe16(f, sizeof(int16_t)); writeLe16(f, 16);
            f.write("data", 4); writeLe32(f, dataSize);
            f.write(reinterpret_cast<const char*>(pcm.data()),
                    static_cast<std::streamsize>(dataSize));
        })) return false;

    error.clear();
    return true;
}

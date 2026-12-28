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

// PrinterSoundDevice implementation — see the header for the grain model and
// why the scheduling cursor's cap is load-bearing.
//
// Values below are the reference's, kept rather than re-tuned: [D] web-a2e
// `src/js/printer/printer-sound.js:86-96` @ 345455a292. web-a2e attributes
// its energy band (head energy near ~900-1000 Hz, skirt to ~5 kHz) to
// "Backes et al; JSPE noise studies" — and the paper does not say it. Backes,
// Dürmuth, Gerling, Pinkal, Sporleder, "Acoustic Side-Channel Attacks on
// Printers", USENIX Security 2010 (usenix.org/event/sec10/tech/full_papers/
// Backes.pdf), measured an Epson LQ-300+II (24 needles), not an ImageWriter,
// found "most interesting features occur above 20 kHz" (§ 1.1) and gives no
// ~1 kHz figure. No matching JSPE study was identified.
// [A] Scott Lawrence's ImageWriter II recordings @ e7c6df53, decoded
// mono: 900–1000 Hz holds under 0.1% of the energy of all three print
// loops (docs/audits/sources-research-2026-12-28/printer_spectrum.py).
// [F] The individual grains still need isolated strikes and feeds recorded
// at known distances. A carriage loop mixes several mechanisms.
// [A] Backes et al. § 1.1 and Fig. 3, measured on that other printer: "there
// is a correlation between the number of needles and the intensity of the
// acoustic emanation" — what `strike(pins)` scales by.

#include "PrinterSoundDevice.h"
#include "HostPacing.h"
#include "Logger.h"
#include "VirtualIISoundLoader.h"

#include "third_party/miniaudio.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace pom2 {

namespace {

constexpr double kPi = 3.14159265358979323846;

// ── Grain shapes ─────────────────────────────────────────────────────────
// A pin strike is a short bright clack; a line feed is the platen, so it is
// longer, lower and narrower-Q. "Wide Q" matters: it is what keeps these
// broadband clicks instead of beeps.
constexpr double kCharDur     = 0.011;   // seconds
constexpr double kCharFreq    = 1500.0;
constexpr double kCharQ       = 0.9;
constexpr double kCharHp      = 600.0;
constexpr double kCharPeak    = 0.70;
constexpr double kCharSpacing = 0.005;   // grain-to-grain on the timeline
constexpr double kCharJitter  = 220.0;

constexpr double kLineDur     = 0.040;
constexpr double kLineFreq    = 950.0;
constexpr double kLineQ       = 1.4;
constexpr double kLineHp      = 300.0;
constexpr double kLinePeak    = 0.85;
constexpr double kLineSpacing = 0.022;
constexpr double kLineJitter  = 80.0;

/// The carriage sweep is one long grain, not a click.
constexpr double kReturnFreq    = 700.0;
constexpr double kReturnQ       = 2.2;
constexpr double kReturnHp      = 250.0;
constexpr double kReturnPeak    = 0.55;
constexpr double kReturnMinDur  = 0.03;
constexpr double kReturnMaxDur  = 0.50;
/// Real return speed: about 15 in/s, so a full 8" line takes just over half
/// a second — which is why the clamp above is where it is.
constexpr double kReturnSecondsPerInch = 1.0 / 15.0;

/// How far ahead of the clock the cursor may run. A dense burst thins past
/// this instead of queueing minutes of buzz.
constexpr double kMaxAheadSeconds = 0.20;

/// The recorded takes are close-mic; this keeps them level with the grains
/// at the printer channel's default volume.
constexpr float  kRecordedGain = 0.55f;
/// A feed at least this long is a form feed and gets a page-feed take.
constexpr double kPageFeedInches = 1.0;
/// The platen does not clack more often than this, whatever it is asked.
constexpr double kClackMinGapSeconds = 0.09;

/// Attack of every grain: near-instant, which is what makes it an impact.
constexpr double kAttackSeconds = 0.0008;
/// Envelope floor the decay aims at, matching the reference's exponential
/// ramp target.
constexpr double kEnvFloor = 0.0001;

bool decodePrinterSample(const std::string& path, std::vector<float>& data,
                         uint32_t& rate)
{
    if (!pom2::virtualIIContainerComplete(path)) return false;
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 1, 0);
    ma_decoder dec;
#ifdef _WIN32   // miniaudio's narrow opener reads the ANSI code page (Utf8Path.h)
    if (ma_decoder_init_file_w(pom2::fsPath(path).c_str(), &cfg, &dec) != MA_SUCCESS)
#else
    if (ma_decoder_init_file(path.c_str(), &cfg, &dec) != MA_SUCCESS)
#endif
        return decodeVirtualIIOriginal(path, data, rate, 20ull * 192000ull) && data.size() >= 8;
    rate = dec.outputSampleRate;
    ma_uint64 total = 0;
    if (ma_decoder_get_length_in_pcm_frames(&dec, &total) != MA_SUCCESS ||
        total < 2 || total > 20ull * 192000ull) {
        ma_decoder_uninit(&dec);
        return false;
    }
    data.assign(static_cast<size_t>(total), 0.0f);
    ma_uint64 got = 0;
    const ma_result result =
        ma_decoder_read_pcm_frames(&dec, data.data(), total, &got);
    ma_decoder_uninit(&dec);
    if (result != MA_SUCCESS && result != MA_AT_END) return false;
    data.resize(static_cast<size_t>(got));
    return data.size() >= 8;
}

} // namespace

// ── Biquads (RBJ cookbook) ───────────────────────────────────────────────

void PrinterSoundDevice::Biquad::bandpass(double f0, double q, double fs)
{
    const double w0    = 2.0 * kPi * f0 / fs;
    const double alpha = std::sin(w0) / (2.0 * q);
    const double a0    = 1.0 + alpha;
    // The cookbook's "constant 0 dB peak gain" band-pass (b0 = alpha): the
    // level at the centre stays the same as the jitter moves it.
    b0 =  alpha / a0;
    b1 = 0.0;
    b2 = -alpha / a0;
    a1 = -2.0 * std::cos(w0) / a0;
    a2 = (1.0 - alpha) / a0;
    x1 = x2 = y1 = y2 = 0.0;
}

void PrinterSoundDevice::Biquad::highpass(double f0, double fs)
{
    const double w0    = 2.0 * kPi * f0 / fs;
    const double alpha = std::sin(w0) / (2.0 * 0.707);
    const double c     = std::cos(w0);
    const double a0    = 1.0 + alpha;
    b0 = ((1.0 + c) / 2.0) / a0;
    b1 = (-(1.0 + c)) / a0;
    b2 = b0;
    a1 = (-2.0 * c) / a0;
    a2 = (1.0 - alpha) / a0;
    x1 = x2 = y1 = y2 = 0.0;
}

// ─────────────────────────────────────────────────────────────────────────

PrinterSoundDevice::PrinterSoundDevice() = default;

void PrinterSoundDevice::setSampleRate(uint32_t hz)
{
    std::lock_guard<std::mutex> lk(mtx_);
    sampleRate_ = (hz > 0) ? hz : kAudioSampleRate;
    // Grains in flight were built for the old rate; drop them rather than
    // letting them play at the wrong pitch and length.
    for (auto& g : grains_) g.active = false;
    nextGrainFrame_ = frameCounter_.load(std::memory_order_relaxed);
}

void PrinterSoundDevice::setVolume(float v)
{
    volume_.store(std::clamp(v, 0.0f, 2.0f), std::memory_order_relaxed);
}

float PrinterSoundDevice::noise()
{
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return static_cast<float>(static_cast<int32_t>(rng_)) * (1.0f / 2147483648.0f);
}

int PrinterSoundDevice::activeGrains() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    int n = 0;
    for (const auto& g : grains_) if (g.active) ++n;
    return n;
}

// ── CPU thread (the printer mechanism): schedule a grain ─────────────────

void PrinterSoundDevice::setHostPacing(double k)
{
    if (!(k > 0.0) || !std::isfinite(k)) k = 1.0;
    std::lock_guard<std::mutex> lk(mtx_);
    const double was = pacing_.load(std::memory_order_relaxed);
    pacing_.store(k, std::memory_order_relaxed);
    // k is a ratio of two products: its last bit is no change.
    if (std::fabs(k - was) <= 1e-9 * was) return;
    // What is scheduled was counted at the old k: left there, leaving 0.1 %
    // kept the printer silent (or running) for minutes.
    const uint64_t now = frameCounter_.load(std::memory_order_relaxed);
    const auto rescale = [&](uint64_t at) {
        return at > now ? now + static_cast<uint64_t>(static_cast<double>(at - now) * was / k) : at;
    };
    nextGrainFrame_ = rescale(nextGrainFrame_);
    loopUntil_.store(rescale(loopUntil_.load(std::memory_order_relaxed)), std::memory_order_relaxed);
    for (auto& g : grains_) g.active = false;
}

uint32_t PrinterSoundDevice::renderRate() const
{
    // The law (HostPacing.h): the x1 printer played k times faster. Every
    // time in here — a grain's length and spacing, its band, the platen's
    // clack gap, the loops' and takes' read rate — is the mechanism's, so
    // the whole device renders at the host rate over k.
    const uint32_t hz = sampleRate_ == 0 ? 44100 : sampleRate_;
    return pom2::pacedRenderRate(hz, pacing_.load(std::memory_order_relaxed));
}

void PrinterSoundDevice::schedule(double durSeconds, double freqHz, double q,
                                  double hpHz, double peak,
                                  double spacingSeconds, double jitterHz)
{
    if (peak <= 0.0) return;

    std::lock_guard<std::mutex> lk(mtx_);
    if (!powered_) return;

    const double   fs      = static_cast<double>(renderRate());   // HostPacing.h
    const uint64_t now     = frameCounter_.load(std::memory_order_relaxed);
    const uint64_t maxAhead = now + static_cast<uint64_t>(kMaxAheadSeconds * fs);

    // The cursor never goes backwards past the clock, and never runs more
    // than kMaxAheadSeconds in front of it. A burst denser than the printer
    // can voice therefore THINS — this early return is that thinning.
    //
    // The test is `>=`, not `>`, and that is load-bearing (bug hunt #13).
    // The clamp below pins the cursor EXACTLY on `maxAhead` once a burst
    // outruns the clock; with a strict `>` the pinned cursor still passed
    // this gate, so every further grain was scheduled on the identical
    // frame and the burst STACKED instead of thinning. A single
    // `carriageReturn(8.0)` was enough — its spacing is the sweep's own
    // length (0.53 s), far past the 0.2 s cap — and the 47 characters that
    // followed it inside one ImageWriter tick all attacked together: a
    // 0.44 full-scale step at the default volume 0.35, four times the
    // crackle bar. With `>=` the cursor is strictly increasing, so no two
    // grains can ever share a start frame.
    uint64_t start = std::max(now, nextGrainFrame_);
    if (start >= maxAhead) return;
    nextGrainFrame_ = std::min(start + static_cast<uint64_t>(spacingSeconds * fs),
                               maxAhead);

    Grain* slot = nullptr;
    for (auto& g : grains_) if (!g.active) { slot = &g; break; }
    if (!slot) return;                  // pool full: thin from the other end

    const double jitter = static_cast<double>(noise()) * jitterHz;
    // Under pacing k the grains render at fs/k: k times higher. Kept under
    // Nyquist of that rate, or the bandpass designs garbage.
    const double f0     = std::min(0.45 * fs, std::max(60.0, freqHz + jitter));

    slot->start = start;
    slot->end   = start + static_cast<uint64_t>(durSeconds * fs);
    slot->bp.bandpass(f0, q, fs);
    slot->hp.highpass(std::min(0.45 * fs, hpHz), fs);
    slot->peak = static_cast<float>(peak);

    // Near-instant attack, then an exponential decay that lands on the floor
    // exactly at `end` — the reference's two ramps, expressed per frame.
    const double attackFrames = std::max(1.0, kAttackSeconds * fs);
    const double decayFrames  = std::max(1.0, (durSeconds - kAttackSeconds) * fs);
    slot->attackStep = static_cast<float>(peak / attackFrames);
    slot->decayK     = static_cast<float>(
        std::pow(kEnvFloor / std::max(peak, 1e-6), 1.0 / decayFrames));
    slot->env       = 0.0f;
    slot->attacking = true;
    slot->active    = true;
}

void PrinterSoundDevice::strike(int pins)
{
    if (pins <= 0) return;
    if (recordedActive()) {
        // The loop IS a pass of the head, so a strike only has to keep it
        // running: long enough that a line of text is one take, short enough
        // that it stops with the head.
        armLoop(0.09);
        return;
    }
    if (sampled() && sampleReady()) {
        // A character is ~11 ms of head buzz; hold the recording a little
        // longer so a line of text fuses into one pass instead of a chatter
        // of restarts.
        const double amp = std::clamp(static_cast<double>(pins) / 9.0, 0.15, 1.0);
        armLoop(0.08 * (0.65 + 0.35 * amp));
        return;
    }
    // Loudness follows how many wires fired: a full stop and a 'W' are not
    // the same impact ([A] Backes et al. 2010 Fig. 3, on an Epson 24-pin; the
    // linear pins/9 law is [F], tuned by ear).
    const double amp = std::clamp(static_cast<double>(pins) / 9.0, 0.15, 1.0);
    schedule(kCharDur, kCharFreq, kCharQ, kCharHp, kCharPeak * amp,
             kCharSpacing, kCharJitter);
}

void PrinterSoundDevice::paperFeed(double inches)
{
    inches = std::fabs(inches);
    if (inches <= 0.0) return;
    if (recordedActive()) {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!powered_) return;
        if (inches >= kPageFeedInches) {
            // A form feed: the take whose length is nearest the travel.
            fire(recPageFeed_[inches < 3.0 ? 0 : inches < 7.0 ? 1 : 2], kRecordedGain);
            return;
        }
        // One clack per line feed, the three takes in turn so a listing does
        // not sound like one sample on repeat — and not more often than the
        // platen can: a run of micro-feeds (bit-image rows) is one motion.
        const uint64_t now = frameCounter_.load(std::memory_order_relaxed);
        const uint32_t sr  = renderRate();
        if (anyClack_ && now - lastClackFrame_ <
                static_cast<uint64_t>(kClackMinGapSeconds * sr)) return;
        anyClack_ = true;
        lastClackFrame_ = now;
        fire(recLineFeed_[lineFeedTurn_++ % 3], kRecordedGain);
        return;
    }
    if (sampled() && sampleReady()) {
        armLoop(std::clamp(inches * 0.15, 0.04, 0.35));
        return;
    }
    // One line feed = one platen grain. A long feed (form feed) is louder,
    // not longer: the reference's line grain is a fixed 40 ms.
    const double amp = std::clamp(inches / (1.0 / 6.0), 0.4, 1.0);
    schedule(kLineDur, kLineFreq, kLineQ, kLineHp, kLinePeak * amp,
             kLineSpacing, kLineJitter);
}

void PrinterSoundDevice::carriageReturn(double inches)
{
    inches = std::fabs(inches);
    if (inches < 0.05) return;          // a short hop is not a sweep
    if (recordedActive() || (sampled() && sampleReady())) {
        const double dur = std::clamp(inches * kReturnSecondsPerInch,
                                      kReturnMinDur, kReturnMaxDur);
        armLoop(dur);
        return;
    }
    const double dur = std::clamp(inches * kReturnSecondsPerInch,
                                  kReturnMinDur, kReturnMaxDur);
    const double amp = std::clamp(inches / 8.0, 0.35, 1.0);
    // Spacing equals the duration: the sweep owns the cursor for its whole
    // length, so characters printed "during" it queue behind rather than
    // stacking on top.
    schedule(dur, kReturnFreq, kReturnQ, kReturnHp, kReturnPeak * amp,
             dur, 40.0);
}

void PrinterSoundDevice::power(bool on)
{
    std::lock_guard<std::mutex> lk(mtx_);
    const bool changed = on != powered_;
    powered_ = on;
    if (!on) {
        // Switching off silences the mechanism at once — no coasting.
        for (auto& g : grains_) g.active = false;
        for (auto& v : shots_) v.take = nullptr;
        nextGrainFrame_ = frameCounter_.load(std::memory_order_relaxed);
        loopUntil_.store(nextGrainFrame_, std::memory_order_relaxed);
    }
    // The switch itself, then the head homing — only on a real change, so
    // attaching the sink to a printer that is already on stays silent.
    if (changed && recordedActive()) {
        if (on) fire(recPowerUp_[powerUpTurn_++ % kPowerUps], kRecordedGain);
        else    fire(recPowerSwitch_, kRecordedGain);
    }
}

void PrinterSoundDevice::printQuality(int tier)
{
    quality_.store(std::clamp(tier, 0, kQualities - 1), std::memory_order_relaxed);
}

void PrinterSoundDevice::tearOff()
{
    if (!recordedActive()) return;
    std::lock_guard<std::mutex> lk(mtx_);
    fire(recTear_[tearTurn_++ % 5], kRecordedGain);
}

void PrinterSoundDevice::fire(const Take& take, float gain)
{
    if (take.data.size() < 8) return;
    Shot* slot = nullptr;
    for (auto& v : shots_) if (!v.take) { slot = &v; break; }
    if (!slot) {
        // All busy: the one furthest along is the one least missed.
        slot = &shots_[0];
        for (auto& v : shots_)
            if (v.pos / static_cast<double>(v.take->data.size()) >
                slot->pos / static_cast<double>(slot->take->data.size())) slot = &v;
    }
    slot->take = &take;
    slot->pos  = 0.0;
    slot->gain = gain;
}

int PrinterSoundDevice::activeShots() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    int n = 0;
    for (const auto& v : shots_) if (v.take) ++n;
    return n;
}

void PrinterSoundDevice::setRecorded(bool on)
{
    useRecorded_.store(on, std::memory_order_release);
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& g : grains_) g.active = false;
    for (auto& v : shots_) v.take = nullptr;
    loopUntil_.store(frameCounter_.load(std::memory_order_relaxed),
                     std::memory_order_relaxed);
}

bool PrinterSoundDevice::loadRecordedBank(const std::string& dir)
{
    namespace fs = std::filesystem;
    recReady_.store(false, std::memory_order_release);
    const auto load = [&dir](const char* name, Take& out, bool loop) {
        std::vector<float> data;
        uint32_t rate = 0;
        const std::string path = pom2::utf8(pom2::fsPath(dir) / pom2::fsPath(name));
        if (!decodePrinterSample(path, data, rate)) return false;
        if (loop) {
            // An MP3 carries encoder padding at both ends: a few dozen
            // milliseconds of near silence that would be a hole in every
            // turn of the loop. Trim to the first and last audible sample,
            // then blend the seam the way `loadSample` does.
            constexpr float kFloor = 0.004f;
            size_t a = 0, b = data.size();
            while (a < b && std::fabs(data[a]) < kFloor) ++a;
            while (b > a && std::fabs(data[b - 1]) < kFloor) --b;
            if (b - a < 256) return false;
            data.erase(data.begin() + static_cast<std::ptrdiff_t>(b), data.end());
            data.erase(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(a));
            const size_t n = data.size();
            const size_t window = std::min<size_t>(132, n / 4);
            for (size_t i = 0; i < window; ++i) {
                const float alpha = static_cast<float>(i + 1) / static_cast<float>(window);
                const size_t k = n - window + i;
                data[k] = data[k] * (1.0f - alpha) + data[i] * alpha;
            }
            data.erase(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(window));
        }
        out.data = std::move(data);
        out.rate = rate == 0 ? 44100 : rate;
        return true;
    };
    {
        std::lock_guard<std::mutex> lk(mtx_);
        for (auto& v : shots_) v.take = nullptr;    // they point into the takes
        // Index = the quality tier `printQuality` reports.
        bool ok = load("print_medium_loop.mp3", recLoop_[0], true);
        ok = load("print_draft_loop.mp3", recLoop_[1], true) && ok;
        ok = load("print_nlq_loop.mp3", recLoop_[2], true) && ok;
        bool feeds = false;
        static const char* const kLineFeeds[3] = {
            "line_feed_01.mp3", "line_feed_02.mp3", "line_feed_03.mp3" };
        for (int i = 0; i < 3; ++i) feeds = load(kLineFeeds[i], recLineFeed_[i], false) || feeds;
        (void)load("page_feed_short.mp3",  recPageFeed_[0], false);
        (void)load("page_feed_medium.mp3", recPageFeed_[1], false);
        (void)load("page_feed_long.mp3",   recPageFeed_[2], false);
        static const char* const kTears[5] = {
            "paper_tear_01.mp3", "paper_tear_02.mp3", "paper_tear_03.mp3",
            "paper_tear_04.mp3", "paper_tear_05.mp3" };
        for (int i = 0; i < 5; ++i) (void)load(kTears[i], recTear_[i], false);
        (void)load("power_switch.mp3", recPowerSwitch_, false);
        static const char* const kPowerUpNames[kPowerUps] = {
            "powerup_01.mp3", "powerup_02_closed.mp3", "powerup_03.mp3",
            "powerup_04_quick.mp3", "powerup_05_color.mp3", "powerup_06_mono.mp3" };
        for (int i = 0; i < kPowerUps; ++i) (void)load(kPowerUpNames[i], recPowerUp_[i], false);
        if (!ok || !feeds) {
            pom2::log().debug("PrinterSound", "no recorded ImageWriter II bank in " + dir);
            return false;
        }
    }
    recReady_.store(true, std::memory_order_release);
    pom2::log().debug("PrinterSound",
        "loaded the recorded ImageWriter II bank (Scott Lawrence, CC BY) from " + dir);
    return true;
}

bool PrinterSoundDevice::loadSample(const std::string& wavPath)
{
    std::vector<float> data;
    uint32_t rate = 0;
    if (!decodePrinterSample(wavPath, data, rate)) {
        pom2::log().warn("PrinterSound", "Virtual ][ sample missing: " + wavPath);
        return false;
    }
    loopReady_.store(false, std::memory_order_release);
    // Same wrap blend the floppy motor uses, so a 15 s loop does not tick.
    const size_t n = data.size();
    const size_t window = std::min<size_t>(132, n / 4);
    for (size_t i = 0; i < window; ++i) {
        const float alpha = static_cast<float>(i + 1) / static_cast<float>(window);
        const size_t k = n - window + i;
        data[k] = data[k] * (1.0f - alpha) + data[i] * alpha;
    }
    data.erase(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(window));
    loop_ = std::move(data);
    loopRate_ = rate == 0 ? 44100 : rate;
    loopPos_ = 0.0;
    loopReady_.store(true, std::memory_order_release);
    pom2::log().debug("PrinterSound", "loaded Virtual ][ matrix sample " + wavPath);
    return true;
}

bool PrinterSoundDevice::canDecodeSample(const std::string& wavPath)
{
    std::vector<float> data;
    uint32_t rate = 0;
    return decodePrinterSample(wavPath, data, rate);
}

void PrinterSoundDevice::setSampled(bool on)
{
    useLoop_.store(on, std::memory_order_release);
    if (!on) return;
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& g : grains_) g.active = false;
}

void PrinterSoundDevice::armLoop(double seconds)
{
    if (!(seconds > 0.0)) return;
    {
        // The sampled bank obeys the power switch like the grains do
        // (schedule()); power(false) clamped the loop once, and the next
        // strike re-armed it on a printer that was off.
        std::lock_guard<std::mutex> lk(mtx_);
        if (!powered_) return;
    }
    const uint32_t sr = renderRate();
    const uint64_t now = frameCounter_.load(std::memory_order_relaxed);
    const uint64_t ext = now + static_cast<uint64_t>(seconds * static_cast<double>(sr));
    uint64_t cur = loopUntil_.load(std::memory_order_relaxed);
    while (ext > cur &&
           !loopUntil_.compare_exchange_weak(cur, ext, std::memory_order_relaxed)) {
    }
}

void PrinterSoundDevice::mixShots(float* output, int frameCount, float vol)
{
    const uint32_t sr = renderRate();
    for (auto& v : shots_) {
        if (!v.take) continue;
        const auto& d = v.take->data;
        const double step = static_cast<double>(v.take->rate) / static_cast<double>(sr);
        for (int i = 0; i < frameCount; ++i) {
            const size_t k = static_cast<size_t>(v.pos);
            if (k + 1 >= d.size()) { v.take = nullptr; break; }
            const float frac = static_cast<float>(v.pos - static_cast<double>(k));
            output[i] += (d[k] + frac * (d[k + 1] - d[k])) * v.gain * vol;
            v.pos += step;
        }
    }
}

void PrinterSoundDevice::mixLoop(const std::vector<float>& take, uint32_t takeRate,
                                 float* output, int frameCount, uint64_t base, float vol)
{
    if (take.size() < 2 || vol <= 0.0f)
        return;
    const uint64_t until = loopUntil_.load(std::memory_order_relaxed);
    if (base >= until) { loopEnv_ = 0.0f; return; }   // the release ends by `until`
    const uint32_t sr = renderRate();
    const double rate = static_cast<double>(takeRate) / static_cast<double>(sr);
    if (!(rate > 0.0) || rate > 1e6) return;
    const double len = static_cast<double>(take.size());
    // One envelope for both edges. The cursor resumes wherever the last pass
    // stopped — mid-waveform — so starting at full gain was a step from
    // silence, a click on every strike after a pause. The release begins
    // kFade frames before `until` and so is finished by it; a strike that
    // extends `until` during the release ramps back up from where the
    // envelope is instead of jumping to full gain.
    constexpr uint64_t kFade = 96;
    constexpr float    kStep = 1.0f / static_cast<float>(kFade);
    // The take is a close-mic recording. 0.55 keeps it under the grain
    // model's level at the printer channel's default 0.35.
    const float baseGain = vol * 0.55f;
    for (int i = 0; i < frameCount; ++i) {
        const uint64_t f = base + static_cast<uint64_t>(i);
        if (f + kFade < until) loopEnv_ = std::min(1.0f, loopEnv_ + kStep);
        else                   loopEnv_ = std::max(0.0f, loopEnv_ - kStep);
        if (loopEnv_ <= 0.0f) {
            if (f >= until) break;
            continue;
        }
        while (loopPos_ >= len) loopPos_ -= len;
        while (loopPos_ < 0.0)  loopPos_ += len;
        const size_t k = static_cast<size_t>(loopPos_);
        const size_t k1 = (k + 1 >= take.size()) ? 0 : k + 1;
        const float frac = static_cast<float>(loopPos_ - static_cast<double>(k));
        output[i] += (take[k] + frac * (take[k1] - take[k])) * baseGain * loopEnv_;
        loopPos_ += rate;
    }
}

// ── Audio thread ─────────────────────────────────────────────────────────

void PrinterSoundDevice::fillAudioBuffer(float* output, int frameCount)
{
    if (frameCount <= 0) return;

    const float vol = muted_.load(std::memory_order_relaxed)
                          ? 0.0f
                          : volume_.load(std::memory_order_relaxed);

    std::lock_guard<std::mutex> lk(mtx_);
    const uint64_t base = frameCounter_.load(std::memory_order_relaxed);

    if (useLoop_.load(std::memory_order_acquire)) {
        if (loopReady_.load(std::memory_order_acquire))
            mixLoop(loop_, loopRate_, output, frameCount, base, vol);
        frameCounter_.store(base + static_cast<uint64_t>(frameCount),
                            std::memory_order_relaxed);
        return;
    }
    if (recordedActive()) {
        const Take& loop = recLoop_[quality_.load(std::memory_order_relaxed)];
        mixLoop(loop.data, loop.rate, output, frameCount, base, vol);
        mixShots(output, frameCount, vol);
        frameCounter_.store(base + static_cast<uint64_t>(frameCount),
                            std::memory_order_relaxed);
        return;
    }

    for (auto& g : grains_) {
        if (!g.active) continue;

        for (int i = 0; i < frameCount; ++i) {
            const uint64_t f = base + static_cast<uint64_t>(i);
            if (f < g.start) continue;          // scheduled ahead of this buffer
            if (f >= g.end) { g.active = false; break; }

            // Attack to the peak, then exponential decay to the floor.
            //
            // The phase is a FLAG, not `env < peak`. Every grain here has an
            // attack step bigger than one decay step (a char grain gains
            // 0.0198 per frame and loses 0.0136), so the comparison flipped
            // straight back to attack the instant a decay step lowered env —
            // the envelope locked into a two-frame oscillation just under the
            // peak and every voice became a flat-top burst cut off dead at
            // `end`. Only a grain shorter than ~7.5 ms would ever have decayed,
            // and the shortest constant here is 11 ms.
            if (g.attacking) {
                g.env += g.attackStep;
                if (g.env >= g.peak) { g.env = g.peak; g.attacking = false; }
            } else {
                g.env *= g.decayK;
            }

            const float n = noise();
            const float s = g.hp.run(g.bp.run(n)) * g.env;
            if (vol > 0.0f) output[i] += s * vol;
        }
    }

    frameCounter_.store(base + static_cast<uint64_t>(frameCount),
                        std::memory_order_relaxed);
}

} // namespace pom2

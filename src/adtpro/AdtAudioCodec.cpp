// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/AdtAudioCodec.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pom2 {
namespace adtaudio {

uint8_t checksum(const uint8_t* bytes, std::size_t count)
{
    uint8_t sum = 0xFF;
    for (std::size_t i = 0; i < count; ++i) sum ^= bytes[i];
    return sum;
}

std::vector<double> encodeHalfCycles(const uint8_t* bytes, std::size_t count, int leaderCycles)
{
    std::vector<double> out;
    if (leaderCycles < 1) leaderCycles = 1;
    out.reserve(static_cast<std::size_t>(leaderCycles) * 2 + (count + 1) * 16 + 3);
    out.insert(out.end(), static_cast<std::size_t>(leaderCycles) * 2, kLeaderHalf);
    out.push_back(kSyncFirst);
    out.push_back(kSyncSecond);
    const auto byteOut = [&out](uint8_t b) {
        for (int bit = 7; bit >= 0; --bit) {
            const double half = ((b >> bit) & 1) ? kOneHalf : kZeroHalf;
            out.push_back(half);
            out.push_back(half);
        }
    };
    for (std::size_t i = 0; i < count; ++i) byteOut(bytes[i]);
    byteOut(checksum(bytes, count));
    out.push_back(kTailHalf);
    return out;
}

std::vector<uint32_t> toMachineCycles(const std::vector<double>& halves, double clockHz)
{
    std::vector<uint32_t> out;
    out.reserve(halves.size());
    double carry = 0.0;
    for (double h : halves) {
        const double exact = h * clockHz + carry;
        double whole = std::floor(exact + 0.5);
        if (whole < 1.0) whole = 1.0;
        carry = exact - whole;
        out.push_back(static_cast<uint32_t>(whole));
    }
    return out;
}

void renderSamples(const std::vector<double>& halves, uint32_t rate, float amplitude,
                   std::vector<float>& out, double lead, double trail)
{
    if (rate == 0) return;
    const double r = static_cast<double>(rate);
    out.insert(out.end(), static_cast<std::size_t>(lead * r), 0.0f);
    // Each sample is the mean of the square wave over its own period, so an
    // edge that falls inside a sample leaves a value between the two levels
    // and its time can be read back (SampleSlicer's zero crossing).
    double level = amplitude;            // the level BEFORE the next edge
    double edge = 0.0;                   // sample time of the next edge
    std::size_t next = 0;                // the half-cycle that ends at `edge`
    if (!halves.empty()) edge = halves[0] * r;
    double total = 0.0;
    for (double h : halves) total += h;
    const std::size_t count = static_cast<std::size_t>(std::ceil(total * r));
    for (std::size_t i = 0; i < count; ++i) {
        const double begin = static_cast<double>(i), end = begin + 1.0;
        double acc = 0.0, at = begin;
        while (next < halves.size() && edge < end) {
            acc += level * (edge - at);
            at = edge;
            level = -level;
            ++next;
            if (next < halves.size()) edge += halves[next] * r;
        }
        acc += level * (end - at);
        out.push_back(static_cast<float>(acc));
    }
    // Let the line go without a step: 5 ms down to zero.
    const std::size_t fade = static_cast<std::size_t>(0.005 * r);
    const float last = out.empty() ? 0.0f : out.back();
    for (std::size_t i = 0; i < fade; ++i)
        out.push_back(last * (1.0f - static_cast<float>(i + 1) / static_cast<float>(fade)));
    out.insert(out.end(), static_cast<std::size_t>(trail * r), 0.0f);
}

// ── HalfCycleDecoder ─────────────────────────────────────────────────────

void HalfCycleDecoder::reset()
{
    state_ = State::Idle;
    leader_ = 0;
    leaderSum_ = 0.0;
    scale_ = 1.0;
    havePrev_ = false;
    bits_ = 0;
    shift_ = 0;
    bytes_.clear();
    streamed_ = 0;
}

void HalfCycleDecoder::drain(std::vector<uint8_t>& out)
{
    if (state_ != State::Data) return;
    while (streamed_ + 1 < bytes_.size()) out.push_back(bytes_[streamed_++]);
}

void HalfCycleDecoder::finish()
{
    if (!bytes_.empty()) {
        Packet p;
        const uint8_t sum = bytes_.back();
        bytes_.pop_back();
        p.checksumOk = checksum(bytes_.data(), bytes_.size()) == sum;
        p.streamed = std::min(streamed_, bytes_.size());
        p.bytes = std::move(bytes_);
        ready_.push_back(std::move(p));
    }
    reset();
}

void HalfCycleDecoder::silence()
{
    if (state_ == State::Data) finish();
    else reset();
}

bool HalfCycleDecoder::take(Packet& out)
{
    if (ready_.empty()) return false;
    out = std::move(ready_.front());
    ready_.pop_front();
    return true;
}

void HalfCycleDecoder::push(double d)
{
    switch (state_) {
    case State::Idle:
    case State::Leader: {
        // A leader half-cycle, at any speed within 25 % of the nominal one;
        // `leaderSum_` is a running mean that gives the scale.
        const double mean = leader_ > 0 ? leaderSum_ : kLeaderHalf;
        if (d >= 0.75 * kLeaderHalf && d <= 1.25 * kLeaderHalf) {
            leaderSum_ = leader_ == 0 ? d : leaderSum_ + (d - leaderSum_) / 16.0;
            if (leader_ < 1 << 20) ++leader_;
            state_ = State::Leader;
        } else if (state_ == State::Leader && leader_ >= kMinLeader && d < 0.65 * mean) {
            // [C] $FF0A-$FF0F: the first half-cycle shorter than the test
            // count is the sync bit's.
            scale_ = std::clamp(mean / kLeaderHalf, 0.8, 1.25);
            state_ = State::SyncSecond;
        } else {
            reset();
        }
        break;
    }
    case State::SyncSecond:
        // [C] $FF11: "skip second sync half-cycle", whatever its length.
        if (d > 3.0 * kOneHalf * scale_) { reset(); break; }
        state_ = State::Data;
        havePrev_ = false;
        bits_ = 0;
        shift_ = 0;
        bytes_.clear();
        break;
    case State::Data:
        if (d > 3.0 * kOneHalf * scale_) { finish(); break; }   // the tail, or the tone stopped
        if (!havePrev_) { prev_ = d; havePrev_ = true; break; }
        havePrev_ = false;
        // [C] $FCEE-$FCF7: one count across the two half-cycles; the test
        // value sits between 500 usec ('0') and 1000 usec ('1'). [F] 750
        // usec is POM2's midpoint: the ROM's own falls at ~812 cycles
        // (~0.79 ms, CassetteRecords.cpp), the client's (audproto.asm:790
        // `ldy #$19`, a 27-cycle RDBIT) at ~752 (~0.74 ms); the Apple sends
        // ROM-timed 0.5 / 1.0 ms cycles, far from all three. Settled by:
        // captures of a real Apple II whose cycles fall between them.
        shift_ = static_cast<uint8_t>((shift_ << 1) |
                                      ((prev_ + d) > (kZeroHalf + kOneHalf) * scale_ ? 1 : 0));
        if (++bits_ == 8) {
            bytes_.push_back(shift_);
            bits_ = 0;
            shift_ = 0;
        }
        break;
    }
}

// ── SampleSlicer ─────────────────────────────────────────────────────────

SampleSlicer::SampleSlicer(uint32_t rate) : rate_(rate ? rate : 44100)
{
    const double r = static_cast<double>(rate_);
    // DC removal: one pole at 30 Hz, a tenth of the droop a 650 usec
    // half-cycle could see. [F] POM2's choice.
    hpA_ = 1.0 / (1.0 + 2.0 * 3.14159265358979323846 * 30.0 / r);
    decay_ = std::exp(-1.0 / (0.05 * r));
}

void SampleSlicer::push(const float* mono, std::size_t count, HalfCycleDecoder& into)
{
    const double quiet = HalfCycleDecoder::kQuiet * static_cast<double>(rate_);
    for (std::size_t i = 0; i < count; ++i, now_ += 1.0) {
        double x = static_cast<double>(mono[i]);
        if (!(x == x)) x = 0.0;                        // NaN from a device: silence
        const double y = hpA_ * (y1_ + x - x1_);
        // The zero crossing between the last sample and this one.
        if ((y1_ < 0.0 && y >= 0.0) || (y1_ > 0.0 && y <= 0.0))
            lastZero_ = now_ - 1.0 + y1_ / (y1_ - y);
        x1_ = x;
        y1_ = y;
        const double mag = std::fabs(y);
        envelope_ = std::max(mag, envelope_ * decay_);
        const double h = kHysteresis * envelope_;
        int sign = sign_;
        if (envelope_ >= kFloor) {
            if (y > h) sign = 1;
            else if (y < -h) sign = -1;
        }
        if (sign != sign_) {
            const bool first = sign_ == 0;
            sign_ = sign;
            const double t = (lastZero_ > lastEdge_ && lastZero_ <= now_) ? lastZero_ : now_;
            if (!first && lastEdge_ >= 0.0 && !quietSent_)
                into.push((t - lastEdge_) / static_cast<double>(rate_));
            lastEdge_ = t;
            quietSent_ = false;
        } else if (!quietSent_ && now_ - lastEdge_ > quiet) {
            into.silence();
            quietSent_ = true;
        }
    }
}

// ── WAV ──────────────────────────────────────────────────────────────────

namespace {

void put16(std::vector<uint8_t>& out, uint32_t v)
{
    out.push_back(static_cast<uint8_t>(v));
    out.push_back(static_cast<uint8_t>(v >> 8));
}
void put32(std::vector<uint8_t>& out, uint32_t v)
{
    put16(out, v & 0xFFFF);
    put16(out, v >> 16);
}
uint32_t get16(const uint8_t* p) { return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8); }
uint32_t get32(const uint8_t* p) { return get16(p) | (get16(p + 2) << 16); }

} // namespace

std::vector<uint8_t> wavFile(const std::vector<float>& samples, uint32_t rate)
{
    std::vector<uint8_t> out;
    const uint32_t dataBytes = static_cast<uint32_t>(samples.size() * 2);
    out.reserve(44 + dataBytes);
    out.insert(out.end(), {'R', 'I', 'F', 'F'});
    put32(out, 36 + dataBytes);
    out.insert(out.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    put32(out, 16);
    put16(out, 1);            // PCM
    put16(out, 1);            // mono
    put32(out, rate);
    put32(out, rate * 2);     // bytes per second
    put16(out, 2);            // block align
    put16(out, 16);           // bits
    out.insert(out.end(), {'d', 'a', 't', 'a'});
    put32(out, dataBytes);
    for (float s : samples) {
        const float c = s != s ? 0.0f : std::clamp(s, -1.0f, 1.0f);
        const auto v = static_cast<int16_t>(std::lround(c * 32767.0f));
        put16(out, static_cast<uint16_t>(v));
    }
    return out;
}

bool parseWav(const std::vector<uint8_t>& file, std::vector<float>& samples, uint32_t& rate,
              const char*& error)
{
    samples.clear();
    rate = 0;
    if (file.size() < 12 || std::memcmp(file.data(), "RIFF", 4) != 0 ||
        std::memcmp(file.data() + 8, "WAVE", 4) != 0) {
        error = "not a WAV file";
        return false;
    }
    uint32_t format = 0, channels = 0, bits = 0;
    std::size_t pos = 12;
    while (pos + 8 <= file.size()) {
        const uint8_t* chunk = file.data() + pos;
        const std::size_t size = get32(chunk + 4);
        const std::size_t body = pos + 8;
        const std::size_t have = std::min(size, file.size() - body);
        if (std::memcmp(chunk, "fmt ", 4) == 0 && have >= 16) {
            format = get16(file.data() + body);
            channels = get16(file.data() + body + 2);
            rate = get32(file.data() + body + 4);
            bits = get16(file.data() + body + 14);
            // WAVE_FORMAT_EXTENSIBLE: the real format opens the sub-format GUID.
            if (format == 0xFFFE && have >= 26) format = get16(file.data() + body + 24);
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            if (!channels || !rate || (format != 1 && format != 3) ||
                (bits != 8 && bits != 16 && bits != 24 && bits != 32) || (format == 3 && bits != 32)) {
                error = "only uncompressed PCM or 32-bit float WAV files are read";
                return false;
            }
            const std::size_t width = bits / 8, frame = width * channels;
            const std::size_t frames = have / frame;
            samples.reserve(frames);
            const uint8_t* p = file.data() + body;
            // One channel, the strongest, not the average: a stereo rip whose
            // second channel is inverted cancels to nothing.
            std::vector<float> all;
            std::vector<float> peaks(channels, 0.0f);
            all.reserve(frames * channels);
            for (std::size_t f = 0; f < frames; ++f)
                for (uint32_t c = 0; c < channels; ++c, p += width) {
                    double s = 0.0;
                    if (format == 3) {
                        float v;
                        std::memcpy(&v, p, 4);
                        s = v;
                    } else if (bits == 8) {
                        s = (static_cast<double>(p[0]) - 128.0) / 128.0;
                    } else if (bits == 16) {
                        s = static_cast<int16_t>(get16(p)) / 32768.0;
                    } else if (bits == 24) {
                        const int32_t v = static_cast<int32_t>((get16(p) | (static_cast<uint32_t>(p[2]) << 16)) << 8) >> 8;
                        s = v / 8388608.0;
                    } else {
                        s = static_cast<int32_t>(get32(p)) / 2147483648.0;
                    }
                    const float v = std::isfinite(s) ? static_cast<float>(s) : 0.0f;
                    all.push_back(v);
                    peaks[c] = std::max(peaks[c], std::fabs(v));
                }
            const auto tape = static_cast<std::size_t>(std::max_element(peaks.begin(), peaks.end()) - peaks.begin());
            for (std::size_t f = 0; f < frames; ++f) samples.push_back(all[f * channels + tape]);
            return true;
        }
        // A chunk that claims more than the file holds ends the walk: on a
        // 32-bit size_t, body + size wrapped back into the file and the
        // loop never ended.
        if (size > file.size() - body) break;
        pos = body + size + (size & 1);
    }
    error = "the WAV file has no sound data";
    return false;
}

} // namespace adtaudio
} // namespace pom2

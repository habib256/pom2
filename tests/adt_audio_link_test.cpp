// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// adt_audio — the ADTPro Server's cassette transport for a REAL Apple II
// (AdtAudioLink), with the sound card replaced by a simulated one: an
// "Apple II" that hears the samples POM2 plays (at 44.1 kHz), decodes them,
// and answers with samples of its own (at 48 kHz, quiet, with a DC offset and
// noise), in simulated time — the server's answer takes as long to play as
// its sound lasts, and what the Apple sends while POM2 still plays is lost,
// as on a real line. A whole disk image is received and one is sent, with a
// transmission cut short on the way.
//
// What this does NOT prove: a real sound card (AudioCaptureDevice,
// AudioLineOutput) and a real Apple II. The Monitor ROM and ADTPro's real
// client on this signal: `adt_cassette`.

#include "TestTempPath.h"
#include "AdtTestClient.h"
#include "adtpro/AdtAudioCodec.h"
#include "adtpro/AdtAudioLink.h"
#include "adtpro/AdtEngine.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace adttest;
using namespace pom2;

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } } while (0)

constexpr uint32_t kOutRate = 44100;   // POM2 plays
constexpr uint32_t kInRate = 48000;    // POM2 listens

class FakeApple final : public AdtAudioPort
{
public:
    /// What the Apple does with a transmission it decoded.
    std::function<void(const adtaudio::Packet&)> onPacket;

    bool open(std::string&) override { opened = true; return true; }
    void close() override { opened = false; }
    uint32_t inputRate() const override { return kInRate; }
    uint32_t outputRate() const override { return kOutRate; }
    std::string inputName() const override { return "fake line in"; }
    std::string outputName() const override { return "fake line out"; }
    std::size_t read(float* out, std::size_t max) override
    {
        const std::size_t n = std::min(max, static_cast<std::size_t>(budget_));
        for (std::size_t i = 0; i < n; ++i) {
            float v = 0.0f;
            if (!toServer_.empty()) { v = toServer_.front(); toServer_.pop_front(); }
            noise_ = noise_ * 1664525u + 1013904223u;
            // Quiet, off centre, a little noisy: a real input.
            out[i] = v * 0.25f + 0.1f + static_cast<float>(static_cast<int32_t>(noise_)) / 2147483648.0f * 0.004f;
        }
        budget_ -= static_cast<double>(n);
        return n;
    }
    std::size_t write(const float* samples, std::size_t count) override
    {
        const std::size_t n = std::min(count, kRing - std::min(kRing, line_.size()));
        line_.insert(line_.end(), samples, samples + n);
        return n;
    }
    std::size_t pendingOutput() const override { return line_.size(); }
    bool lost(std::string& why) const override
    {
        if (gone) why = "the fake sound card went away";
        return gone;
    }

    /// `seconds` of simulated time: the Apple hears that much of the line
    /// (silence when POM2 plays nothing), POM2's input gets that much.
    void tick(double seconds)
    {
        const std::size_t n = static_cast<std::size_t>(seconds * kOutRate);
        std::vector<float> heard(n, 0.0f);
        // A stalled output plays nothing: its queue stays where it is.
        for (std::size_t i = 0; i < n && !line_.empty() && !stalled; ++i) { heard[i] = line_.front(); line_.pop_front(); }
        slicer_.push(heard.data(), heard.size(), decoder_);
        adtaudio::Packet p;
        while (decoder_.take(p)) {
            ++heardPackets;
            if (onPacket) onPacket(p);
        }
        budget_ += seconds * kInRate;
    }
    /// The Apple transmits (its `aud_send`: a 2-unit header, about 0.33 s).
    void transmit(const Bytes& bytes, std::size_t cutAfterHalfCycles = 0)
    {
        std::vector<double> h = adtaudio::encodeHalfCycles(bytes.data(), bytes.size(), 256);
        // The ROM writes no tail: after its last edge the output stays
        // where it is, and an AC-coupled line lets it drift back.
        h.back() = 0.02;
        if (cutAfterHalfCycles && cutAfterHalfCycles < h.size()) {
            h.resize(cutAfterHalfCycles);
            h.push_back(0.02);
        }
        std::vector<float> s;
        adtaudio::renderSamples(h, kInRate, 0.9f, s, 0.0, 0.01);
        toServer_.insert(toServer_.end(), s.begin(), s.end());
    }
    bool sending() const { return !toServer_.empty(); }

    bool opened = false;
    bool gone = false;
    bool stalled = false;   ///< the output stopped calling back, with no word said
    int  heardPackets = 0;

private:
    static constexpr std::size_t kRing = kOutRate;     // one second, as the real output's
    std::deque<float> line_;                           // POM2 -> Apple, not played yet
    std::deque<float> toServer_;                       // Apple -> POM2
    double            budget_ = 0.0;
    uint32_t          noise_ = 99;
    adtaudio::SampleSlicer     slicer_{kOutRate};
    adtaudio::HalfCycleDecoder decoder_;
};

} // namespace

int main()
{
    const fs::path dir = pom2test::tempDir() / "pom2_adt_audio_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const Bytes image = pattern(48 * 512, 21);
    put(dir / "SMALL.PO", image);

    AdtEngine engine;
    AdtEngine::Config cfg;
    cfg.folder = dir.string();
    std::string err;
    CHECK(engine.open(cfg, err));

    auto port = std::make_unique<FakeApple>();
    FakeApple* apple = port.get();
    AdtAudioLink::Config linkConfig;
    linkConfig.volume = 0.6f;
    // What whoever shares the output is told (the window mutes the emulated
    // machine's sound on it): true when POM2 starts to play, false after.
    std::vector<bool> told;
    linkConfig.onPlaying = [&told](bool playing) { told.push_back(playing); };
    AdtAudioLink link(linkConfig, std::move(port));
    std::vector<std::string> said;
    CHECK(link.open(err, [&said](const std::string& line) { said.push_back(line); }));
    CHECK(apple->opened && link.status().open && link.status().inputRate == kInRate &&
          link.status().outputRate == kOutRate && link.status().input == "fake line in");
    CHECK(!said.empty() && said[0].find("fake line in") != std::string::npos);

    const std::atomic<bool> stop{false};
    double clock = 0.0;
    bool sawCarrier = false, sawPlaying = false, sawReceiving = false;
    float topLevel = 0.0f;
    /// Run until `done`, at most `limit` simulated seconds.
    const auto runUntil = [&](const std::function<bool()>& done, double limit) {
        const double step = 0.02;
        for (double t = 0.0; t < limit; t += step) {
            // The line's time is SIMULATED and runs as fast as this loop;
            // the engine's file work (read an image, save one, with its
            // fsync) takes the HOST's time on its worker thread. Simulated
            // time stands still meanwhile, so the same simulated timeline
            // comes out whatever the host's load — a limit of "60 s" was
            // otherwise ~3000 iterations, a few milliseconds of real time.
            for (int i = 0; i < 20000 && engine.working(); ++i)
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            apple->tick(step);
            if (!link.pump(engine, step, stop, err)) return false;
            clock += step;
            const AdtAudioLink::Status s = link.status();
            sawCarrier = sawCarrier || s.carrier;
            sawPlaying = sawPlaying || s.playing;
            sawReceiving = sawReceiving || s.receiving;
            topLevel = std::max(topLevel, s.level);
            if (done()) return true;
        }
        return false;
    };

    // ── The client: one request at a time, the next when the answer is in
    Bytes answer;
    bool haveAnswer = false, answerGood = false;
    apple->onPacket = [&](const adtaudio::Packet& p) {
        answer = p.bytes;
        answerGood = p.checksumOk;
        haveAnswer = true;
    };
    const auto exchange = [&](const Bytes& request, double limit = 60.0, std::size_t cut = 0) {
        haveAnswer = false;
        answer.clear();
        apple->transmit(request, cut);
        return runUntil([&] { return haveAnswer; }, limit) && answerGood;
    };

    // Quiet first: nothing is heard, nothing is played.
    CHECK(!runUntil([] { return false; }, 0.5));
    CHECK(link.status().packetsIn == 0 && !link.status().playing);

    // ── Receive a disk: size, get at 4 blocks a packet (the audio client's
    //    default: audconfig.asm:287 PBAO 3 -> BAOTbl 1,2,3,4,5), ACKs ─────
    CHECK(exchange(request(0xDA, "SMALL.PO")));
    CHECK((answer == Bytes{48, 0, 0}));
    CHECK(exchange(request(0xC7, "SMALL.PO", {4})));
    CHECK((answer == Bytes{0x00}));
    {
        Bytes got;
        uint32_t expect = 0;
        bool naked = false;
        while (expect < 48) {
            if (!exchange(ack(0x06, expect))) { CHECK(false); break; }
            std::size_t at = 0;
            uint32_t block = 0;
            Bytes bytes;
            if (!decodePacket(answer, at, block, bytes) || block != expect) { CHECK(false); break; }
            if (!naked && block == 8) {            // a NAK: the same packet again
                naked = true;
                const Bytes first = answer;
                CHECK(exchange(ack(0x15, 8)) && answer == first);
            }
            got.insert(got.end(), bytes.begin(), bytes.end());
            expect += static_cast<uint32_t>(bytes.size() / 512);
        }
        CHECK(got == image);
        apple->transmit(ack(0x06, 48));            // the last ACK, then the summary:
        apple->transmit(summary(0));               // no answer follows either
        CHECK(runUntil([&] { return engine.status().transfers == 1; }, 5.0));
    }
    CHECK(sawCarrier && sawPlaying && sawReceiving);
    // Told in pairs, never twice the same, and "not playing" last.
    CHECK(told.size() >= 20 && told.size() % 2 == 0 && told.front() && !told.back());
    for (std::size_t i = 1; i < told.size(); ++i) CHECK(told[i] != told[i - 1]);
    // The Apple's signal arrives at a quarter of full scale: the meter says so.
    CHECK(topLevel > 0.15f && topLevel < 0.4f);
    CHECK(link.status().peak >= topLevel);
    CHECK(link.status().checksumErrors == 0);

    // ── Send a disk: put, 4 blocks a transmission; one cut short ends the
    //    copy and says so: on a NAK the cassette client overwrites itself
    //    ([C] adtproaud.raw 2.1.0 $204C) ─────────────────────────────────
    {
        const Bytes cut = pattern(16 * 512, 33);
        CHECK(exchange(request(0xD0, "CUT", {16, 0})));
        CHECK((answer == Bytes{0x00}));
        const uint64_t played = link.status().packetsOut;
        apple->transmit(dataPacket(cut.data(), 2048, 0), 512 + 2 + 16 * 300);
        CHECK(runUntil([&] { return engine.status().notices == 1; }, 60.0));
        CHECK(!runUntil([&] { return link.status().packetsOut != played; }, 3.0));
        CHECK(engine.status().total == 0 && !fs::exists(dir / "CUT.po"));
    }
    {
        const Bytes up = pattern(16 * 512, 33);
        CHECK(exchange(request(0xD0, "UP", {16, 0})));
        CHECK((answer == Bytes{0x00}));
        for (uint32_t b = 0; b < 16; b += 4) {
            const Bytes pkt = dataPacket(up.data() + b * 512, 2048, b);
            CHECK(exchange(pkt));
            CHECK((answer == Bytes{0x06}));
        }
        apple->transmit(summary(0));
        CHECK(runUntil([&] { return engine.status().transfers == 2; }, 5.0));
        CHECK(slurp(dir / "UP.po") == up);
    }
    CHECK(link.status().packetsIn >= 20 && link.status().packetsOut >= 18);

    // ── What the Apple sends while POM2 still plays is not a request ────
    {
        // From a line at rest: the summary above is heard and POM2's last
        // ACK has played out (this section once began while that ACK was
        // still in its turnaround, took THAT for the answer below, and so
        // sent its second request over nothing — a test bug, which passed
        // or failed with the time the save's fsync took).
        const uint64_t heard = link.status().packetsIn;
        CHECK(runUntil([&] { return !apple->sending() && !link.status().playing; }, 10.0));
        CHECK(!runUntil([] { return false; }, 0.5));
        CHECK(link.status().packetsIn >= heard && !link.status().playing);
        haveAnswer = false;
        const uint64_t played = link.status().packetsOut;
        apple->transmit(request(0xDA, "SMALL.PO"));
        const uint64_t base = link.status().packetsIn;
        CHECK(runUntil([&] { return link.status().playing && link.status().packetsOut == played + 1; }, 5.0));
        apple->transmit(request(0xDA, "SMALL.PO"));      // over POM2's answer
        CHECK(runUntil([&] { return haveAnswer; }, 10.0));
        CHECK(!runUntil([] { return false; }, 3.0));
        // The first request counts once (its last edges fell under the
        // answer it had already earned); the second not at all, and it got
        // no answer.
        CHECK(link.status().packetsIn == base + 1);
        CHECK(link.status().packetsOut == played + 1 && !link.status().playing);
    }

    // ── A bootstrap file: one transmission with a long leader ───────────
    {
        const Bytes file = pattern(700, 5);
        haveAnswer = false;
        CHECK(link.sendFile(file, 1500));
        CHECK(!link.sendFile(file, 1500));                // one at a time
        CHECK(runUntil([&] { return haveAnswer; }, 30.0));
        CHECK(answerGood && answer == file);
        // Cancelled: the Apple never gets a whole one.
        haveAnswer = false;
        CHECK(link.sendFile(file, 3000));
        CHECK(runUntil([&] { return link.status().playing && link.status().playSeconds > 1.0; }, 5.0));
        link.cancelSend();
        CHECK(runUntil([&] { return !link.status().playing; }, 5.0));
        CHECK(!haveAnswer);
    }

    // ── Cancel while an ANSWER plays: the answer plays out whole, and the
    //    file queued behind it never plays (bug hunt 2026-12-09: the answer
    //    was cut and the file played in full after it) ────────────────────
    {
        CHECK(runUntil([&] { return !apple->sending() && !link.status().playing; }, 10.0));
        haveAnswer = false;
        const int heardBefore = apple->heardPackets;
        apple->transmit(request(0xDA, "SMALL.PO"));
        CHECK(runUntil([&] { return link.status().playing; }, 5.0));
        CHECK(link.sendFile(pattern(700, 7), 1500));
        link.cancelSend();
        CHECK(runUntil([&] { return haveAnswer; }, 10.0));
        CHECK(answerGood && answer == (Bytes{48, 0, 0}));
        CHECK(!runUntil([] { return false; }, 12.0));       // a file would have played by now
        CHECK(apple->heardPackets == heardBefore + 1);
    }

    // ── Closed while it plays: the other side is told it stopped ────────
    {
        const Bytes file = pattern(700, 6);
        CHECK(link.sendFile(file, 3000));
        CHECK(runUntil([&] { return link.status().playing; }, 5.0));
        CHECK(told.back());
        link.close();
        CHECK(!told.back());
        std::string again;
        CHECK(link.open(again, {}));
    }

    // ── The output stalls while a file plays: the link ends with an error
    //    instead of "playing" for ever (bug hunt 2026-12-22: a driver that
    //    stopped calling back without a "stopped" notice left the cassette
    //    link playing, deaf to the Apple) ────────────────────────────────
    {
        CHECK(link.sendFile(pattern(700, 8), 3000));
        CHECK(runUntil([&] { return link.status().playing; }, 5.0));
        apple->stalled = true;
        bool failed = false;
        std::string why;
        double waited = 0.0;
        for (; waited < 6.0 && !failed; waited += 0.02) {
            apple->tick(0.02);
            failed = !link.pump(engine, 0.02, stop, why);
        }
        CHECK(failed);
        CHECK(why.find("stopped playing") != std::string::npos);
        CHECK(waited >= AdtAudioLink::kOutputStallSeconds - 0.05 &&
              waited <= AdtAudioLink::kOutputStallSeconds + 0.1);
        link.close();                                   // as AdtServer does on an error
        CHECK(!told.back());
        apple->stalled = false;
        std::string again;
        CHECK(link.open(again, {}));
    }

    // ── The sound card goes away: the link says which ───────────────────
    apple->gone = true;
    CHECK(!link.pump(engine, 0.01, stop, err));
    CHECK(err.find("went away") != std::string::npos);
    link.close();
    CHECK(!link.status().open);
    CHECK(!link.sendFile(Bytes{1}, 10));
    engine.close();

    std::error_code ec;
    fs::remove_all(dir, ec);
    if (g_fail) { std::fprintf(stderr, "%d check(s) failed\n", g_fail); return 1; }
    std::printf("adt_audio: OK (%.0f s of simulated line)\n", clock);
    return 0;
}

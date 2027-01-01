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

#include "Mockingboard.h"

#include "AyPsgSynth.h"
#include "ByteIO.h"
#include "CpuClock.h"
#include "HostIoEpoch.h"
#include "HostPacing.h"
#include "M6502.h"

#include "Sc01a.h"
#include "Utf8Path.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <iterator>
#include <type_traits>
#include <vector>

namespace {

// The AYs' CLOCK (pin 20 of an 8913) is the slot's phase 0: the video
// standard's nominal bus clock (1.0227 MHz NTSC, 1 015 625 Hz PAL), equal to
// the CPU clock only while no accelerator runs (`busHz()`, SlotBusClock.h;
// SND-1). The counters step at clock/8 and the output toggles on
// `counter >= TP`, which divides by 2 again: a tone is clock/(16*TP).
// Stepping at clock/16 would play one octave low.
// [B] GI 1982 Data Catalog p. 5-21 — output frequency clock/(16*TP).
// [D] MAME ay8910.cpp:1298 (stream at clock/8), :1077 (+1 a sample) @ mame0289.

using Via   = pom2::Via6522;
using AyChip = pom2::Ay3_8910;
constexpr int     kAyNumRegs    = AyChip::kAyNumRegs;
constexpr uint8_t VIA_ORB       = Via::VIA_ORB;
constexpr uint8_t VIA_DDRB      = Via::VIA_DDRB;

}  // namespace

// Shared with PhasorCard: `Via6522.h`, `Ay3_8910.h` and the synthesis in
// `AyPsgSynth.h` (generators, mixer, box integration, DC blocker). Private to
// this card: the AudioSrc shell, i.e. the stamped event queue and its
// jitter-buffer cursor. PhasorCard has its own copy of that shell.
using Via6522  = pom2::Via6522;
using Ay3_8910 = pom2::Ay3_8910;


// ─── AudioSrc ─────────────────────────────────────────────────────────────
//
// Inner AudioSource, run on the audio thread (AudioDevice's callback). Per
// call, locks the parent mutex to take the stamped AY writes
// and the register banks, renders the speech chip under it, then replays the
// writes into both AYs outside it — AY 1 on the left, AY 2 on the right (the
// mono path folds them).
struct MockingboardCard::AudioSrc : public AudioSource, public RateAware
{
    explicit AudioSrc(MockingboardCard* p) : parent(p) {}

    MockingboardCard* parent;

    std::atomic<uint32_t> sampleRate { kAudioSampleRate };
    // [F] With the /3 per-side chip sum, 0.35 puts a full-scale tone at 0.30
    // of the speaker: POM2's choice. It was meant to match MAME, but MAME
    // 0.288 measures 1.14 and AppleWin ~0.22; the iron fixes no ratio
    // (trimmed LM386 amps). AUDIO-003, `audio_stereo`. Saved user mixer
    // values still override it.
    std::atomic<float>    volume     { 0.35f };      // pre-mix gain
    std::atomic<bool>     muted      { false };
    /// The PACED CPU clock (setCpuClock). With machineCpuClockHz it gives the
    /// speed menu's k; it clocks the replay cursor and the generators only
    /// on a host that never gives the bus clock (busClockHz == 0).
    std::atomic<double>   cpuClockHz { static_cast<double>(POM2_CPU_CLOCK_HZ) };
    /// Unpaced CPU clock. Zero preserves standalone hosts' setCpuClock-only
    /// behaviour; the controller supplies both clocks on every speed change.
    std::atomic<double>   machineCpuClockHz { 0.0 };
    /// Slot phase-0 clock feeding the AYs' pin-20 CLOCK — set by
    /// MockingboardCard::setStandardClock. 0 = never given: the generators
    /// follow `cpuClockHz` (a hand-built card in a test). Kept apart from
    /// `cpuClockHz` because an accelerator raises that one and must not
    /// raise the pitch.
    std::atomic<double>   busClockHz { 0.0 };
    /// The speed menu's factor k, the paced clock over the machine clock,
    /// published in ONE store by setMachineCpuClock (HostPacing.h). Read as
    /// two atomics, the audio thread could mix the new paced clock with the
    /// old machine one and render a whole buffer at k = the accelerator's
    /// factor (4, or 1/4). 1 until a machine clock.
    std::atomic<double>   pacingK { 1.0 };
    double ayClockHz() const
    {
        const double bus = busClockHz.load(std::memory_order_relaxed);
        return bus > 0.0 ? bus : cpuClockHz.load(std::memory_order_relaxed);
    }
    double pacing() const { return pacingK.load(std::memory_order_relaxed); }
    /// The AY clock as the host hears it: k times the bus clock. The replay
    /// cursor AND the generators run on it (HostPacing.h), so under the
    /// speed menu the music speeds up like a tape played fast — tempo and
    /// pitch x k — while an accelerator, which moves neither clock, changes
    /// nothing. At x1 it is `ayClockHz()` exactly (k is exactly 1.0).
    double replayClockHz() const
    {
        return ayClockHz() * pacing();
    }

    /// Smoothed output gain, audio-thread only. Applied per buffer, a mute or
    /// a mixer drag would step the card by up to full scale: a pop. 5 ms is
    /// short enough to feel instant and long enough to be inaudible.
    float gainRamp = 0.0f;
    // The first buffer snaps to the gain in force: power-on is not a
    // transition, so no fade in from silence.
    bool  gainPrimed = false;
    static constexpr float kGainRampSeconds = 0.005f;

    /// Speech mix scratch. A member because the realtime audio thread must
    /// not allocate (underruns, clicks); only that thread touches it.
    std::vector<float> speechScratch;
    /// Generous enough for any device buffer we are handed (miniaudio asks
    /// for 256 frames here; 8192 covers a hostile one without a realloc).
    static constexpr std::size_t kSpeechScratchReserve = 8192;

    /// RateAware override — auto-config when AudioDevice::addSource picks
    /// this AudioSrc up (see MainWindow plugMockingboard).
    void setSampleRate(uint32_t hz) override
    {
        if (hz == 0) hz = kAudioSampleRate;
        // Reserved here so that `render`'s `resize`, on the audio thread,
        // never calls the allocator.
        if (speechScratch.capacity() < kSpeechScratchReserve)
            speechScratch.reserve(kSpeechScratchReserve);
        sampleRate.store(hz, std::memory_order_relaxed);
    }

    using ChipState = pom2::ay::ChipSynthState;

    ChipState chip[2];

    // ── emuCycles replay state (audio thread only) ────────────────────
    // `liveRegs` is this thread's register bank, advanced by replaying
    // the CPU thread's cycle-stamped writes; `audioCursor` is the bus
    // cycle rendered up to so far (SpeakerDevice::audioCpuCursor idiom).
    uint8_t  liveRegs[2][kAyNumRegs] = {};
    bool     regsPrimed = false;
    uint64_t audioCursor = 0;
    /// Sub-cycle remainder of the cursor. cyclesPerSample is ~23.19 at
    /// 44.1 kHz: truncated per sample, the cursor would run 0.8-1.4 % slower
    /// than the producer (the PAL/NTSC gap is 0.7 %). Same idiom as
    /// SpeakerDevice::subSampleAccum.
    double   cursorFrac = 0.0;
    /// Cycle-stamped register writes not yet rendered. PERSISTENT across
    /// callbacks — see the jitter-buffer note in `render`.
    /// Twice the producer's bound: the splice can bring in a full producer
    /// queue on top of a backlog that the post-loop trim has not cut yet.
    /// Allocated once — see AyEventRing.h.
    pom2::AyEventRing<MockingboardCard::AyRegEvent> pending{
        2 * MockingboardCard::kMaxAyEvents};
    /// Last `MockingboardCard::ayQueueGen_` this thread acted on. A
    /// change means the stamps in `pending` describe a timeline the
    /// machine has left (rewind, snapshot load, reset, queue overflow),
    /// so the backlog is dropped rather than replayed.
    uint32_t lastSeenQueueGen = 0;

    /// Fold one replayed event into this thread's register bank. The one
    /// path for all three consumers of the queue: the pre-roll catch-up, the
    /// per-sample render loop and the overflow drop.
    void applyEvent(const MockingboardCard::AyRegEvent& e)
    {
        if (e.chip >= 2) return;
        if (e.reg == MockingboardCard::kRegAyReset) {
            // AY /RESET (PB2 low): every register to 0, the silent port
            // latches R14/R15 included, as `Ay3_8910::reset` (its grades),
            // then re-seed the generators as MAME's `ay8910_reset_ym` does.
            std::memset(liveRegs[e.chip], 0, kAyNumRegs);
            chip[e.chip].resetGenerators();
            return;
        }
        if (e.reg < kAyNumRegs) {
            liveRegs[e.chip][e.reg] = e.val;
            // R13 store restarts the envelope even when the shape byte is
            // unchanged (real AY set_shape semantics).
            if (e.reg == 13) chip[e.chip].envRetrigger = true;
        }
    }

    // ── DC blocker, one per side ──────────────────────────────────────
    // The AY channel model is UNIPOLAR (`kVolumeTable[level]` or nothing), so
    // every note-on and every volume write steps the DC level: a click, and
    // headroom lost to an offset. A channel with tone and noise masked off in
    // R7 (volume-register PWM / digis, 54 % of Digidream 2's register
    // traffic) is pure DC. Real hardware AC-couples through the card's output
    // capacitor. Implementation and the MAME citation: AyPsgSynth.h.
    pom2::ay::DcBlocker dcL;
    pom2::ay::DcBlocker dcR;

    // ── Stereo ────────────────────────────────────────────────────────
    // [D] MAME wires the card to one 2-channel speaker with AY1 on channel 0
    // and AY2 on channel 1 (`a2mockingboard.cpp:159-165 @ mame0289`), and routes the
    // speech chip to BOTH channels at unity (`:186-189 @ mame0289`) — so speech sits
    // centred while the two PSGs are hard-panned. [D] AppleWin splits it the
    // same way, and says so in terms of the slot window rather than the
    // chips: `MockingboardCardManager.cpp:431-450` @ d3c98bae (388-407 @ 6c579da5), "L = Address.b7=0,
    // R = Address.b7=1" — i.e. VIA1's AY ($Cn00) left, VIA2's ($Cn80)
    // right, which is the pairing POM2 indexes as ay_[0] / ay_[1].
    //
    // `render` is the single implementation. With `right == nullptr` it
    // writes the mono fold-down 0.5*(L+R).
    void fillAudioBuffer(float* output, int frameCount) override
    {
        render(output, nullptr, frameCount);
    }

    bool fillAudioBufferStereo(float* left, float* right,
                               int frameCount) override
    {
        render(left, right, frameCount);
        return true;
    }

    void render(float* left, float* right, int frameCount)
    {
        if (frameCount <= 0) return;
        // Silence both planes — `right` is null on the mono path.
        const auto silence = [&]() {
            std::fill_n(left, frameCount, 0.0f);
            if (right) std::fill_n(right, frameCount, 0.0f);
        };
        const uint32_t sr = sampleRate.load(std::memory_order_relaxed);
        if (sr == 0) { silence(); return; }
        const bool  isMuted = muted.load(std::memory_order_relaxed);
        const float vol     = volume.load(std::memory_order_relaxed);

        // Snapshot both chips' register banks under the parent mutex. Keep it
        // brief (32 bytes): the CPU thread takes this mutex on every VIA write.
        // The two counters copied with them are telemetry: a PB2=0 reset and
        // an R13 store reach this thread as stamped events (applyEvent).
        uint8_t  regSnap[2][kAyNumRegs];
        uint32_t resetCountSnap[2];
        uint32_t envWriteCountSnap[2];
        uint64_t latestEventCycle = 0;
        uint64_t cpuNowSnap       = 0;
        // Set when the CPU side signalled a timeline break (rewind,
        // snapshot load, reset, queue overflow) since the last callback.
        bool     timelineBroke    = false;
        // …and did the CHIPS go with it? invalidateAyTimeline(bool).
        bool     breakResetsGens  = true;
        bool     breakResetsCursor = true;
        // NOTE: `pending` is NOT cleared unless the timeline broke — it is
        // a jitter buffer that carries un-rendered writes over to the next
        // callback.
        {
            std::lock_guard<std::mutex> lk(parent->mtx);
            if (parent->ayQueueGen_ == lastSeenQueueGen)
                for (int i = 0; i < 2; ++i)
                    parent->inspector_[i].publish(audioCursor, liveRegs[i], chip[i]);
            std::memcpy(regSnap[0], parent->ay_[0]->regs, kAyNumRegs);
            std::memcpy(regSnap[1], parent->ay_[1]->regs, kAyNumRegs);
            resetCountSnap[0] = parent->ayResetCount_[0];
            resetCountSnap[1] = parent->ayResetCount_[1];
            envWriteCountSnap[0] = parent->ayEnvWriteCount_[0];
            envWriteCountSnap[1] = parent->ayEnvWriteCount_[1];
            // Pacing needs the VIAs' synced "now", not the last write; see
            // the guard below.
            cpuNowSnap = parent->busNow_;   // bus time, as the stamps
            // Timeline break check FIRST: `parent->ayEvents_` was emptied
            // at the moment of the break, so everything still in it now
            // belongs to the new timeline and must survive the purge.
            if (parent->ayQueueGen_ != lastSeenQueueGen) {
                lastSeenQueueGen = parent->ayQueueGen_;
                pending.clear();
                timelineBroke = true;
                breakResetsGens = parent->ayBreakResetsGens_;
                breakResetsCursor = parent->ayBreakResetsCursor_;
                parent->ayBreakResetsCursor_ = false;
            }
            // APPEND to whatever the last callback could not render yet.
            pending.appendAndClear(parent->ayEvents_);
            latestEventCycle = parent->latestAyEventCycle_.load(
                std::memory_order_relaxed);
        }

        // ── emuCycles replay of AY register writes ────────────────────
        // `liveRegs` is the audio thread's OWN register bank: it starts
        // from the CPU-side snapshot on the first buffer, then advances
        // ONLY by replaying stamped events at their exact sample offset. A
        // once-per-buffer snapshot would collapse every write of a ~10 ms
        // window to its last value (arpeggio notes merged or dropped).
        if (!regsPrimed || timelineBroke) {
            // Resync the AY bank after a break. Rewind and power cycle
            // also re-anchor the cursor; a Sound II warm reset keeps it
            // continuous because the speech chip never saw RESET.
            std::memcpy(liveRegs, regSnap, sizeof(liveRegs));
            regsPrimed = true;
            if (timelineBroke) {
                // Re-seed only when the CHIPS went with the timeline (a card
                // reset, a queue overflow). After a rewind the generators
                // carry on: re-seeding would re-attack every envelope and
                // re-phase every tone, once per seek of a scrub. See
                // Mockingboard.h (invalidateAyTimeline).
                for (int ci = 0; ci < 2; ++ci) {
                    if (breakResetsGens) chip[ci].resetGenerators();
                    else pom2::ay::settleRestoredEnvelope(chip[ci], liveRegs[ci], parent->ayVoicing(ci));
                }
                if (breakResetsCursor) {
                    audioCursor = 0;
                    cursorFrac  = 0.0;
                }
            }
        }
        // LIVE clock, not the NTSC constant: PAL runs at 1 015 625 Hz, and a
        // cursor 0.7 % faster than the producer outruns every queued event,
        // which then all land on the first sample of the buffer.
        // The stamps are slot-bus ticks (busNow_), so the cursor runs at the
        // bus clock, scaled by the speed menu's pacing. A hardware accelerator
        // leaves it alone; x2/x4 produce that many bus ticks per host second.
        const double replayHz = replayClockHz();
        const double cyclesPerSample = replayHz / static_cast<double>(sr);
        // ── Cursor pacing: a JITTER BUFFER, not a chase ───────────────
        // The producer and the consumer move the same number of cycles
        // per second by construction (17030 cycles x 60.05 Hz = 44100
        // samples x 23.19 cycles), but NOT at the same granularity: the
        // CPU worker publishes one video frame's worth of writes in a
        // single burst every ~16.7 ms, while one audio callback only ever
        // covers `cyclesPerSample * frameCount` (256 frames = 5937 cycles
        // at 44.1 kHz).
        // A burst therefore lands ~3 callbacks' worth of future writes in
        // the queue at once. So the cursor runs deliberately BEHIND the
        // producer and un-rendered events stay queued. Never park it on
        // `pending.back().cycle` (zero lag): ~90 % of writes (measured at 1
        // per 1000 cycles) then collapse onto the buffer edge, where only the
        // last value of each register survives: volume PWM and digis are lost.
        // The cursor also over-runs the next burst and trips the re-anchor
        // roughly every third buffer.
        //
        // SIZING THE LAG: between bursts the lag falls by one full burst,
        // then jumps back when the next one lands. A target of ONE burst
        // would oscillate between one burst and ZERO, on the re-anchor
        // threshold, where any scheduling jitter trips a resync every frame.
        // TWO keep it in [1, 2] bursts.
        //
        // `burst` is one PAL video frame, the slower of the two refresh
        // rates. Cost: ~40 ms of added latency on this card, inaudible for
        // music/SFX and far cheaper than a resync.
        const uint64_t burst = static_cast<uint64_t>(
            replayHz / 50.0);
        // Plus this callback's own span: the whole buffer is rendered at
        // once, so the backlog must cover it or its tail renders ahead of
        // the producer. Negligible at a desktop's 256 frames; ~43 ms with
        // the browser's 2048-frame ScriptProcessor (AudioDevice.cpp).
        const uint64_t span = static_cast<uint64_t>(
            cyclesPerSample * static_cast<double>(frameCount));
        const uint64_t targetLag = 2 * burst + span;
        // Pace against NOW (`busNow_`, which advances every emulated
        // instruction), never against the last WRITE. A music driver writes
        // the AY in one clump per frame: on Digidream 1 the card is
        // write-silent for 88 % of a frame, worst gap 17.6 ms. Measured from
        // the last write, that silence reads as the cursor catching up (margin
        // left: 1.06 ms on DD1, 9.6 ms on DD2, whose writes are 40x denser).
        // Each false trip is a dropout: the cursor jumps back ~30 ms and the
        // bank freezes for 7-8 callbacks (40-46 ms, two frames).
        // Measured 4-71 times per 25 s with a host 0.5 % slow or one dropped frame per 200 ms. A synthetic harness with
        // an unbroken write stream never shows it.
        //
        // `producerNow > targetLag`: otherwise `desired` would be cycle 0
        // during the first ~40 ms of a session.
        const uint64_t producerNow =
            (cpuNowSnap > latestEventCycle) ? cpuNowSnap : latestEventCycle;
        if (producerNow > targetLag) {
            const uint64_t desired = producerNow - targetLag;
            // Re-anchor only on gross error: starved (pause+resume, disk
            // turbo, first buffer) or genuinely run up onto the producer.
            // Steady state never trips either bound, so the cursor just
            // free-runs at cyclesPerSample and the timeline is continuous.
            const bool starved =
                producerNow > audioCursor &&
                (producerNow - audioCursor) > targetLag + 3 * burst;
            const bool caughtUp =
                audioCursor + span + burst / 2 > producerNow;
            if (starved || caughtUp) {
                audioCursor = desired;
                cursorFrac  = 0.0;
            }
        }
        // Anything at or behind the cursor (events the re-anchor above just
        // skipped over) is folded into `liveRegs` as silent state catch-up, so
        // the render loop's queue front is always in the future. Do not add a
        // guard that pulls the cursor BACK to `pending.front()`: it fights
        // the re-anchor every callback (audible tempo instability).
        //
        // A rewind is not covered here: the damage is in the QUEUE, whose
        // events are stamped in the pre-rewind future and block the
        // front-ordered render loop. `ayQueueGen_` / `timelineBroke` do that.
        while (!pending.empty() && pending.front().cycle <= audioCursor) {
            applyEvent(pending.front());
            pending.pop_front();
        }
        size_t nextEvent = 0;
        for (int ci = 0; ci < 2; ++ci) {
            // NEITHER counter may drive this thread: both count at CPU-NOW,
            // ~40 ms ahead of the cursor, so a retrigger would come early
            // (Digidream 1: 202 spurious ones in 25 s, its 103 R13 stores x 2
            // chips, 13.8 % of the render's RMS) and a /RESET would be
            // overwritten by the pre-reset writes still queued (the last note
            // held for ever). Both effects arrive as stamped events instead
            // (`kRegAyReset`, reg 13 in `applyEvent`), queued for every write, same value included.
            chip[ci].lastSeenResetCount    = resetCountSnap[ci];
            chip[ci].lastSeenEnvWriteCount = envWriteCountSnap[ci];
        }

        // Base clock/8 ticks covered by one output sample. Tone, noise and
        // envelope all run off this single base tick ([D] MAME allocates ONE
        // stream at `master_clock / 8`, `ay8910.cpp:1298 @ mame0289`), so one figure
        // serves all three.
        //
        // From the LIVE phase-0 clock: the NTSC constant would put PAL music
        // 0.699 % (12.05 cents) sharp, and `cpuClockHz` every note as sharp as
        // the accelerator is fast (TransWarp 3.3x, the //c+ 4x). The speed
        // menu's k scales the whole universe, so the generators run on the
        // SAME paced clock as the replay cursor: x2 is an octave up as well as
        // twice the tempo (owner's ruling 2026-11-30, HostPacing.h).
        // At x4 a sample spans ~11.6 base ticks; the box integration below
        // band-limits it exactly as it does the ~2.9 of x1.
        const float ticksPerSample = static_cast<float>(
            replayHz / 8.0 / static_cast<double>(sr));
        const float invTicksPerSample =
            (ticksPerSample > 0.0f) ? (1.0f / ticksPerSample) : 0.0f;
        // AY-3-8910 or -8913 counters (AUDIO-014), read once a buffer.
        const pom2::ay::Voicing voicing[2] = { parent->ayVoicing(0),
                                               parent->ayVoicing(1) };

        dcL.setRate(sr);
        dcR.setRate(sr);

        const float gainTarget = isMuted ? 0.0f : vol;
        if (!gainPrimed) { gainRamp = gainTarget; gainPrimed = true; }
        // Mute changes output gain only. Keep the PSG generators, speech
        // cursor and stamped queues advancing even after the fade reaches
        // zero, so unmute resumes the same instant as an audible card.
        const float gainStep =
            1.0f / (kGainRampSeconds * static_cast<float>(sr));

        // ── Speech: Sound II's SSI263, Sound/Speech I's SC-01A ─────────
        // Under the parent mutex: rendering advances the chip's playback
        // cursor, which the CPU thread also touches on DURPHON writes. Mixed
        // in below at unity (pre-volume) gain, matching the EchoPlus loudness;
        // the chip applies its own amplitude register.
        const float* speechBuf = nullptr;
        if (parent->ssi_ || parent->sc_) {
            if (speechScratch.size() < static_cast<size_t>(frameCount))
                speechScratch.resize(static_cast<size_t>(frameCount));
            std::fill_n(speechScratch.begin(), frameCount, 0.0f);
            std::lock_guard<std::mutex> lk(parent->mtx);
            // On the SAME cursor the PSG replay uses: `audioCursor` is the
            // CPU cycle this buffer's first sample covers, so a DURPHON
            // write lands on its own sample instead of at a buffer edge.
            // The Sound/Speech I's SC-01A keeps its own sample ring, filled
            // by advanceVias and drained here on the chip's clock, k included.
            const double scPerTick = pom2::Sc01a::kClockHz / ayClockHz();
            if (parent->sc_) parent->sc_->mix(speechScratch.data(), frameCount, cyclesPerSample * scPerTick,
                                              static_cast<double>(3 * burst) * scPerTick);
            else parent->ssi_->fillAudioTimed(
                speechScratch.data(), frameCount, sr,
                static_cast<double>(audioCursor) + cursorFrac,
                cyclesPerSample, pacing());
            speechBuf = speechScratch.data();
        }

        for (int i = 0; i < frameCount; ++i) {
            // This sample spans the CPU cycles (sampleStart, audioCursor].
            // Every register write stamped inside it is applied AT ITS OWN
            // position in the sample, not before the whole of it — see the
            // segment loop below.
            const double sampleStart =
                static_cast<double>(audioCursor) + cursorFrac;
            cursorFrac += cyclesPerSample;
            const uint64_t whole = static_cast<uint64_t>(cursorFrac);
            audioCursor += whole;
            cursorFrac  -= static_cast<double>(whole);
            const std::size_t evFirst = nextEvent;
            while (nextEvent < pending.size() &&
                   pending[nextEvent].cycle <= audioCursor) ++nextEvent;
            const std::size_t evLast = nextEvent;
            // Per chip, NOT summed: chip 0 is the left channel and chip 1
            // the right one ([D] MAME `a2mockingboard.cpp:161-165 @ mame0289`).
            float chipOut[2] = { 0.0f, 0.0f };
            for (int ci = parent->firstAy(); ci < 2; ++ci) {
                ChipState& cs = chip[ci];
                const uint8_t* r = liveRegs[ci];

                // ── Box-integrate the mixer across this output sample ──
                // [D] MAME renders the PSG on the chip's own clock/8 grid
                // (`ay8910.cpp:1298 @ mame0289`) and hands the result to a decimating
                // resampler (`src/emu/resampler.cpp`). POM2 renders straight
                // to the device rate, so it decimates here: a one-sample box
                // over the ~2.9 base ticks a sample spans. That band-limits
                // the square waves (point sampling folds back -11 dB of
                // inharmonic energy on a mid-register note and skips envelope
                // steps at periods below 2) and weights the partial end ticks by their duration.
                // The sample is also SPLIT at each register write, so
                // CPU-driven edges (volume-PWM digidrums, Digidream 2's
                // channel-A "SID voice") keep their sub-sample position
                // (unsplit, they land 0 to one sample early, never late).
                float  acc      = 0.0f;
                double segStart = 0.0;   // fraction of the sample done
                for (std::size_t k = evFirst; k < evLast; ++k) {
                    const auto& e = pending[k];
                    if (e.chip != ci) continue;
                    double pos = (static_cast<double>(e.cycle) - sampleStart)
                                 / cyclesPerSample;
                    if (pos < segStart) pos = segStart;
                    if (pos > 1.0)      pos = 1.0;
                    acc += pom2::ay::integrateChipTicks(
                        cs, r, static_cast<float>(ticksPerSample
                                                  * (pos - segStart)),
                        voicing[ci]);
                    applyEvent(e);
                    segStart = pos;
                }
                acc += pom2::ay::integrateChipTicks(
                    cs, r, static_cast<float>(ticksPerSample
                                              * (1.0 - segStart)),
                    voicing[ci]);
                chipOut[ci] = acc * invTicksPerSample;
            }
            // ── Level + DC blocking ───────────────────────────────────
            // ONE AY x 3 channels x peak 1.0 = 3.0 per side, so `/3` is the
            // headroom-safe normalisation. Keep the mix strictly LINEAR: a
            // `tanh` soft knee audibly intermodulates software that drives
            // both AYs (Digidream 1, whose 6-channel sum at `/3` routinely
            // exceeds unity). Loudness is the user's knob.
            const float dcOutL = dcL.process(chipOut[0] * (1.0f / 3.0f));
            const float dcOutR = dcR.process(chipOut[1] * (1.0f / 3.0f));
            if (gainRamp < gainTarget)
                gainRamp = std::min(gainTarget, gainRamp + gainStep);
            else if (gainRamp > gainTarget)
                gainRamp = std::max(gainTarget, gainRamp - gainStep);
            const float g = gainRamp;
            // Speech is CENTRED — [D] MAME routes the card's speech chip to
            // both channels at unity (`a2mockingboard.cpp:186-189 @ mame0289`), and
            // there is one SSI263 on a Sound II, not one per side.
            const float ssi = speechBuf ? speechBuf[i] : 0.0f;
            if (right) {
                left[i]  = (dcOutL + ssi) * g;
                right[i] = (dcOutR + ssi) * g;
            } else {
                left[i] = (0.5f * (dcOutL + dcOutR) + ssi) * g;
            }
        }

        // Drop only what was rendered: the rest is stamped past this buffer's
        // cycle span and belongs to a LATER one (jitter-buffer note above).
        pending.eraseFront(nextEvent);
        // Bound the queue: if the audio thread stops consuming (device
        // closed, buffer starvation) the CPU side would otherwise grow it
        // without limit. kMaxAyEvents is the same bound the producer uses.
        if (pending.size() > kMaxAyEvents) {
            const size_t drop = pending.size() - kMaxAyEvents;
            for (size_t k = 0; k < drop; ++k) applyEvent(pending[k]);
            pending.eraseFront(drop);
        }
    }
};

// ─── MockingboardCard ─────────────────────────────────────────────────────

MockingboardCard::MockingboardCard(int slotNum, Variant variant)
    : slot_(slotNum), variant_(variant)
{
    via_[0] = std::make_unique<Via6522>();
    via_[1] = std::make_unique<Via6522>();
    // The MEGA Audio's FPGA 6522s: configuration of the two instances, the
    // timer code itself does not look at the variant (Via6522::Quirks).
    if (variant_ == Variant::MegaAudio)
        for (auto& via : via_) via->setMegaAudio(true);
    ay_[0]  = std::make_unique<Ay3_8910>();
    ay_[1]  = std::make_unique<Ay3_8910>();
    if (variant_ == Variant::SoundI) {
        sc_ = std::make_unique<pom2::Sc01a>();
        ay_[1]->chip = Ay3_8910::Chip::Ay8910;   // the card's one AY (firstAy)
    }
    if (variant_ == Variant::SoundII) {
        ssi_ = std::make_unique<pom2::Ssi263>();
    }
    audio_  = std::make_unique<AudioSrc>(this);
    onPowerCycle();
}

MockingboardCard::~MockingboardCard() = default;

void MockingboardCard::setAyChip(pom2::Ay3_8910::Chip chip)
{
    std::lock_guard<std::mutex> lk(mtx);
    for (auto& ay : ay_) if (ay) ay->chip = chip;
}

void MockingboardCard::setMockingboard4c(bool on)
{
    std::lock_guard<std::mutex> lk(mtx);
    // The 4c carries no speech chip, and a MEGA Audio is a slot card.
    if (sc_) return;
    if (ssi_ || variant_ == Variant::MegaAudio) on = false;
    mb4c_ = on;
    // [A] tomcw, mb-audit issue #22 (2026-07-26): two Microchip AY38912A/P
    // pulled from a Mockingboard 4c. Slot cards carry 8913s.
    const auto part = on ? Ay3_8910::Chip::Ay8912 : Ay3_8910::Chip::Ay8913;
    for (auto& ay : ay_) if (ay) ay->chip = part;
}

void MockingboardCard::setAyVoicing(int chip, pom2::ay::Voicing voicing)
{
    if (chip == 0 || chip == 1)
        ayVoicing_[chip].store(static_cast<int8_t>(voicing), std::memory_order_relaxed);
}

pom2::ay::Voicing MockingboardCard::ayVoicing(int chip) const
{
    const int8_t own = (chip == 0 || chip == 1)
        ? ayVoicing_[chip].load(std::memory_order_relaxed) : int8_t{-1};
    return own < 0 ? pom2::ay::voicing() : static_cast<pom2::ay::Voicing>(own);
}

void MockingboardCard::onUnplug()
{
    // SlotBus::detachFromBus() auto-releases any pending IRQ line bit
    // before letting us go, so no explicit assertIrq(false) here.
}

// ─── Rewind / snapshot ──────────────────────────────────────────────────────
// VIA + AY registers and timers, plus the Sound II's SSI263 with its phoneme
// playback cursor; its A/!R→VIA2.CA1 IRQ latch comes back through that VIA's
// ifr. Self-describing (magic + version + present mask), so a foreign card on
// this slot ignores the blob.
void MockingboardCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    using namespace pom2::byteio;
    std::lock_guard<std::mutex> lk(mtx);
    // v2 adds VIA portAIn; v3 adds SSI263 latched mode/IRQ state.
    putU8(out, 'M'); putU8(out, 'B'); putU8(out, 'S'); putU8(out, ssi_ ? 3 : 2);
    putU8(out, static_cast<uint8_t>(variant_));
    uint8_t present = 0;
    if (via_[0]) present |= 0x01;
    if (via_[1]) present |= 0x02;
    if (ay_[0])  present |= 0x04;
    if (ay_[1])  present |= 0x08;
    if (ssi_)    present |= 0x10;
    putU8(out, present);
    if (via_[0]) via_[0]->appendSnapshot(out);
    if (via_[1]) via_[1]->appendSnapshot(out);
    if (ay_[0])  ay_[0]->appendSnapshot(out);
    if (ay_[1])  ay_[1]->appendSnapshot(out);
    if (ssi_)    ssi_->appendSnapshot(out);
    if (sc_) {
        pom2::byteio::putU8(out, sc_->input);
        pom2::byteio::putU8(out, sc_->advancingCommit());
        pom2::byteio::putU32(out, sc_->remaining);
        if (sc_->busPhase()) pom2::byteio::putU32(out, sc_->busPhase());
    }
}

// A replay's check (SlotPeripheral::appendReplayWitness): what a program can
// read back from the card later — both 6522s whole (ports, timers, IFR/IER:
// advanceCycles brings them to the instruction boundary, where a frame is
// captured and a replay checked, and the blob restores them), the AYs'
// registers and bus latch, the SSI263's registers and phoneme timer. Left
// out: the 6522s' PB7 and port-A latch (`t1Pb7`, `latchA`), which the blob
// does not carry, so a restore keeps the live values and a replay could not
// arrive on them (Via6522.h); the AYs' strobe counters (diagnostics); the
// SSI263's playback cursor and everything of the AY synthesis and queues
// (the audio thread's, host samples).
void MockingboardCard::appendReplayWitness(std::vector<uint8_t>& out) const
{
    std::lock_guard<std::mutex> lk(mtx);
    for (const auto& via : via_) if (via) via->appendSnapshot(out);
    for (const auto& ay : ay_)   if (ay)  ay->appendWitness(out);
    if (ssi_) ssi_->appendWitness(out);
    if (sc_) {
        pom2::byteio::putU8(out, sc_->input);
        pom2::byteio::putU8(out, sc_->advancingCommit());
        pom2::byteio::putU32(out, sc_->remaining);
        pom2::byteio::putU32(out, sc_->busPhase());
    }
}

void MockingboardCard::appendReplayPacing(std::vector<uint8_t>& out) const
{
    std::lock_guard<std::mutex> lk(mtx);
    if (!ssi_ || ssi_->anchorsUniform()) return;
    uint64_t w[pom2::Ssi263::kAnchorWords];
    ssi_->getAnchors(w);
    pom2::putReplayPacing(out, "MBA", {w[0], w[1], w[2], w[3], w[4]});
}

void MockingboardCard::loadReplayPacing(const uint8_t* data, std::size_t len)
{
    uint64_t w[pom2::Ssi263::kAnchorWords];
    if (!pom2::getReplayPacing(data, len, "MBA", w, pom2::Ssi263::kAnchorWords)) return;
    std::lock_guard<std::mutex> lk(mtx);
    if (ssi_) ssi_->setAnchors(w);
}

void MockingboardCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    std::lock_guard<std::mutex> lk(mtx);
    pom2::byteio::Reader r(data, len);
    if (!r.has(6)) return;
    if (r.u8() != 'M' || r.u8() != 'B' || r.u8() != 'S') return;
    // v1 blobs carry 24-byte VIA sections, v2 carry 25 (portAIn, the AY
    // read-bus latch). A layout change must bump this byte, or every later
    // field of an old snapshot shifts.
    const uint8_t blobVer = r.u8();
    if (blobVer != 1 && blobVer != 2 && blobVer != 3) return;
    const std::size_t viaBytes = (blobVer >= 2)
        ? pom2::Via6522::kSnapshotBytes : pom2::Via6522::kSnapshotBytesV1;
    const std::size_t ssiBytes = blobVer >= 3
        ? pom2::Ssi263::kSnapshotBytes : pom2::Ssi263::kSnapshotBytesV1;
    (void)r.u8();                       // variant — informational
    const uint8_t present = r.u8();
    const std::size_t required = 6 +
        ((present & 0x01) ? viaBytes : 0) +
        ((present & 0x02) ? viaBytes : 0) +
        ((present & 0x04) ? pom2::Ay3_8910::kSnapshotBytes : 0) +
        ((present & 0x08) ? pom2::Ay3_8910::kSnapshotBytes : 0) +
        ((present & 0x10) ? ssiBytes : 0);
    // Sound/Speech I: six bytes, then four of clock remainder when it is not 0.
    if (sc_ && ((len != required + 6 && len < required + 10) || data[4] != 3)) return;
    if (len < required) return;          // validate before mutating any chip
    {
        // The timers too (Via6522::snapshotCountersInRange): the sections
        // follow the 6-byte header, VIA 0 then VIA 1.
        std::size_t at = 6;
        for (int chip = 0; chip < 2; ++chip) {
            if (!(present & (1u << chip))) continue;
            const int extra = via_[chip] ? via_[chip]->quirks.t1ExtraCycles : 0;
            if (!pom2::Via6522::snapshotCountersInRange(data + at, extra)) return;
            at += viaBytes;
        }
    }
    auto loadVia = [&](std::unique_ptr<pom2::Via6522>& v) -> bool {
        if (v) v->loadSnapshot(r.p + r.pos, viaBytes);
        r.pos += viaBytes;
        return true;
    };
    auto loadAy = [&](std::unique_ptr<pom2::Ay3_8910>& a) -> bool {
        if (a) a->loadSnapshot(r.p + r.pos);
        r.pos += pom2::Ay3_8910::kSnapshotBytes;
        return true;
    };
    auto loadSsi = [&]() -> bool {
        if (ssi_) ssi_->loadSnapshot(r.p + r.pos, ssiBytes);
        r.pos += ssiBytes;
        return true;
    };
    // A restore usually lands in the PAST of whatever is queued, so both
    // queues go: otherwise `pending`'s front blocks the render loop and the
    // card is SILENT for the whole rewind depth. The chips did not go with
    // it, so their generators carry on (Mockingboard.h, invalidateAyTimeline).
    invalidateAyTimeline(/*resetChips=*/false);
    ayResetHeld_[0] = ayResetHeld_[1] = false;
    if ((present & 0x01) && !loadVia(via_[0])) return;
    if ((present & 0x02) && !loadVia(via_[1])) return;
    if ((present & 0x04) && !loadAy(ay_[0]))   return;
    if ((present & 0x08) && !loadAy(ay_[1]))   return;
    if ((present & 0x10) && !loadSsi())        return;
    if (sc_) {
        const auto input = r.u8();
        const bool waiting = r.u8() != 0;
        const int remaining = int(std::min(r.u32(), 293186u));
        sc_->restore(input, remaining, waiting, r.has(4) ? r.u32() : 0);
        sc_->inflection(via_[0]->readPortB());
    }

    // `lastSyncCycle_` is an absolute stamp, deliberately not in the blob.
    // `syncToCpuCycleAt` survives a BACKWARDS jump, but after a snapshot taken
    // LATER than the live machine the next lazy sync would hand both 6522s the
    // whole gap: a burst of phantom T1 underflows. Re-anchor at the TRUE now:
    // between instructions getCycleCountNow() still counts the last one (same
    // correction in resetCard, advanceCycles, PorteParoleCard's boundaryCycle).
    lastSyncCycle_ = cpu_ ? cpu_->getCycleCountNow() -
        static_cast<uint64_t>(std::max(0, cpu_->getCurrentInstructionCycles())) : 0;
    busNow_ = lastSyncCycle_;
    ayCaptureResync(/*timeJump=*/true);    // the restored registers, as writes
    // The restored IFR/IER need not match the IRQ line the card is driving;
    // nothing else re-evaluates it until the next VIA access.
    updateIrq();
}

namespace {
template<class F> void visitSynthState(pom2::ay::ChipSynthState& s, F field)
{
    field(s.tickPhase);
    for (auto& value : s.toneCounter) field(value);
    for (auto& value : s.toneOut) field(value);
    field(s.noiseCounter); field(s.noiseLfsr);
    field(s.noiseOut); field(s.noisePrescale);
    s.visitEnvelopeTiming(field); field(s.envStep); field(s.envAttack);
    field(s.envHold); field(s.envAlternate); field(s.envHolding);
    field(s.lastShape); field(s.envRetrigger);
    field(s.lastSeenResetCount); field(s.lastSeenEnvWriteCount);
}
}

void MockingboardCard::appendSdkAudio(std::vector<uint8_t>& out) const
{
    using namespace pom2::byteio;
    std::lock_guard<std::mutex> lock(mtx);
    const auto putFloat = [&](float value) {
        uint32_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        putU32(out, bits);
    };
    putU64(out, lastSyncCycle_); putU64(out, busNow_);
    putU64(out, latestAyEventCycle_.load());
    putU64(out, audio_->audioCursor);
    uint64_t fracBits;
    std::memcpy(&fracBits, &audio_->cursorFrac, sizeof(fracBits));
    putU64(out, fracBits);
    putU32(out, ayQueueGen_); putU32(out, audio_->lastSeenQueueGen);
    putU8(out, (ayBreakResetsGens_ ? 1 : 0) | (ayBreakResetsCursor_ ? 2 : 0) |
               (audio_->regsPrimed ? 4 : 0) | (audio_->gainPrimed ? 8 : 0));
    putFloat(audio_->gainRamp);
    for (int chip = 0; chip < 2; ++chip) {
        putU32(out, ayResetCount_[chip]); putU32(out, ayEnvWriteCount_[chip]);
        putU8(out, ayResetHeld_[chip]); putU8(out, via_[chip]->t1Pb7); putU8(out, via_[chip]->latchA);
        out.insert(out.end(), std::begin(audio_->liveRegs[chip]), std::end(audio_->liveRegs[chip]));
        auto synth = audio_->chip[chip];
        visitSynthState(synth, [&](auto& field) {
            if constexpr (std::is_same_v<std::decay_t<decltype(field)>, float>) putFloat(field);
            else putU32(out, static_cast<uint32_t>(field));
        });
    }
    for (const auto& history : {audio_->dcL.history(), audio_->dcR.history()})
        for (float value : {history.x1, history.x2, history.y1, history.y2}) putFloat(value);
    const auto putEvents = [&](const auto& queue) {
        putU32(out, static_cast<uint32_t>(queue.size()));
        for (size_t i = 0; i < queue.size(); ++i) {
            const auto& event = queue[i];
            putU64(out, event.cycle); putU8(out, event.chip);
            putU8(out, event.reg); putU8(out, event.val);
        }
    };
    putEvents(ayEvents_);
    putEvents(audio_->pending);
}

bool MockingboardCard::loadSdkAudio(const uint8_t* data, std::size_t size, bool apply)
{
    pom2::byteio::Reader r(data, size);
    if (!data || !r.has(53 + 2 * (11 + kAyNumRegs + 84) + 32)) return false;
    constexpr uint64_t maxClock = uint64_t{1} << 61;
    const auto sync = r.u64(), bus = r.u64(), latest = r.u64(), cursor = r.u64();
    const auto fracBits = r.u64();
    double fraction;
    std::memcpy(&fraction, &fracBits, sizeof(fraction));
    const auto generation = r.u32(), seenGeneration = r.u32();
    const auto flags = r.u8();
    const auto readFloat = [&] {
        const auto bits = r.u32();
        float value;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    };
    const auto gain = readFloat();
    if (sync >= maxClock || bus >= maxClock || latest >= maxClock || cursor >= maxClock ||
        !(fraction >= 0 && fraction < 1) || flags > 15 || !(gain >= 0 && gain <= 2)) return false;

    struct ChipState {
        uint32_t resets, envelopeWrites;
        uint8_t resetHeld, pb7, latch;
        std::array<uint8_t, kAyNumRegs> regs;
        pom2::ay::ChipSynthState synth;
    } chips[2]{};
    for (auto& chip : chips) {
        chip.resets = r.u32(); chip.envelopeWrites = r.u32();
        chip.resetHeld = r.u8(); chip.pb7 = r.u8(); chip.latch = r.u8();
        if (chip.resetHeld > 1 || chip.pb7 > 1) return false;
        for (auto& reg : chip.regs) reg = r.u8();
        bool valid = true;
        auto& synth = chip.synth;
        visitSynthState(synth, [&](auto& field) {
            using Type = std::decay_t<decltype(field)>;
            if constexpr (std::is_same_v<Type, float>) field = readFloat();
            else {
                const auto value = r.u32();
                field = static_cast<Type>(value);
                valid &= static_cast<uint32_t>(field) == value;
            }
        });
        if (!valid || !(synth.tickPhase >= 0 && synth.tickPhase < 1) ||
            synth.noiseLfsr > 0x1ffff || synth.noiseOut > 1 || synth.noisePrescale > 1 ||
            synth.envStep < -1 || synth.envStep > 15 || synth.lastShape < -1 || synth.lastShape > 15 ||
            (synth.envAttack != 0 && synth.envAttack != 15) || synth.envHold > 1 ||
            synth.envAlternate > 15 || synth.envHolding > 1) return false;
        for (auto bit : synth.toneOut) if (bit > 1) return false;
    }
    pom2::ay::DcBlocker::History history[2];
    for (auto& h : history)
        for (auto* value : {&h.x1, &h.x2, &h.y1, &h.y2}) {
            *value = readFloat();
            if (!(std::abs(*value) <= 16)) return false;
        }
    const auto queuesStart = r.pos;
    const auto readEvents = [&](auto& queue, bool store) {
        if (!r.has(4)) return false;
        const auto count = r.u32();
        if (count > queue.capacity() || !r.has(size_t(count) * 11)) return false;
        if (store) queue.clear();
        for (size_t i = 0; i < count; ++i) {
            const AyRegEvent event{r.u64(), r.u8(), r.u8(), r.u8()};
            if (event.cycle >= maxClock || event.chip > 1 ||
                (event.reg >= kAyNumRegs && event.reg != kRegAyReset)) return false;
            if (store) queue.push_back(event);
        }
        return true;
    };
    if (!readEvents(ayEvents_, false) || !readEvents(audio_->pending, false) || r.pos != size)
        return false;
    if (!apply) return true;

    std::lock_guard<std::mutex> lock(mtx);
    lastSyncCycle_ = sync; busNow_ = bus;
    latestAyEventCycle_.store(latest);
    audio_->audioCursor = cursor; audio_->cursorFrac = fraction;
    ayQueueGen_ = generation; audio_->lastSeenQueueGen = seenGeneration;
    ayBreakResetsGens_ = (flags & 1) != 0; ayBreakResetsCursor_ = (flags & 2) != 0;
    audio_->regsPrimed = (flags & 4) != 0; audio_->gainPrimed = (flags & 8) != 0;
    audio_->gainRamp = gain;
    for (int i = 0; i < 2; ++i) {
        const auto& chip = chips[i];
        ayResetCount_[i] = chip.resets; ayEnvWriteCount_[i] = chip.envelopeWrites;
        ayResetHeld_[i] = chip.resetHeld != 0; via_[i]->t1Pb7 = chip.pb7 != 0;
        via_[i]->latchA = chip.latch;
        std::copy(chip.regs.begin(), chip.regs.end(), audio_->liveRegs[i]);
        audio_->chip[i] = chip.synth;
    }
    const auto rate = audio_->sampleRate.load();
    audio_->dcL.setRate(rate); audio_->dcL.setHistory(history[0]);
    audio_->dcR.setRate(rate); audio_->dcR.setHistory(history[1]);
    r.pos = queuesStart;
    readEvents(ayEvents_, true); readEvents(audio_->pending, true);
    return true;
}

// A restore that brings no record for this card (a .pom2snap file:
// --snapshot-load, POST /snapshot/load) and moves the clock FORWARD needs
// loadSnapshotState's re-anchor: otherwise the next sync hands the 6522s the
// whole gap (a phantom underflow) and a Sound I's SC-01 renders it sample by
// sample under the machine lock — 9 s for a snapshot 35 minutes ahead
// (measured on Sc01a::advance). A jump back is syncToCpuCycleAt's.
void MockingboardCard::onTimeJump()
{
    std::lock_guard<std::mutex> lk(mtx);
    if (!cpu_) return;
    const uint64_t now = cpu_->getCycleCountNow() -
        static_cast<uint64_t>(std::max(0, cpu_->getCurrentInstructionCycles()));
    if (now <= lastSyncCycle_) return;
    lastSyncCycle_ = now;
    busNow_ = lastSyncCycle_;
    ayCaptureResync(/*timeJump=*/true);
    updateIrq();
}

void MockingboardCard::onReset()
{
    resetCard(false);
}

void MockingboardCard::onPowerCycle()
{
    resetCard(true);
}

void MockingboardCard::resetCard(bool powerCycle)
{
    std::lock_guard<std::mutex> lk(mtx);
    // RESET between two instructions: Memory has already counted the last
    // one, M6502 still carries its cycles, so getCycleCountNow() overshoots
    // "now" by them — the correction advanceCycles applies. The 6522 keeps
    // its counters and latches through RES ([B] W65C22 data sheet § 3.9,
    // Via6522.h), so on a warm reset they are caught up to the TRUE now
    // first, and the card re-anchors there. Re-anchoring on the overshoot
    // leaves every free-running T1/T2 2-7 cycles behind the CPU for good.
    const uint64_t now = cpu_ ? cpu_->getCycleCountNow() -
        static_cast<uint64_t>(std::max(0, cpu_->getCurrentInstructionCycles())) : 0;
    if (cpu_ && !powerCycle) syncToCpuCycleAt(now);
    via_[0]->reset(powerCycle);
    via_[1]->reset(powerCycle);
    ay_[0]->reset();
    ay_[1]->reset();
    // The bus RESET does not reach the SSI263's PD/RST (pin 18): only
    // removing power resets this chip. [A] ReactiveMicro Mockingboard C with
    // an SSI263AP: "CTRL+RESET => continues to repeat phoneme" (tomcw,
    // mb-audit issue #36, 2025-06-08), where the AP honours RESET on a
    // Phasor. [F] Sweet Micro's own Mockingboard C ("unknown if RESET is
    // connected", tomcw, AppleWin issue #175). Settled by: a scope on pin 18
    // of one during Ctrl-Reset. (Were it wired, the data sheet's PD/RST keeps
    // the registers: Ssi263::reset(false).)
    // [B] T. Arnold's clone schematic v1.0 (2010-05-17, wiki.reactivemicro.com
    // Mockingboard_Schematic_Arnold.pdf) ties pin 18 to the chip's own TP1
    // (pin 3), not to the RST net.
    // POM2 resets both AYs on every variant. [A] M. J. Mahon (comp.sys.apple2,
    // 2023-06-15) reports sound continuing across reset on an early board.
    // Their fix added a 1N4148 from VIA pin 34 to pin 12, the 8910's reset
    // (CALL-A.P.P.L.E. 12/1983, article not read). [B] Arnold's clone drawing
    // (page image) shows D1/D2 from RST to PB2 at U1/U4 pin 21. ReActiveMicro's
    // 2019 assembly guide pp. 1, 5 shows both 1N4148s. [E] Its wiki extends
    // this to the original C. Check Sweet Micro boards by revision.
    // The SC-01A plays on through RESET: [B] its 22 pins hold no reset
    // (Votrax data sheet, 1980, p. 2 Fig. 3, page image). [A] AppleWin
    // SSI263.cpp:819 @ 3f2fe6612d: "Votrax phoneme continues to play after
    // CTRL+RESET (tested on SMS 'Sound/Speech I' card)".
    if (sc_ && powerCycle) sc_->reset();
    if (ssi_ && powerCycle) ssi_->reset();
    assertIrq(false);
    // Re-anchor the lazy-sync clock to "now" so a freshly reset card
    // doesn't run a giant catch-up on its first MMIO access.
    lastSyncCycle_ = now;
    busNow_ = lastSyncCycle_;
    ayCaptureResync(/*timeJump=*/false);   // the reset registers, as writes
    viaWriteCount_[0] = viaWriteCount_[1] = 0;
    ayWriteCount_[0]  = ayWriteCount_[1]  = 0;
    ayEnvWriteCount_[0] = ayEnvWriteCount_[1] = 0;
    ayResetHeld_[0] = ayResetHeld_[1] = false;
    // Writes queued before the reset would replay over the zeroed bank and
    // leave the card droning its last note, so `invalidateAyTimeline` purges
    // BOTH sides: this queue and the audio thread's ~40 ms backlog.
    // The speech queue survives a warm reset, so keep its shared audio
    // cursor while flushing AY writes and resetting the PSG generators.
    // Preserve an earlier, unconsumed rewind/power-cycle cursor reset.
    const bool resetCursor = powerCycle || !ssi_ || ayBreakResetsCursor_;
    invalidateAyTimeline(/*resetChips=*/true, resetCursor);
    // BUMP, don't zero. Telemetry only: a reset reaches the audio thread
    // through invalidateAyTimeline (ayQueueGen_) just above.
    ++ayResetCount_[0];
    ++ayResetCount_[1];
}

AudioSource* MockingboardCard::audioSource()
{
    return audio_.get();
}

void MockingboardCard::setSampleRate(uint32_t hz)
{
    if (hz == 0) hz = kAudioSampleRate;
    audio_->sampleRate.store(hz, std::memory_order_relaxed);
}

void MockingboardCard::setVolume(float v)
{
    if (v < 0.0f) v = 0.0f;
    if (v > 2.0f) v = 2.0f;
    audio_->volume.store(v, std::memory_order_relaxed);
}
float MockingboardCard::getVolume() const
{
    return audio_->volume.load(std::memory_order_relaxed);
}
void MockingboardCard::setCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    if (audio_) audio_->cpuClockHz.store(hz, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(mtx);
    busClock_.setCpuClock(hz);
    // The SSI263's phoneme timer counts its XCK (phase 0) in CPU cycles: in
    // the MACHINE clock once one is given (setMachineCpuClock), so the speed
    // menu's pacing neither stretches a phoneme in the guest's time nor
    // reaches the record. A host that gives only this clock keeps it here.
    if (ssi_ && !(audio_ && audio_->machineCpuClockHz.load(std::memory_order_relaxed) > 0.0))
        ssi_->setCpuClockHz(hz);
}

void MockingboardCard::setMachineCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    std::lock_guard<std::mutex> lk(mtx);
    busClock_.setCpuClock(hz);
    if (audio_) {
        audio_->machineCpuClockHz.store(hz, std::memory_order_relaxed);
        audio_->pacingK.store(pom2::hostPacing(audio_->cpuClockHz.load(std::memory_order_relaxed), hz),
                              std::memory_order_relaxed);
    }
    if (ssi_) ssi_->setCpuClockHz(hz);   // see setCpuClock
}

// Phase 0 of the slot bus: the AYs' CLOCK pin and the 6522s' timer clock.
// `setVideoStandard` and Slot Config Apply hand it the standard's nominal;
// `applyAcceleratorClock` never calls it — which is the point.
void MockingboardCard::setStandardClock(double hz)
{
    if (!(hz > 0.0)) return;
    if (audio_) audio_->busClockHz.store(hz, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(mtx);
    if (hz != busClock_.busHz()) inspectorTrace_.reset();
    busClock_.setBusClock(hz);
    if (ssi_) ssi_->setXckHz(hz);   // the SSI263's XCK is phase 0 too
}

// The 6522s tick on phase 0, not on the CPU clock (MAME clocks them from the
// a2bus). Without an accelerator the two are the same clock and this is a
// plain pass-through; with one, a CPU cycle is worth a different fraction of
// a bus tick (less for a faster CPU, more for a Zip Chip or FASTChip set
// below stock).
// Caller holds `mtx`.
void MockingboardCard::advanceVias(uint64_t cpuCycles)
{
    // Tick the SSI263 (Sound II only) and surface A/!R end-of-phoneme to
    // VIA2.CA1. The A/R pin is wired straight to CA1 and falls on a request
    // (D7, our aRequest(), is its inverse), so a 0→1 of aRequest() is a
    // negative edge on CA1, matching PCR.0 == 0 (stock Sound II drivers). On
    // the CPU clock and up to each access, as on the Phasor: a phoneme is not
    // charged for the store that starts it.
    //
    // [D] AppleWin SSI263.cpp at 6c579da5bd94:806-838, SetSpeechIRQ(): the
    // latched SSI enableInts gates CA1, while D7 status is set regardless.
    // IER independently controls whether the VIA's CA1 request reaches
    // the CPU. Polling IFR requires SSI IRQ enabled and VIA IER disabled.
    if (ssi_) {
        const bool arBefore = ssi_->aRequest();
        (void)ssi_->advance(static_cast<int>(std::min<uint64_t>(cpuCycles, 0x7FFFFFFF)));
        // …into the SECOND 6522's CA1, not the first. [B] T. Arnold's clone
        // schematic v1.0 (page image): the SSI 263 with CS0 = A6 has its A/!R
        // (pin 4) on CA1 of the 6522 whose CS1 is A7. [D] AppleWin
        // Mockingboard.cpp:464, :844 @ 6c579da5: the same ("at $Cn80").
        // Stock drivers enable IER.CA1 on $Cn8E and service $Cn8D; latched in
        // VIA1, they stall after the first sound.
        if (!arBefore && ssi_->aRequest() && ssi_->irqEnabled())
            via_[1]->setCa1NegativeEdge();
    }
    const uint64_t ticks = busClock_.busTicks(cpuCycles);
    busNow_ += ticks;
    // The VIAs' `advance()` takes an int; clamp to a sane upper bound
    // (the VIAs are synced at least once per instruction, so anything beyond a
    // few million here means our sync clock got desynchronised).
    const int step = (ticks > 0x7FFFFFFFu) ? 0x7FFFFFFF
                                           : static_cast<int>(ticks);
    if (step <= 0) return;
    if (sc_ && sc_->advanceBus(step, busClock_.busHz()) && (via_[0]->pcr & 0x10)) via_[0]->ifr |= 0x10;
    via_[0]->advance(step);
    if (!mb4c_) via_[1]->advance(step);   // a 4c has one 6522: via_[1] is inert
}

bool MockingboardCard::loadSc01a(const std::string& path)
{
    std::lock_guard<std::mutex> lock(mtx);
    return sc_ && sc_->load(pom2::fsPath(path));
}

void MockingboardCard::setMuted(bool m)
{
    audio_->muted.store(m, std::memory_order_relaxed);
}
bool MockingboardCard::isMuted() const
{
    return audio_->muted.load(std::memory_order_relaxed);
}

bool MockingboardCard::snapshotSsi263(Ssi263Snap* out) const
{
    if (!ssi_ || !out) return false;
    std::lock_guard<std::mutex> lk(mtx);
    for (int r = 0; r <= pom2::Ssi263::REG_FILFREQ; ++r) {
        out->regs[r] = ssi_->peekRegister(static_cast<uint8_t>(r));
    }
    out->currentPhoneme         = ssi_->currentPhoneme();
    out->mode                   = static_cast<uint8_t>(ssi_->currentMode());
    out->aRequest               = ssi_->aRequest();
    out->powerDown              = ssi_->powerDown();
    out->irqEnabled             = ssi_->irqEnabled();
    out->phonemeRemainingCycles = ssi_->phonemeRemainingCycles();
    out->phonemeWriteCount      = ssi_->phonemeWriteCount();
    return true;
}

// Lazy timer catch-up. Slot peripherals are advanced once per instruction,
// after it has run (Memory::advanceCycles), so a mid-instruction access would
// see the timers as they stood at its start; detection routines that write T1
// then read IFR (Nox Archaist, Skyfox, Broadside) need the exact value. Sync
// the VIAs before every MMIO access. Caller must hold `mtx`.
// See docs/dev/audio-mockingboard.md § Mockingboard: 6522s, bus, interrupts, clocks ("Lazy timer sync").
void MockingboardCard::syncToCpuCycle()
{
    if (!cpu_) return;
    // +1: the bus access happens on the FINAL (data) cycle of the
    // instruction, but `getCycleCountNow()` = cycleCounter + cpu.cycles and
    // cpu.cycles does NOT yet count that in-flight data cycle (e.g. `SBC
    // $C404`, a 4-cycle abs read, calls memRead with cpu.cycles == 3). A real
    // 6522 has already decremented T1/T2 on the φ2 of that cycle.
    //
    // The offset cancels in anything that reads relative to its own arm
    // (detection idioms, TRIBU's closed-loop raster: via_t1_rearm_chain,
    // dix_menu_raster_probe). It shows against a FREE-RUNNING underflow:
    // OLDSKOOL FORT ET VERT's T1-IRQ handler phase-measures the beam from
    // $C404 and self-modifies a BVC by `mem[$03] - T1CL - $19`; one too high
    // wraps $00 -> $FF and crashes it. Pinned by mockingboard_t1_irq_phase.
    syncToCpuCycleAt(cpu_->getCycleCountNow() + 1);
}

// Advance the VIAs to an explicit absolute CPU cycle: the end-of-step batch
// path passes a CORRECTED "now" (see advanceCycles).
void MockingboardCard::syncToCpuCycleAt(uint64_t now)
{
    if (now <= lastSyncCycle_) {
        // A SMALL step back is routine: `advanceCycles` corrects "now" by
        // one instruction (see its comment), so any MMIO access that
        // already synced later in the same instruction lands ahead of it.
        // A LARGE one is the cycle counter being rolled back under us —
        // rewind, or `MachineSnapshot`'s `mem.setCycleCounter`. 1024 sits
        // between one instruction (7 cycles at most) and the shallowest
        // meaningful rewind (one video frame, 17030 cycles).
        //
        // The card's own `loadSnapshotState` covers the restore path when
        // the card is in the blob; this covers the rest (a bare
        // `setCycleCounter`, a card plugged after the snapshot was taken).
        constexpr uint64_t kTimelineBreakCycles = 1024;
        if (lastSyncCycle_ - now > kTimelineBreakCycles) {
            inspectorTrace_.reset();
            invalidateAyTimeline();
            if (ssi_) ssi_->invalidateTimeline();   // its queue too
        }
        rewindBusNow(lastSyncCycle_ - now);
        lastSyncCycle_ = now;
        return;
    }
    advanceVias(now - lastSyncCycle_);
    lastSyncCycle_ = now;
}

uint8_t MockingboardCard::slotRomRead(uint8_t low8)
{
    // Address decode:
    //   Variant::AC      — bit 7 selects VIA, bits 0..3 select register,
    //                      bits 4..6 are partial-decode mirrors.
    //   Variant::SoundII — READS are identical to AC: "Reads only select
    //                      the VIA" ([D] MAME `a2mockingboard.cpp:347-349 @ mame0289`;
    //                      its `read_cnxx`, :293-305, sends $00-$7F to VIA1;
    //                      AppleWin Mockingboard.cpp:723 @ 6c579da5). The
    //                      SSI263 is write-only on the bus — a driver
    //                      polling VIA1 IFR through a $4x partial-decode
    //                      mirror (LDA $Cs4D) must reach the VIA, not the
    //                      speech chip. Writes go to BOTH chips — see
    //                      slotRomWrite.
    std::lock_guard<std::mutex> lk(mtx);
    syncToCpuCycle();     // make T1/T2/IFR cycle-accurate at "now"
    // A Mockingboard 4c has ONE 6522, behind both halves of the page
    // ([A] mb-audit's DDR mirror test on a real MB4c+, setMockingboard4c).
    const int chip = mb4c_ ? 0 : ((low8 & 0x80) ? 1 : 0);
    if (sc_ && !chip && !(low8 & 15)) via_[0]->ifr &= ~0x10;
    const uint8_t out = via_[chip]->read(low8 & 0x0F);
    updateIrq();          // T1CL clears IFR.T1, may drop IRQ
    return out;
}

void MockingboardCard::slotRomWrite(uint8_t low8, uint8_t v)
{
    std::lock_guard<std::mutex> lk(mtx);
    syncToCpuCycle();     // T1 counters reflect "now" before T1CH reload
    if (ssi_ && (low8 & 0x40)) {
        // SSI263 register write. The chip select is ONE ADDRESS BIT, A6 —
        // AppleWin `Mockingboard.cpp`: `bool CS_SSI263_A = (nAddr & 0x40);
        // // SSI263 at $Cn4x-Cn7x, $CnCx-CnFx`, with the register taken from
        // `nAddr & 0x7`. Do not narrow it to $Cn40-$Cn4F: $CnCx is
        // the natural window for a chip that acks into the VIA at $Cn80.
        //
        // The write ALSO lands in the VIA (fall through below), on hardware
        // and in both references: [D] AppleWin Mockingboard.cpp:813 @ 6c579da5
        // "writes to $Cn4x/SSI263 also get written to 1st 6522 (have confirmed on real
        // Phasor h/w)", [D] MAME a2mockingboard.cpp:347-349 @ mame0289 "Cn40 will write to
        // both the VIA and the first SSI-263". The chip's own write() acks A/!R for
        // $00..$02 — the host CPU clears the VIA's IFR.CA1 separately
        // (typical Mockingboard Sound II driver writes the CA1 bit to
        // IFR after each phoneme).
        // Seed the AUDIO-side shadow from the pre-write state first: when
        // `aPrimed_` is false (power cycle, rollback with no card blob,
        // snapshot load, ctlEvents_ overflow) `fillAudioTimed` would prime
        // itself from the value just written and voice it ~40 ms early.
        ssi_->prepareTimedPlayback();
        ssi_->write(low8 & 0x07, v);
        // `write()` is the CPU-NOW half: the phoneme countdown and A/!R, both
        // guest-visible. The rendering half travels through the same jitter
        // buffer as the PSG events. Stamped `busNow_`, NOT `lastSyncCycle_`:
        // the consumer's cursor runs on bus ticks. Under an accelerator CPU
        // stamps drift from it, and with a faster CPU every event stays in the
        // cursor's future: speech MUTE while A/!R and the IRQ still answer
        // (with a slower one, every event lands late).
        ssi_->queuePlaybackEvent(low8 & 0x07, v, busNow_);
    }
    const int chip = (low8 & 0x80) ? 1 : 0;
    ++viaWriteCount_[chip];
    if (mb4c_) {
        // One 6522 takes every store; A7 only says which AY it is meant for.
        const uint8_t reg = static_cast<uint8_t>(low8 & 0x0F);
        const uint8_t events = via_[0]->write(reg, v);
        mb4cAfterWrite(chip, reg, events);
        updateIrq();
        return;
    }
    // The speech chip's wiring and its grades: `sc_` in the header.
    const int oldMode = via_[0]->pcr >> 5;
    const uint8_t events = via_[chip]->write(low8 & 0x0F, v);
    if (sc_ && !chip) {
        const int reg = low8 & 15, mode = via_[0]->pcr >> 5;
        if (reg == 0) via_[0]->ifr &= ~0x10;
        if (reg == 0 || reg == 2) sc_->inflection(via_[0]->readPortB());   // no strobe needed
        const bool waiting = mode == 4 && (via_[0]->pcr & 0x10) && sc_->remaining;
        if ((reg == 0 && (mode == 4 || mode == 5) && !waiting) ||
            (reg == 12 && mode == 6 && oldMode != 6)) {
            if (!sc_->remaining && !(via_[0]->pcr & 0x10)) via_[0]->ifr |= 0x10;
            sc_->write(via_[0]->readPortB());
        }
    }
    if (events && chip >= firstAy()) onViaPortBChange(chip);
    // Nothing drives the first 6522's port A; a 1.3.3 snapshot may say so.
    else if (events) via_[chip]->portAIn = 0xFF;
    updateIrq();
}

// The Mockingboard 4c's two AYs on one 6522 (grades: setMockingboard4c).
//
//   * The 6522's port A is the ONE data bus both AYs see. A store that moves
//     it reaches whichever AY holds a function open (LATCH, WRITE or READ) —
//     the same level-sensitive reading the two-VIA card applies to its own
//     AY (`Ay3_8910::applyControl`, [B] there).
//   * A store to ORB or DDRB through half `half` hands the 6522's PB0-PB2
//     pins to AY `half` and holds the other AY INACTIVE, out of reset. [F]:
//     the CPLD's steering is undocumented; this is the reading that
//     reproduces French Touch's grade-A observations (sequential programming
//     works; "open both, send both, close both" leaves both AYs with the LAST
//     byte written — "mono") with no state beyond each AY's `prevCommand`,
//     which the snapshot already carries.
//   * The AY sees an edge only when ITS lines move: a repeated store of the
//     same function does not re-strobe it (the pin-edge rule, AppleWin GH#320
//     — measured on a real Mockingboard — applied per AY). An ORB store
//     through the other half with the same byte moves no 6522 pin, but it
//     does move the steering, so it is handled here and not by the 6522's
//     own `events`.
void MockingboardCard::mb4cAfterWrite(int half, uint8_t reg, uint8_t events)
{
    const uint8_t pa = via_[0]->readPortA();
    const uint8_t pb = via_[0]->readPortB();
    if (reg == VIA_ORB || reg == VIA_DDRB) {
        const int other = 1 - half;
        // Reset and INACTIVE both leave command 0. Release the old
        // reset explicitly or the next falling edge vanishes from audio.
        if (ay_[other]->prevCommand != 0 || ayResetHeld_[other])
            applyAyLines(other, pa, Ay3_8910::kPbBitReset);   // INACTIVE, /RESET high
        const uint8_t cmd = static_cast<uint8_t>(
            ((pb & Ay3_8910::kPbBitBdir) ? 0x02 : 0) |
            ((pb & Ay3_8910::kPbBitBc1)  ? 0x01 : 0));
        // /RESET low is always delivered (the queue stamps its falling edge
        // once, `ayResetHeld_`); otherwise only a change of function is.
        if ((pb & Ay3_8910::kPbBitReset) == 0 || ayResetHeld_[half] || cmd != ay_[half]->prevCommand)
            applyAyLines(half, pa, pb);
        return;
    }
    if (events & 0x02) {                  // the shared data bus moved
        for (int c = 0; c < 2; ++c)
            if (ay_[c]->prevCommand != 0) applyAyLines(c, pa, pb);
    }
    // PB-only pin events from other registers (PB7 under ACR.7, a T1C-H
    // store) leave PB0-PB2 alone: no AY line moves.
}

uint32_t MockingboardCard::getAyCommandCount(int chip, int cmd) const
{
    if (chip < 0 || chip > 1 || cmd < 0 || cmd > 3) return 0;
    const auto& ay = *ay_[chip];
    switch (cmd) {
        case 0: return ay.inactiveCount;
        case 1: return ay.readStrobeCount;
        case 2: return ay.writeStrobeCount;
        case 3: return ay.latchCount;
    }
    return 0;
}

void MockingboardCard::onViaPortBChange(int chip)
{
    // Fires for *both* PA and PB changes (events bit 0/1): PA, the AY data
    // bus, may move just before or just after PB sets BDIR/BC1.
    // The AY data bus is the VIA's PA *pins*, not its output latch: a bit
    // whose DDRA says "input" is undriven and the pull-ups take it to 1.
    // [D] MAME `6522via.cpp:584-588 @ mame0289 output_pa()` hands its PA handler
    // `(m_out_a & m_ddr_a) | ~m_ddr_a`, and a2mockingboard.cpp:436-439 latches
    // exactly that byte into `m_porta1` — the value `via_psg_ctrl()` then
    // gives the chip. `Via6522::readPortA()` composes the same thing, with
    // `portAIn` (0xFF at rest, the AY's own bus value after a READ strobe)
    // standing in for MAME's re-latched `m_porta`. Masking with ddrA alone
    // would feed zeros for undriven bits: a driver that latches an address
    // then flips DDRA to 0 to read back (Ultima IV's Echo+ probe idiom) would
    // re-strobe register $00.
    const uint8_t pa = via_[chip]->readPortA();
    // Port B likewise, and PB2 is /RESET. MAME's `output_pb()` (:613-621)
    // hands its PB handler `(m_out_b & m_ddr_b) | ~m_ddr_b`. Masking with ddrB
    // alone would wipe the AY on every strobe of a driver that drives only
    // BC1+BDIR (DDRB = $03) and leaves /RESET to the board's pull-up.
    const uint8_t pb = via_[chip]->readPortB();
    applyAyLines(chip, pa, pb);
}

void MockingboardCard::applyAyLines(int chip, uint8_t pa, uint8_t pb)
{
    // The 6522 whose port A this AY's data bus is: its own on a two-VIA
    // card, the single one on a Mockingboard 4c.
    Via6522& bus = *via_[mb4c_ ? 0 : chip];
    const auto res = ay_[chip]->applyControl(pa, pb);
    // Any result other than ResetOnly means PB2 (AY /RESET) is high, so
    // the strobe's falling edge can arm again.
    if (res != Ay3_8910::ApplyResult::ResetOnly) ayResetHeld_[chip] = false;
    if (res == Ay3_8910::ApplyResult::Wrote) {
        ++ayWriteCount_[chip];
        // Stamped for the audio thread with `busNow_`, the slot-bus (phase 0)
        // time the VIAs have been synced to (queueAyEvent), not the CPU
        // clock: under an accelerator the two differ.
        const uint8_t reg = static_cast<uint8_t>(ay_[chip]->latchedAddr & 0x0F);
        queueAyEvent(chip, reg, ay_[chip]->regs[reg]);
        // R13 (envelope shape) restarts the envelope generator on EVERY
        // write, even when the value is unchanged: the stamped event just
        // queued sets `envRetrigger` (applyEvent). This counter is telemetry.
        if ((ay_[chip]->latchedAddr & 0x0F) == 13) ++ayEnvWriteCount_[chip];
    } else if (res == Ay3_8910::ApplyResult::Read) {
        // [D] MAME a2mockingboard.cpp:391-410 @ mame0289: on a READ command the AY
        // drives the selected register onto the data bus and the card
        // latches it onto VIA port A (MAME's `m_porta` shadow). Latched
        // until the next port-A write, so a driver's presence check
        // (write a register, read it back) actually sees the chip.
        bus.setPortAInput(ay_[chip]->busOut);
    } else if (mb4c_ && ay_[1 - chip]->prevCommand == 0b01) {
        // A 4c's two AYs share the bus: the other one is still driving it.
        bus.setPortAInput(ay_[1 - chip]->busOut);
    } else {
        // Any other function leaves the AY's bus undriven and it floats
        // back high at once — mb-audit TestAYReadHiZ (test 21:14), which
        // AppleWin passes. A WDC 65C22 can hold the last value instead;
        // mb-audit only warns there, so the pulled-up bus is the reference.
        bus.setPortAInput(0xFF);
    }
    if (res == Ay3_8910::ApplyResult::ResetOnly) {
        ++ayResetCount_[chip];              // UI telemetry, every strobe
        // Stamp only the FALLING edge. `applyControl` reports ResetOnly on
        // every VIA write while PB2 is held low, and holding it low across
        // a run of writes is legal, so an un-gated push would flood the
        // queue with duplicates of an idempotent event.
        if (!ayResetHeld_[chip]) {
            ayResetHeld_[chip] = true;
            queueAyEvent(chip, kRegAyReset, 0);
        }
    }
}

pom2::AyInspector MockingboardCard::inspectAy(int socket) const
{
    if (socket < 0 || socket >= 2) return {};
    std::lock_guard<std::mutex> lock(mtx);
    auto snapshot = inspector_[socket];
    std::memcpy(snapshot.cpu, ay_[socket]->regs, 16);
    return snapshot;
}

// Queue one cycle-stamped AY event for the audio thread. Caller holds mtx.
void MockingboardCard::queueAyEvent(int chip, uint8_t reg, uint8_t val)
{
    // Overflow (audio device stalled or absent): break the timeline instead
    // of evicting the oldest event. Nothing else re-seeds `liveRegs`, so one
    // lost write would persist for ever; and the audio thread's own backlog
    // has to go too.
    if (ayEvents_.size() >= kMaxAyEvents) invalidateAyTimeline();
    inspector_[chip].push(busNow_, reg, val);
    ayEvents_.push_back(AyRegEvent{ busNow_,
                                    static_cast<uint8_t>(chip), reg, val });
    // AUDIO-013: kRegAyReset and aymusic::kResetReg are the same $FF.
    // A Step Back / Run Back re-executes the past: not music played now
    // (onReplayEnded re-syncs the capture once it is over).
    const bool live = !pom2::HostReplayMute::active();
    if (ayCapture_ && live)
        ayCapture_->writes.push_back(pom2::aymusic::Write{
            ayCaptureStamp(), static_cast<uint8_t>(chip), reg, val });
    if (inspectorTrace_ && live && busNow_ < inspectorTrace_->endCycle) {
        auto& trace = *inspectorTrace_;
        // The instruction-boundary correction can step back a few cycles.
        const auto last = trace.writes.empty() ? trace.startCycle : trace.writes.back().cycle;
        const auto stamp = std::max(last, busNow_);
        if (trace.writes.size() == 65536) trace.endCycle = stamp;
        else trace.writes.push_back({stamp, static_cast<uint8_t>(chip), reg, val});
    }
    latestAyEventCycle_.store(busNow_, std::memory_order_relaxed);
}

uint64_t MockingboardCard::syncedBusNow()
{
    // Between instructions getCycleCountNow() still counts the last one's
    // cycles — the same correction resetCard applies.
    if (cpu_)
        syncToCpuCycleAt(cpu_->getCycleCountNow() -
            static_cast<uint64_t>(std::max(0, cpu_->getCurrentInstructionCycles())));
    return busNow_;
}

uint64_t MockingboardCard::ayCaptureStamp()
{
    uint64_t stamp = busNow_ + ayCaptureOffset_;
    if (stamp < ayCaptureLast_) {                  // time went back: absorb it
        ayCaptureOffset_ += ayCaptureLast_ - stamp;
        stamp = ayCaptureLast_;
    }
    ayCaptureLast_ = stamp;
    return stamp;
}

void MockingboardCard::ayCaptureResync(bool timeJump)
{
    inspectorTrace_.reset();
    if (!ayCapture_ || pom2::HostReplayMute::active()) return;   // a replay's restore
    // A load may also land far ahead (a session from a longer run): left to
    // ayCaptureStamp, that is hours of silence in the VGM. Re-anchor at the
    // last stamp; the arithmetic is modular, busNow_ + offset == last.
    if (timeJump) ayCaptureOffset_ = ayCaptureLast_ - busNow_;
    const uint64_t stamp = ayCaptureStamp();
    for (int chip = firstAy(); chip < 2; ++chip)
        for (uint8_t r = 0; r < 14; ++r)
            ayCapture_->writes.push_back(pom2::aymusic::Write{
                stamp, static_cast<uint8_t>(chip), r, ay_[chip]->regs[r] });
}

void MockingboardCard::onReplayEnded()
{
    std::lock_guard<std::mutex> lk(mtx);
    if (!ayCapture_) return;
    (void)syncedBusNow();
    ayCaptureResync(/*timeJump=*/true);   // the registers where the verb left them
}

void MockingboardCard::startAyCapture(int cyclesPerFrame)
{
    std::lock_guard<std::mutex> lk(mtx);
    auto cap = std::make_unique<pom2::aymusic::Capture>();
    cap->busHz          = busClock_.busHz();
    cap->cyclesPerFrame = cyclesPerFrame;
    cap->chips          = 2;
    // One chip type in a VGM header: an 8913 when both sockets are voiced so.
    cap->ay8913         = ayVoicing(0) == pom2::ay::Voicing::Ay8913 &&
                          ayVoicing(1) == pom2::ay::Voicing::Ay8913;
    cap->startCycle     = syncedBusNow();
    ayCaptureOffset_    = 0;
    ayCaptureLast_      = cap->startCycle;
    for (int chip = firstAy(); chip < 2; ++chip)
        for (int r = 0; r < 16; ++r) cap->initial[chip][r] = ay_[chip]->regs[r];
    ayCapture_ = std::move(cap);
}

pom2::aymusic::Capture MockingboardCard::stopAyCapture()
{
    std::lock_guard<std::mutex> lk(mtx);
    if (!ayCapture_) return {};
    syncedBusNow();
    const uint64_t end = ayCaptureStamp();
    pom2::aymusic::Capture out = std::move(*ayCapture_);
    ayCapture_.reset();
    out.endCycle = std::max(end, out.startCycle);
    return out;
}

void MockingboardCard::startInspectorTrace()
{
    std::lock_guard<std::mutex> lk(mtx);
    const auto start = syncedBusNow();
    inspectorTrace_ = std::make_unique<pom2::aymusic::Capture>();
    auto& trace = *inspectorTrace_;
    trace.busHz = busClock_.busHz();
    trace.startCycle = start;
    trace.endCycle = trace.startCycle + static_cast<uint64_t>(3 * trace.busHz);
    for (int chip = 0; chip < 2; ++chip)
        std::copy_n(ay_[chip]->regs, 16, trace.initial[chip]);
}

bool MockingboardCard::takeInspectorTrace(bool freeze, pom2::aymusic::Capture& result)
{
    std::lock_guard<std::mutex> lk(mtx);
    const auto now = syncedBusNow();
    if (!inspectorTrace_) { result = {}; return true; }
    if (!freeze && now < inspectorTrace_->endCycle) return false;
    inspectorTrace_->endCycle = std::min(inspectorTrace_->endCycle, now);
    result = std::move(*inspectorTrace_);
    inspectorTrace_.reset();
    return true;
}

bool MockingboardCard::ayCaptureActive() const
{
    std::lock_guard<std::mutex> lk(mtx);
    return ayCapture_ != nullptr;
}

// Declare the cycle-stamped event stream discontinuous. Caller holds mtx.
void MockingboardCard::invalidateAyTimeline(bool resetChips, bool resetCursor)
{
    for (auto& view : inspector_) view = {};
    ayBreakResetsGens_ = resetChips;
    ayBreakResetsCursor_ = resetCursor;
    ayEvents_.clear();
    // Half of the cursor's `producerNow`: a pre-rewind value would hold it at
    // the OLD timeline's high-water mark and keep the cursor from coming back
    // with the machine. Zero leaves `busNow_`, already rolled back, to decide.
    latestAyEventCycle_.store(0, std::memory_order_relaxed);
    ++ayQueueGen_;
}

void MockingboardCard::advanceCycles(int cycles)
{
    if (cycles <= 0) return;
    std::lock_guard<std::mutex> lk(mtx);
    if (cpu_) {
        // Catch up what the MMIO syncs of this slice left, so the end-of-slice
        // IRQ state is published. Memory::advanceCycles ran `cycleCounter +=
        // cycles` BEFORE dispatching to us and M6502::step() hasn't cleared
        // cpu->cycles yet, so getCycleCountNow() overshoots by exactly
        // `cycles`. Not subtracted, the VIAs would jump one instruction ahead
        // and the next MMIO read would hit the `now <= lastSyncCycle_`
        // early-out (mockingboard_sync_smoke::testNoEndOfStepOvershoot).
        syncToCpuCycleAt(cpu_->getCycleCountNow() - static_cast<uint64_t>(cycles));
    } else {
        // No CPU back-pointer (unit-test harness,
        // mockingboard_smoke_test.cpp): batched advance.
        advanceVias(static_cast<uint64_t>(cycles));
    }
    updateIrq();
}

void MockingboardCard::updateIrq()
{
    // A 4c's one 6522 is the only IRQ source; its inert via_[1] (which a
    // snapshot from a two-VIA card may have loaded armed) must not fire.
    const bool combined = via_[0]->irqOut() || (!mb4c_ && via_[1]->irqOut());
    assertIrq(combined);   // debounced; wire-OR across slots (M6502::setIrqLine)
}

MockingboardCard::Diagnostics MockingboardCard::captureDiagnostics() const
{
    Diagnostics d;
    std::lock_guard<std::mutex> lk(mtx);
    d.sharedVia = mb4c_;
    for (int c = 0; c < 2; ++c) {
        Diagnostics::Chip& out = d.chip[c];
        for (int r = 0; r < 16; ++r)
            out.via[r] = peekViaRegisterLocked(c, r);
        std::memcpy(out.ay, ay_[c]->regs, sizeof(out.ay));
        out.viaIrq = (!mb4c_ || c == 0) && via_[c]->irqOut();
        out.viaWrites = viaWriteCount_[c];
        out.ayWrites  = ayWriteCount_[c];
        out.ayResets  = ayResetCount_[c];
        const auto& ay = *ay_[c];
        if (!(ay.latchedAddr & Ay3_8910::kDeselected))
            out.selectedAyRegister = ay.latchedAddr & 0x0F;
        out.ayCommand = ay.prevCommand;
        out.cmd[0] = ay.inactiveCount;
        out.cmd[1] = ay.readStrobeCount;
        out.cmd[2] = ay.writeStrobeCount;
        out.cmd[3] = ay.latchCount;
    }
    d.irqAsserted = slotIrqAsserted();
    d.hasSsi      = ssi_ != nullptr;
    if (d.hasSsi) {
        for (int r = 0; r <= pom2::Ssi263::REG_FILFREQ; ++r)
            d.ssi.regs[r] = ssi_->peekRegister(static_cast<uint8_t>(r));
        d.ssi.currentPhoneme         = ssi_->currentPhoneme();
        d.ssi.mode                   = static_cast<uint8_t>(ssi_->currentMode());
        d.ssi.aRequest               = ssi_->aRequest();
        d.ssi.powerDown              = ssi_->powerDown();
        d.ssi.irqEnabled             = ssi_->irqEnabled();
        d.ssi.phonemeRemainingCycles = ssi_->phonemeRemainingCycles();
        d.ssi.phonemeWriteCount      = ssi_->phonemeWriteCount();
    }
    return d;
}

uint8_t MockingboardCard::getAyRegister(int chip, int reg) const
{
    if (chip < 0 || chip > 1 || reg < 0 || reg >= kAyNumRegs) return 0;
    std::lock_guard<std::mutex> lk(mtx);
    return ay_[chip]->regs[reg];
}

uint8_t MockingboardCard::peekViaRegister(int chip, int reg) const
{
    if (chip < 0 || chip > 1 || reg < 0 || reg > 15) return 0xFF;
    std::lock_guard<std::mutex> lk(mtx);
    return peekViaRegisterLocked(chip, reg);
}

uint8_t MockingboardCard::peekViaRegisterLocked(int chip, int reg) const
{
    // The guest's read, minus its side effects (Via6522::peek). A 4c shows
    // its one 6522 in both columns, as the guest reads it.
    return via_[mb4c_ ? 0 : chip]->peek(static_cast<uint8_t>(reg & 0x0F));
}

bool MockingboardCard::peekSlotRom(uint8_t low8, uint8_t& out) const
{
    // slotRomRead's decode: A7 picks the 6522 (one on a 4c), A0-A3 the
    // register, A4-A6 mirror. Sound II and Sound/Speech I READ the same
    // way (the SSI263 is write-only; the SC-01's IFR clear is a side
    // effect), and the MEGA Audio's read quirks live in its 6522.
    std::lock_guard<std::mutex> lk(mtx);
    out = peekViaRegisterLocked((low8 & 0x80) ? 1 : 0, low8 & 0x0F);
    return true;
}

// ── Note on the parent mutex ─────────────────────────────────────────────
//
// `mtx` guards the VIA register file (read/write/advance) and the AY register
// banks (written from the CPU side, snapshotted by the audio thread).
// The AudioSrc holds the lock twice per callback: to take the registers and
// splice the stamped writes, and for the whole speech render (SSI263 or
// SC-01A). The AY synthesis loop runs outside it. The CPU side
// holds it for the duration of one slotRomRead/Write or advanceCycles()
// call, which is bounded.

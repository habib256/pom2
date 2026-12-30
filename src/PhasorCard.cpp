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

// PhasorCard — see PhasorCard.h for the architecture + soft-switch rules.

#include "PhasorCard.h"

#include "AyPsgSynth.h"

#include "ByteIO.h"
#include "CpuClock.h"
#include "HostPacing.h"
#include "M6502.h"

#include <algorithm>
#include <cstring>
#include <deque>

namespace {

// AY-3-8913 input clock — same wiring as the Mockingboard's (pin 20 =
// slot phase 0 = 1.0227 MHz). Phasor doubles the chip clock in
// native mode (`PhasorCard::clockScale() == 2`); the synth multiplies
// the per-sample step by `clockScale` so registers produce notes one
// octave higher in Phasor mode than the same values would on a
// Mockingboard.
// NTSC nominal — the power-on default of `AudioSrc::cpuClockHz`. The AYs
// run from `busClockHz` once PhasorCard::setStandardClock has set it (the
// AY's pin-20 CLOCK is the slot's phase-0 line, so on a PAL machine the
// chip really does run at 1 015 625 Hz, and under a TransWarp it does NOT
// run 3.5x faster).
constexpr double kAyClockHz      = static_cast<double>(POM2_CPU_CLOCK_HZ);

// Amplitude table lives in AyPsgSynth.h since 2026-08-01, shared with
// MockingboardCard (the old "MAME build_single_table" citation on both
// copies was wrong — see the header).
using pom2::ay::kVolumeTable;

constexpr int kAyNumRegs = pom2::Ay3_8910::kAyNumRegs;
// Phasor GAL selection is distinct from AY register-address validity.
// Use a reserved latch bit so existing AY snapshot byte offsets stay fixed.
// Old snapshots leave it clear (selected); the next LATCH establishes it.
constexpr uint8_t kGalDeselected = 0x40;

}  // namespace

// ─── AudioSrc ─────────────────────────────────────────────────────────────
//
// 4-AY stereo mix, ported from `MockingboardCard::AudioSrc` (2-chip) and
// widened: 4 `ChipState` slots, 4 register-bank snapshots, one VIA pair
// per channel divided by 6 (peak = 2 chips × 3 channels × 1.0 per side).
// The synth loop body is verbatim from MAME-parity Mockingboard — same
// tone counter (integer + fractional accumulator), same 17-bit LFSR
// noise, same 4-flag envelope state machine.
//
// What differs from Mockingboard's AudioSrc:
//
//   * 4 chips instead of 2 (and the matching wider snapshot arrays).
//   * The clock scale rides the timeline — Phasor-native mode (mode_
//     == PH_Phasor) doubles the AY input clock, so the per-sample
//     step rate for tone/noise/envelope counters is `clockScale × base
//     step`. `applyModeSwitch` stamps a `kRegClockScale` pseudo-register
//     event and the audio thread's `liveClockScale` changes at that
//     event's sample, mid-buffer (seeded from the snapshot only on the
//     first fill and after a break).
//   * Mix divisor = 6 PER SIDE (vs MB's 3), because a Phasor side
//     carries two chips where a Mockingboard side carries one. So
//     MB-mode software — which only drives AY1 + AY3, the primary of
//     each pair — still sounds ~6 dB quieter on a Phasor than on a real
//     Mockingboard at the same knob position; the user can crank
//     Phasor's slider. The alternative (matching MB's per-side level)
//     would clip when a 4-AY native driver hits full amplitude on both
//     chips of a side. Predictable headroom wins.

struct PhasorCard::AudioSrc : public AudioSource, public RateAware
{
    explicit AudioSrc(PhasorCard* p) : parent(p) {}

    PhasorCard* parent;

    std::atomic<uint32_t> sampleRate { kAudioSampleRate };
    std::atomic<float>    volume     { 0.5f };
    std::atomic<bool>     muted      { false };
    /// The PACED CPU clock (PhasorCard::setCpuClock), as
    /// MockingboardCard::AudioSrc::cpuClockHz is. With machineCpuClockHz it
    /// gives the speed menu's k; it clocks the replay cursor and the
    /// generators only on a host that never gives the bus clock
    /// (busClockHz == 0) — see replayClockHz().
    std::atomic<double>   cpuClockHz { kAyClockHz };
    // Unpaced machine clock; zero preserves standalone setCpuClock callers.
    std::atomic<double>   machineCpuClockHz { 0.0 };
    /// Slot phase-0 clock feeding the four AYs' pin-20 CLOCK — set by
    /// PhasorCard::setStandardClock; 0 = never given, follow `cpuClockHz`.
    /// An accelerator raises `cpuClockHz` and must not raise the pitch.
    std::atomic<double>   busClockHz { 0.0 };
    /// The speed menu's factor k, published in ONE store by
    /// setMachineCpuClock from the pair it completes (HostPacing.h). Read as
    /// two atomics, the audio thread could take the new paced clock with the
    /// old machine one between the controller's two calls and render a whole
    /// buffer at k = the accelerator's factor (4, or 1/4) on every
    /// accelerator change (bug hunt 2026-12-09). 1 until a machine clock.
    std::atomic<double>   pacingK { 1.0 };
    double ayClockHz() const
    {
        const double bus = busClockHz.load(std::memory_order_relaxed);
        return bus > 0.0 ? bus : cpuClockHz.load(std::memory_order_relaxed);
    }

    /// The speed menu's factor k (HostPacing.h), 1 until a host gives both
    /// clocks. Same as MockingboardCard::AudioSrc::pacing.
    double pacing() const { return pacingK.load(std::memory_order_relaxed); }
    /// k times the bus clock: the replay cursor and the four AYs' generators
    /// both run on it (HostPacing.h), exactly `ayClockHz()` at x1.
    double replayClockHz() const
    {
        return ayClockHz() * pacing();
    }

    void setSampleRate(uint32_t hz) override
    {
        if (hz == 0) hz = kAudioSampleRate;
        sampleRate.store(hz, std::memory_order_relaxed);
        // Off the audio thread, once: the render below only ever grows it, so
        // the device-buffer ladder's climb (256 -> 1024 -> 2048 -> 4096) costs
        // no allocation in the callback whose lateness triggered it.
        for (auto& s : speechScratch) s.reserve(kSpeechScratchReserve);
    }

    // Per-chip synthesis state + the per-tick generators live in
    // AyPsgSynth.h, shared with MockingboardCard since 2026-08-01.
    // Before that both cards carried verbatim copies (~130 lines, 4
    // differing lines) and had already drifted apart — Phasor never
    // gained the cycle-stamped event queue, and would also have missed
    // the band-limiting rework.
    using ChipState = pom2::ay::ChipSynthState;

    ChipState chip[4];

    /// Two-pole 20 Hz Butterworth high-pass per side (`ay::DcBlocker`,
    /// shared with the Mockingboard since 2026-08-02) — MAME's per-speaker
    /// filter ([D] `src/emu/audio_effects/filter.cpp:39-44` @ a2b6ba2d,
    /// the same lines @ mame0289), and MAME really
    /// does put one on each of the Phasor's two speakers.
    /// Implementation in AyPsgSynth.h.
    pom2::ay::DcBlocker dcL;
    pom2::ay::DcBlocker dcR;

    // ── Stereo ────────────────────────────────────────────────────────
    // [D] MAME gives the Phasor a second 2-channel speaker and splits the
    // chips by VIA pair (`a2mockingboard.cpp:192-208 @ mame0289`): ay1 and ay2 land
    // on channel 0 of their respective speakers, ay3 and ay4 on channel 1,
    // and both speakers are `.front()`, so the audible result is
    // LEFT = ay1+ay2 (the VIA1 pair) and RIGHT = ay3+ay4 (the VIA2 pair).
    // POM2 indexes the same pairing — `onViaPortBChange` routes VIA0 to
    // {ay_[0], ay_[1]} and VIA1 to {ay_[2], ay_[3]}.
    // [A] A real Phasor (tomcw, mb-audit issue #11): $Cn00's two AYs are on the
    // left, $Cn80's on the right.
    //
    // As on the Mockingboard, `right == nullptr` renders the mono
    // fold-down, which reproduces the old `/12` summed render exactly.
    // Audio-thread replay state (see PhasorCard.h, the stamped queue).
    uint8_t  liveRegs[4][kAyNumRegs] = {};
    bool     regsPrimed = false;
    uint64_t audioCursor = 0;
    double   cursorFrac = 0.0;
    pom2::AyEventRing<PhasorCard::AyRegEvent> pending{
        2 * PhasorCard::kMaxAyEvents};
    uint32_t lastSeenQueueGen = 0;
    /// The AY clock scale AT THE CURSOR — advanced by the stamped
    /// kRegClockScale events, not read from the card at CPU-now. Set true by
    /// applyEvent when it moves so the render loop re-derives its per-sample
    /// tick rate mid-buffer.
    int  liveClockScale  = 1;
    bool liveEchoStereo = false;
    bool clockScaleDirty = false;
    /// Smoothed output gain — see the note in MockingboardCard::AudioSrc.
    float gainRamp = 0.0f;
    // See Mockingboard's AudioSrc: power-on is not a transition.
    bool  gainPrimed = false;
    static constexpr float kGainRampSeconds = 0.005f;
    void applyEvent(const PhasorCard::AyRegEvent& e)
    {
        if (e.reg == PhasorCard::kRegClockScale) {
            const int s = (e.val & 0x7F) >= 1 ? (e.val & 0x7F) : 1;
            if (s != liveClockScale) { liveClockScale = s; clockScaleDirty = true; }
            liveEchoStereo = (e.val & 0x80) != 0;
            return;
        }
        if (e.chip >= 4) return;
        if (e.reg == PhasorCard::kRegAyReset) {
            std::memset(liveRegs[e.chip], 0, kAyNumRegs);   // as Ay3_8910::reset
            chip[e.chip].resetGenerators();
            return;
        }
        if (e.reg < kAyNumRegs) {
            liveRegs[e.chip][e.reg] = e.val;
            if (e.reg == 13) chip[e.chip].envRetrigger = true;
        }
    }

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

    // Reserved in setSampleRate, off the audio thread, and only ever grown
    // in render: a heap allocation inside the realtime callback is the
    // canonical source of underruns, and the device-buffer ladder
    // (AudioBufferPolicy.h) climbs 256 -> 1024 -> 2048 -> 4096 precisely
    // WHEN callbacks are already arriving late — so the old `resize` added an
    // allocation stall to a system that was underrunning. The Mockingboard,
    // the card this one was extracted from, has reserved it all along.
    static constexpr std::size_t kSpeechScratchReserve = 8192;
    std::vector<float> speechScratch[2];   // [0] left = ssi_[0], [1] right = ssi_[1]

    void render(float* left, float* right, int frameCount)
    {
        if (frameCount <= 0) return;
        const auto silence = [&]() {
            std::fill_n(left, frameCount, 0.0f);
            if (right) std::fill_n(right, frameCount, 0.0f);
        };
        const uint32_t sr = sampleRate.load(std::memory_order_relaxed);
        if (sr == 0) { silence(); return; }
        const bool  isMuted = muted.load(std::memory_order_relaxed);
        const float vol     = volume.load(std::memory_order_relaxed);

        // Snapshot the 4 register banks + counters + the clock scale AND
        // drain the cycle-stamped event queue under the parent mutex. The
        // banks the renderer reads are the audio thread's own `liveRegs`,
        // advanced by the stamped events as the cursor crosses them; the
        // snapshot only seeds them on the first fill and after a timeline
        // break (MockingboardCard::AudioSrc::render, same design).
        uint8_t  regSnap[4][kAyNumRegs];
        uint32_t resetCountSnap[4];
        uint32_t envWriteCountSnap[4];
        int      clockScaleSnap = 1;
        bool     echoStereoSnap = false;
        uint64_t latestEventCycle = 0;
        uint64_t cpuNowSnap       = 0;
        bool     timelineBroke    = false;
        // …and did the CHIPS go with it? invalidateAyTimeline(bool).
        bool     breakResetsGens  = true;
        {
            std::lock_guard<std::mutex> lk(parent->mtx_);
            if (parent->ayQueueGen_ == lastSeenQueueGen)
                for (int i = 0; i < 4; ++i)
                    parent->inspector_[i].publish(audioCursor, liveRegs[i], chip[i]);
            for (int ci = 0; ci < 4; ++ci) {
                std::memcpy(regSnap[ci],
                            parent->ay_[ci]->regs, kAyNumRegs);
                resetCountSnap[ci]    = parent->ayResetCount_[ci];
                envWriteCountSnap[ci] = parent->ayEnvWriteCount_[ci];
            }
            clockScaleSnap = parent->clockScale();
            echoStereoSnap = parent->mode_ == PH_EchoPlus;
            cpuNowSnap = parent->busNow_;   // bus time, as the stamps
            if (parent->ayQueueGen_ != lastSeenQueueGen) {
                lastSeenQueueGen = parent->ayQueueGen_;
                pending.clear();
                timelineBroke = true;
                breakResetsGens = parent->ayBreakResetsGens_;
            }
            pending.appendAndClear(parent->ayEvents_);
            latestEventCycle = parent->latestAyEventCycle_.load(
                std::memory_order_relaxed);
        }

        if (!regsPrimed || timelineBroke) {
            std::memcpy(liveRegs, regSnap, sizeof(liveRegs));
            regsPrimed = true;
            if (timelineBroke) {
                // Full generator reset (tone, noise LFSR, envelope), as on
                // /RESET — MAME ay8910_reset_ym, MockingboardCard alike —
                // but ONLY when the chips went with the timeline. A rewind
                // restores the banks and must not re-attack the envelopes.
                for (int ci = 0; ci < 4; ++ci) {
                    if (breakResetsGens) chip[ci].resetGenerators();
                    else pom2::ay::settleRestoredEnvelope(chip[ci], liveRegs[ci], parent->ayVoicing(ci));
                }
                audioCursor = 0;
                cursorFrac  = 0.0;
            }
            // A break (or the first fill) re-anchors on the CPU-side truth,
            // which is where the live mode is too.
            liveClockScale = clockScaleSnap;
            liveEchoStereo = echoStereoSnap;
        }
        const double cyclesPerSample =
            replayClockHz() / static_cast<double>(sr);   // paced bus-tick stamps
        // Jitter buffer: the cursor trails the producer by two 20 ms bursts
        // and is re-anchored when it starves or catches up.
        const uint64_t burst = static_cast<uint64_t>(
            replayClockHz() / 50.0);
        // Plus this callback's own span: the whole buffer is rendered at
        // once, so the backlog must cover it or its tail renders ahead of
        // the producer. Negligible at a desktop's 256 frames; ~43 ms with
        // the browser's 2048-frame ScriptProcessor (AudioDevice.cpp).
        const uint64_t span = static_cast<uint64_t>(
            cyclesPerSample * static_cast<double>(frameCount));
        const uint64_t targetLag = 2 * burst + span;
        const uint64_t producerNow =
            (cpuNowSnap > latestEventCycle) ? cpuNowSnap : latestEventCycle;
        if (producerNow > targetLag) {
            const uint64_t desired = producerNow - targetLag;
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
        while (!pending.empty() && pending.front().cycle <= audioCursor) {
            applyEvent(pending.front());
            pending.pop_front();
        }
        size_t nextEvent = 0;
        // The counters are consumed by the stamped stream now (a /RESET is
        // an event, an R13 store sets envRetrigger in applyEvent); keep them
        // current so a later timeline break does not replay stale ones.
        for (int ci = 0; ci < 4; ++ci) {
            chip[ci].lastSeenResetCount    = resetCountSnap[ci];
            chip[ci].lastSeenEnvWriteCount = envWriteCountSnap[ci];
        }

        const float gainTarget = isMuted ? 0.0f : vol;
        if (!gainPrimed) { gainRamp = gainTarget; gainPrimed = true; }
        // Host mute changes only the gain. Keep generators, filters and
        // queued mode/register events advancing through the silent interval.
        const float gainStep =
            1.0f / (kGainRampSeconds * static_cast<float>(sr));

        // Base clock/8 ticks covered by one output sample. Phasor-native
        // mode doubles the AY chip clock (clockScale == 2), so every
        // counter ticks twice as fast per audio sample -> registers
        // produce notes one octave up.
        //
        // Derived from replayClockHz() = the bus clock × the speed menu's k
        // (see MockingboardCard::AudioSrc): the AY's pin-20 CLOCK is the
        // slot's phase-0 line, so a PAL machine clocks these chips at 1 015 625 Hz.
        // Synthesising PAL music at the NTSC rate put every note 0.699 %
        // sharp = 12.05 cents.
        // ...and the scale is the one AT THE CURSOR (advanced by the stamped
        // kRegClockScale events), not `clockScale()` at CPU-now, which is up
        // to two bursts (~40 ms) ahead of what is being rendered.
        float ticksPerSample    = 0.0f;
        float invTicksPerSample = 0.0f;
        const auto deriveTicks = [&]() {
            // Phase 0, not the CPU clock: a TransWarp speeds the 6502 up
            // and leaves the AYs' CLOCK pin alone (MockingboardCard note).
            // Times the speed menu's pacing k, as the replay cursor is: x2
            // is an octave up as well as twice the tempo (HostPacing.h).
            ticksPerSample = static_cast<float>(
                replayClockHz() / 8.0
                * static_cast<double>(liveClockScale)
                / static_cast<double>(sr));
            invTicksPerSample =
                (ticksPerSample > 0.0f) ? (1.0f / ticksPerSample) : 0.0f;
            clockScaleDirty = false;
        };
        deriveTicks();
        // AY-3-8910 or -8913 counters (AUDIO-014), read once a buffer.
        const pom2::ay::Voicing voicing[4] = {
            parent->ayVoicing(0), parent->ayVoicing(1),
            parent->ayVoicing(2), parent->ayVoicing(3) };
        dcL.setRate(sr);
        dcR.setRate(sr);

        // One SSI263 per side. [B] Applied Engineering, Phasor User's Manual
        // v1.1 (text layer) p. 6: "will speak only from channel B"; p. 24:
        // the empty socket "is for a channel A speech synthesizer". The
        // fitted chip is ssi_[0]: [C] AE's TTS writes $Cs40-$Cs44, [A] tomcw,
        // mb-audit #36, a real card: "Phasor bottom = $Cs40". ssi_[1] is the
        // second socket, always populated here, silent until written.
        // [B] p. 5 (text layer): "The upper connector is channel A; the lower
        // is channel B".
        // [F] That B is VIA1's side, POM2's left: p. 17 gives B to chips 1
        // and 3, VIA1's pair in COMPOSER's numbering, but p. 25 repeats it
        // for Sound Builder, which numbers that pair 1 and 2. Settled by:
        // which jack sounds for a tone on $Cn00's AY.
        // Both voices run on the PSGs' cursor; host mute is only the gain.
        // GROW-only: a `resize` down and back up is still a reallocation, and
        // this runs on the realtime audio thread. See kSpeechScratchReserve.
        for (auto& s : speechScratch) {
            if (s.size() < static_cast<std::size_t>(frameCount))
                s.resize(static_cast<std::size_t>(frameCount));
            std::fill(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(frameCount), 0.0f);
        }
        {
            std::lock_guard<std::mutex> lk(parent->mtx_);
            for (int c = 0; c < 2; ++c)
                parent->ssi_[c].fillAudioTimed(speechScratch[c].data(), frameCount, sr,
                    static_cast<double>(audioCursor) + cursorFrac, cyclesPerSample,
                    pacing());
        }

        for (int i = 0; i < frameCount; ++i) {
            // The cursor walks the emulated clock one output sample at a
            // time. A sample is SPLIT at each register write inside it (bug
            // hunt #19) so the write lands at its own sub-sample position;
            // the exception is a clock-scale event (a mode switch), which
            // changes `ticksPerSample` for the sample as a whole and is
            // therefore applied the old way, before any of it is integrated.
            const double sampleStart =
                static_cast<double>(audioCursor) + cursorFrac;
            cursorFrac += cyclesPerSample;
            const uint64_t whole = static_cast<uint64_t>(cursorFrac);
            audioCursor += whole;
            cursorFrac  -= static_cast<double>(whole);
            std::size_t evFirst = nextEvent;
            bool scaleInSample = false;
            while (nextEvent < pending.size() &&
                   pending[nextEvent].cycle <= audioCursor) {
                if (pending[nextEvent].reg == PhasorCard::kRegClockScale)
                    scaleInSample = true;
                ++nextEvent;
            }
            const std::size_t evLast = nextEvent;
            if (scaleInSample) {
                for (std::size_t k = evFirst; k < evLast; ++k)
                    applyEvent(pending[k]);
                evFirst = evLast;        // nothing left to segment on
            }
            if (clockScaleDirty) deriveTicks();
            // Index 0 = left (VIA0's pair, ay_[0..1]), 1 = right (VIA1's
            // pair, ay_[2..3]).
            float side[2] = { 0.0f, 0.0f };
            for (int ci = 0; ci < 4; ++ci) {
                // Box-integrate the mixer across the ~2.9 base ticks this
                // output sample spans, instead of point-sampling it once
                // at the end. See AyPsgSynth.h for why: the old loop threw
                // away the sub-sample edge position it had just computed,
                // which folded every harmonic above Nyquist back into the
                // audible band.
                float  acc      = 0.0f;
                double segStart = 0.0;
                for (std::size_t k = evFirst; k < evLast; ++k) {
                    const auto& e = pending[k];
                    if (e.chip != ci) continue;
                    double pos = (static_cast<double>(e.cycle) - sampleStart)
                                 / cyclesPerSample;
                    if (pos < segStart) pos = segStart;
                    if (pos > 1.0)      pos = 1.0;
                    acc += pom2::ay::integrateChipTicks(
                        chip[ci], liveRegs[ci],
                        static_cast<float>(ticksPerSample * (pos - segStart)),
                        voicing[ci]);
                    applyEvent(e);
                    segStart = pos;
                }
                acc += pom2::ay::integrateChipTicks(
                    chip[ci], liveRegs[ci],
                    static_cast<float>(ticksPerSample * (1.0 - segStart)),
                    voicing[ci]);
                side[ci >> 1] += acc * invTicksPerSample;
            }
            // 2 chips x 3 channels x peak 1.0 = 6.0 per side. Headroom-safe
            // and strictly LINEAR — see the matching note in
            // Mockingboard.cpp for why the `tanh` soft knee tried here on
            // 2026-08-01 was reverted (it distorted any mix that used more
            // than one AY). The mono fold-down below restores the `/12` the
            // 4-chip summed render used.
            // DC blocker: the AY channel model is unipolar, so gating
            // channels on and off steps the offset.
            if (gainRamp < gainTarget)
                gainRamp = std::min(gainTarget, gainRamp + gainStep);
            else if (gainRamp > gainTarget)
                gainRamp = std::max(gainTarget, gainRamp - gainStep);
            // (Echo+ chip selects are active low: [A] AppleWin Mockingboard.cpp:286 @
            // 3f2fe6612d, "confirmed on real Phasor h/w"; its issue #1192 said high first.)
            // Echo+ adds the second VIA's pair to the left; the first pair, no
            // longer addressable, keeps sounding there. [A] A real Phasor
            // (tomcw, mb-audit issue #11, 2023-02-25; AppleWin issue #1197,
            // "E+ is silent (wrong)"). [D] AppleWin 3f2fe6612d
            // Mockingboard.cpp:577-584 replaces the left instead. [F] The ratio.
            const float l = dcL.process((side[0] + (liveEchoStereo ? side[1] : 0.0f)) * (1.0f / 6.0f) + 0.5f * speechScratch[0][i]) * gainRamp;
            const float r = dcR.process(side[1] * (1.0f / 6.0f) + 0.5f * speechScratch[1][i]) * gainRamp;
            if (right) { left[i] = l; right[i] = r; }
            else       { left[i] = 0.5f * (l + r); }
        }
        pending.eraseFront(nextEvent);
        // Bound the jitter buffer the way MockingboardCard::AudioSrc does:
        // if this thread ever stops consuming (device closed, starvation)
        // the CPU side would otherwise grow it without limit. Drop by
        // APPLYING, so the register bank stays coherent with the CPU side.
        if (pending.size() > kMaxAyEvents) {
            const size_t drop = pending.size() - kMaxAyEvents;
            for (size_t k = 0; k < drop; ++k) applyEvent(pending[k]);
            pending.eraseFront(drop);
        }
    }
};

// ─── PhasorCard ───────────────────────────────────────────────────────────

PhasorCard::PhasorCard(int slotNum)
    : slot_(slotNum)
{
    via_[0] = std::make_unique<pom2::Via6522>();
    via_[1] = std::make_unique<pom2::Via6522>();
    for (int i = 0; i < 4; ++i) ay_[i] = std::make_unique<pom2::Ay3_8910>();
    audio_  = std::make_unique<AudioSrc>(this);
    onPowerCycle();
}

PhasorCard::~PhasorCard() = default;

void PhasorCard::onUnplug()
{
    // SlotBus auto-releases pending IRQ on detach.
}

// ─── Rewind / snapshot ──────────────────────────────────────────────────────
// The VIAs, AYs and SSI263APs plus the Phasor mode soft-switch
// (it changes address decode + AY clock scale). Self-describing blob.
void PhasorCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    using namespace pom2::byteio;
    std::lock_guard<std::mutex> lk(mtx_);
    // v3 adds two SSI263 sections; v2 added VIA portAIn.
    putU8(out, 'P'); putU8(out, 'H'); putU8(out, 'S'); putU8(out, 3);  // magic + ver
    putU8(out, static_cast<uint8_t>(mode_));
    uint8_t present = 0;
    if (via_[0]) present |= 0x01;
    if (via_[1]) present |= 0x02;
    for (int i = 0; i < 4; ++i) if (ay_[i]) present |= static_cast<uint8_t>(0x04 << i);
    present |= 0xC0; // v3: primary and secondary SSI263AP sections
    putU8(out, present);
    if (via_[0]) via_[0]->appendSnapshot(out);
    if (via_[1]) via_[1]->appendSnapshot(out);
    for (int i = 0; i < 4; ++i) if (ay_[i]) ay_[i]->appendSnapshot(out);
    for (const auto& chip : ssi_) chip.appendSnapshot(out);
}

// A replay's check: the blob less what MockingboardCard::appendReplayWitness
// leaves out, for the same reasons (the 6522s' PB7 / port-A latch, the AYs'
// strobe counters, the SSI263s' playback cursors). The mode latch first: it
// decides which chip a program's next access reaches.
void PhasorCard::appendReplayWitness(std::vector<uint8_t>& out) const
{
    std::lock_guard<std::mutex> lk(mtx_);
    out.push_back(static_cast<uint8_t>(mode_));
    for (const auto& via : via_) if (via) via->appendSnapshot(out);
    for (const auto& ay : ay_)   if (ay)  ay->appendWitness(out);
    for (const auto& chip : ssi_) chip.appendWitness(out);
}

void PhasorCard::appendReplayPacing(std::vector<uint8_t>& out) const
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (ssi_[0].anchorsUniform() && ssi_[1].anchorsUniform()) return;
    uint64_t a[pom2::Ssi263::kAnchorWords], b[pom2::Ssi263::kAnchorWords];
    ssi_[0].getAnchors(a);
    ssi_[1].getAnchors(b);
    pom2::putReplayPacing(out, "PHA", {a[0], a[1], a[2], a[3], a[4], b[0], b[1], b[2], b[3], b[4]});
}

void PhasorCard::loadReplayPacing(const uint8_t* data, std::size_t len)
{
    uint64_t w[2 * pom2::Ssi263::kAnchorWords];
    if (!pom2::getReplayPacing(data, len, "PHA", w, 2 * pom2::Ssi263::kAnchorWords)) return;
    std::lock_guard<std::mutex> lk(mtx_);
    ssi_[0].setAnchors(w);
    ssi_[1].setAnchors(w + pom2::Ssi263::kAnchorWords);
}

void PhasorCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    std::lock_guard<std::mutex> lk(mtx_);
    pom2::byteio::Reader r(data, len);
    if (!r.has(6)) return;
    if (r.u8() != 'P' || r.u8() != 'H' || r.u8() != 'S') return;
    // v1 blobs carry 24-byte VIA sections, v2 carry 25 (portAIn added
    // 2026-07-30 for the AY read-bus latch). The layout change must bump
    // this byte, or an old snapshot's every later field shifts by one.
    const uint8_t blobVer = r.u8();
    if (blobVer != 1 && blobVer != 2 && blobVer != 3) return;
    const std::size_t viaBytes = (blobVer >= 2)
        ? pom2::Via6522::kSnapshotBytes : pom2::Via6522::kSnapshotBytesV1;
    // Range, not a whitelist of the three NAMED modes. `applyModeSwitch`
    // builds this byte out of the ADDRESS low three bits ($C0(8+s)X, bit 3 =
    // clear-then-OR), so every value 0-7 is a state the guest can latch — one
    // READ of $C0n1 leaves it at 1. Rejecting the un-named values threw away
    // the WHOLE blob (both 6522s, all four AYs, the timers and the IRQ line)
    // and left the card sitting on its live state through every rewind frame.
    // Undefined values select no VIA but still retain a real mode latch;
    // restoring one must reproduce the machine that captured it.
    const uint8_t mode = r.u8();
    if (mode > PH_EchoPlus) return;   // 0-7 is all applyModeSwitch can latch
    const uint8_t present = r.u8();
    std::size_t required = 6 +
        ((present & 0x01) ? viaBytes : 0) +
        ((present & 0x02) ? viaBytes : 0);
    for (int i = 0; i < 4; ++i)
        if (present & (0x04 << i)) required += pom2::Ay3_8910::kSnapshotBytes;
    if (blobVer >= 3)
        for (int i = 0; i < 2; ++i)
            if (present & (0x40 << i)) required += pom2::Ssi263::kSnapshotBytes;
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
    // Only an accepted restore can replace the audio timeline. An ignored
    // foreign/short blob must preserve queued writes and reset strobes too.
    invalidateAyTimeline(/*resetChips=*/false);
    ayResetHeld_[0] = ayResetHeld_[1] = ayResetHeld_[2] = ayResetHeld_[3] = false;
    mode_ = static_cast<Mode>(mode);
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
    if ((present & 0x01) && !loadVia(via_[0])) return;
    if ((present & 0x02) && !loadVia(via_[1])) return;
    for (int i = 0; i < 4; ++i)
        if ((present & (0x04 << i)) && !loadAy(ay_[i])) return;

    for (int i = 0; i < 2; ++i) {
        if (blobVer >= 3 && (present & (0x40 << i))) {
            ssi_[i].loadSnapshot(r.p + r.pos);
            r.pos += pom2::Ssi263::kSnapshotBytes;
        } else {
            // Legacy snapshots predate speech; discard live future speech.
            ssi_[i].reset();
        }
    }

    // ── Re-anchor the derived state the restore just invalidated ────────
    // Three things the Phasor was missing that MockingboardCard already
    // does at the end of ITS loadSnapshotState:
    //
    //  1. `lastSyncCycle_` is an ABSOLUTE emuCycles stamp and is not in the
    //     blob (it would be meaningless there — what matters is the restored
    //     CPU counter). Left alone, a snapshot taken LATER than the live
    //     machine leaves the stamp in the past and the next lazy sync
    //     advances both 6522s by the whole gap in one `advance()` — a burst
    //     of phantom T1 underflows and IRQs. Re-anchor it on the machine we
    //     have actually landed on. (A BACKWARDS jump was already survivable:
    //     `syncToCpuCycleAt` pins the stamp down. Forwards was not.)
    //  2. `ayResetCount_` is bumped as telemetry; the audio thread learns of
    //     the restore through `invalidateAyTimeline(false)` (ayQueueGen_),
    //     which re-primes its register banks. History: it used to re-seed
    //     only when the counter CHANGED against `lastSeenResetCount`.
    //     Restored registers with an unchanged counter meant the synth kept
    //     playing the pre-restore note — bump, don't assign (see onReset).
    //  3. The restored IFR/IER may not match the IRQ line the card is
    //     currently driving on the slot bus, and nothing else re-evaluates
    //     it until the next VIA access — which a guest waiting in its IRQ
    //     handler never makes.
    // The TRUE now: a restore runs between instructions, where
    // getCycleCountNow() still counts the live machine's last one (bug hunt
    // 2026-11-17; the same correction as resetCard and advanceCycles).
    lastSyncCycle_ = cpu_ ? cpu_->getCycleCountNow() -
        static_cast<uint64_t>(std::max(0, cpu_->getCurrentInstructionCycles())) : 0;
    busNow_ = lastSyncCycle_;
    for (int i = 0; i < 4; ++i) ++ayResetCount_[i];
    updateIrq();
}

// As MockingboardCard::onTimeJump: a file snapshot that moves the clock
// forward restores no record of this card, and the next sync handed the
// 6522s the whole gap.
void PhasorCard::onTimeJump()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!cpu_) return;
    const uint64_t now = cpu_->getCycleCountNow() -
        static_cast<uint64_t>(std::max(0, cpu_->getCurrentInstructionCycles()));
    if (now <= lastSyncCycle_) return;
    lastSyncCycle_ = now;
    busNow_ = lastSyncCycle_;
    updateIrq();
}

void PhasorCard::onReset() { resetCard(false); }
void PhasorCard::onPowerCycle() { resetCard(true); }

void PhasorCard::resetCard(bool powerCycle)
{
    std::lock_guard<std::mutex> lk(mtx_);
    // RESET between two instructions: Memory has already counted the last
    // one, M6502 still carries its cycles, so getCycleCountNow() overshoots
    // "now" by them — the correction advanceCycles applies (same fix as MockingboardCard::resetCard). The 6522 keeps
    // its counters and latches through RES ([B] W65C22 data sheet § 3.9,
    // Via6522.h), so on a warm reset they are caught up to the TRUE now
    // first, and the card re-anchors there. Re-anchoring on the overshoot
    // left every free-running T1/T2 2-7 cycles behind the CPU for good
    // (bug hunt 2026-11-17).
    const uint64_t now = cpu_ ? cpu_->getCycleCountNow() -
        static_cast<uint64_t>(std::max(0, cpu_->getCurrentInstructionCycles())) : 0;
    if (cpu_ && !powerCycle) syncToCpuCycleAt(now);
    invalidateAyTimeline();   // the CPU-side banks change out of band here
    ayResetHeld_[0] = ayResetHeld_[1] = ayResetHeld_[2] = ayResetHeld_[3] = false;
    // RESET reaches the SSI263s' pin 18 here. [A] tomcw, on a real Phasor:
    // "RESET is connected to pin 18" (AppleWin issue #175); mb-audit v1.61,
    // whose reset tests expect it, run with two SSI263AP (issue #47,
    // 2026-09-14). An SSI263P plays on instead, "a bug with SSI263P chips"
    // (#175): the AP is the part modelled.
    for (auto& chip : ssi_) chip.reset(powerCycle);
    via_[0]->reset(powerCycle);
    via_[1]->reset(powerCycle);
    for (int i = 0; i < 4; ++i) ay_[i]->reset();
    // [A] RESET "resets Phasor's GAL" to Mockingboard mode (tomcw, AppleWin #175).
    mode_ = PH_Mockingboard;
    assertIrq(false);
    lastSyncCycle_ = now;
    busNow_ = lastSyncCycle_;
    viaWriteCount_[0] = viaWriteCount_[1] = 0;
    for (int i = 0; i < 4; ++i) {
        ayWriteCount_[i]    = 0;
        ayEnvWriteCount_[i] = 0;
    }
    // BUMP, don't zero — the same contract MockingboardCard::onReset
    // documents. The counter is telemetry today: the reset reaches the audio
    // thread through `invalidateAyTimeline()` above (ayQueueGen_). History:
    // the audio thread re-seeded a chip's generators only when
    // `ayResetCount_[ci]` CHANGED against `lastSeenResetCount`; assigning 0
    // is a no-op whenever the counter is already 0, which is every reset that
    // is not preceded by an AY reset strobe (a second F12, or a cold boot on
    // a driver that never strobes). The CPU-side `ay_[i]->reset()` above then
    // cleared the register bank while the audio thread kept the old tone and
    // the card held its last note through the reset — verbatim the symptom
    // the Mockingboard fix was written to remove, reintroduced here in the
    // sibling. Zeroing also made the counter non-monotonic, which is what let
    // the two implementations diverge silently.
    for (int i = 0; i < 4; ++i) ++ayResetCount_[i];
}

AudioSource* PhasorCard::audioSource() { return audio_.get(); }

void PhasorCard::setSampleRate(uint32_t hz)
{
    if (hz == 0) hz = kAudioSampleRate;
    audio_->sampleRate.store(hz, std::memory_order_relaxed);
}

void PhasorCard::setVolume(float v)
{
    if (v < 0.0f) v = 0.0f;
    if (v > 2.0f) v = 2.0f;
    audio_->volume.store(v, std::memory_order_relaxed);
}

float PhasorCard::getVolume() const
{
    return audio_->volume.load(std::memory_order_relaxed);
}

void PhasorCard::setMuted(bool m)
{
    audio_->muted.store(m, std::memory_order_relaxed);
}

bool PhasorCard::isMuted() const
{
    return audio_->muted.load(std::memory_order_relaxed);
}

// Machine time excludes menu pacing but retains hardware acceleration.
void PhasorCard::setMachineCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    std::lock_guard<std::mutex> lk(mtx_);
    busClock_.setCpuClock(hz);
    if (audio_) {
        audio_->machineCpuClockHz.store(hz, std::memory_order_relaxed);
        audio_->pacingK.store(pom2::hostPacing(audio_->cpuClockHz.load(std::memory_order_relaxed), hz),
                              std::memory_order_relaxed);
    }
    for (auto& chip : ssi_) chip.setCpuClockHz(hz);   // see setCpuClock
}

// Paced CPU time remains the conversion used by audio. The SSI263s' phoneme
// timers count their XCK (phase 0) in the MACHINE clock once one is given,
// as MockingboardCard's does: the speed menu's pacing reaches neither the
// guest's time nor the record.
void PhasorCard::setCpuClock(double hz)
{
    if (!(hz > 0.0)) return;
    if (audio_) audio_->cpuClockHz.store(hz, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(mtx_);
    busClock_.setCpuClock(hz);
    if (!(audio_ && audio_->machineCpuClockHz.load(std::memory_order_relaxed) > 0.0))
        for (auto& chip : ssi_) chip.setCpuClockHz(hz);
}

// Slot phase 0: the AYs' CLOCK pin and the 6522s' timer clock, which an
// accelerator does not raise. Same body as MockingboardCard::setStandardClock.
void PhasorCard::setStandardClock(double hz)
{
    if (!(hz > 0.0)) return;
    if (audio_) audio_->busClockHz.store(hz, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(mtx_);
    busClock_.setBusClock(hz);
    for (auto& chip : ssi_) chip.setXckHz(hz);   // the SSI263s' XCK is phase 0 too
}

// CPU cycles -> phase-0 ticks for both VIAs (MockingboardCard::advanceVias).
// Caller holds `mtx_`.
void PhasorCard::advanceVias(uint64_t cpuCycles)
{
    // Independent speech oscillator: CPU-clock conversion, never native AY 2x.
    // [D] AppleWin SSI263.cpp SetSpeechIRQ: MB CA1, native direct IRQ —
    // 6c579da5bd94:806-844, unchanged at 3f2fe6612d:683-736 (re-read 2026-11-29).
    const int speechCycles = static_cast<int>(std::min<uint64_t>(cpuCycles, 0x7FFFFFFF));
    for (int i = 0; i < 2; ++i) {
        const bool request = ssi_[i].aRequest();
        ssi_[i].advance(speechCycles);
        if (mode_ == PH_Mockingboard && !request && ssi_[i].aRequest()
            && ssi_[i].irqEnabled())
            via_[1 - i]->setCa1NegativeEdge();
    }
    const uint64_t ticks = busClock_.busTicks(cpuCycles);
    busNow_ += ticks;
    // The VIAs' `advance()` takes an int; clamp to a sane upper bound
    // (the VIAs are synced at least once per instruction, so anything beyond a
    // few million here means our sync clock got desynchronised) — without
    // it a desync would truncate/overflow the int cast.
    const int step = (ticks > 0x7FFFFFFFu) ? 0x7FFFFFFF
                                           : static_cast<int>(ticks);
    if (step <= 0) return;
    via_[0]->advance(step);
    via_[1]->advance(step);
}

// ─── VIA lazy-sync (same pattern as MockingboardCard) ────────────────────

void PhasorCard::syncToCpuCycle()
{
    if (!cpu_) return;
    // +1: the bus access lands on the FINAL (data) cycle of the
    // instruction, which `getCycleCountNow()` (= cycleCounter + cpu.cycles)
    // does not yet count — a real 6522 has already decremented T1/T2 on that
    // φ2. Without it every MMIO read sampled its VIA counter one too high,
    // wrapping a free-running T1 phase measurement $00 -> $FF. Full rationale
    // (and the OLDSKOOL FORT ET VERT crash it caused) in
    // `MockingboardCard::syncToCpuCycle`; the Phasor runs the same two 6522s
    // behind the same lazy-sync, so it needs the same correction.
    // NOTE: there is no `phasor_t1_irq_phase` ctest — the name this comment
    // used to give resolves to nothing. The equivalent is
    // `mockingboard_t1_irq_phase` (same VIA, same lazy-sync data-cycle fix);
    // `phasor_card_smoke` covers this card's own register decode.
    syncToCpuCycleAt(cpu_->getCycleCountNow() + 1);
}

void PhasorCard::syncToCpuCycleAt(uint64_t now)
{
    if (now <= lastSyncCycle_) {
        // A large backwards jump is the cycle counter rolled back under us
        // (rewind, setCycleCounter): the stamped stream no longer describes
        // the machine. Same threshold as MockingboardCard.
        constexpr uint64_t kTimelineBreakCycles = 1024;
        if (lastSyncCycle_ - now > kTimelineBreakCycles) {
            invalidateAyTimeline();
            for (auto& chip : ssi_) chip.invalidateTimeline();   // its queue too
        }
        // Defensive rewind (mirrors MockingboardCard::syncToCpuCycleAt):
        // the end-of-step batch path passes (getCycleCountNow() - cycles),
        // which can be < lastSyncCycle_ if a mid-instruction MMIO access
        // already synced past that point. Pin lastSyncCycle_ to the
        // smaller value so the next syncs the freshly-elapsed delta and
        // doesn't no-op every batch tick.
        rewindBusNow(lastSyncCycle_ - now);
        lastSyncCycle_ = now;
        // The line still has to be re-evaluated: `updateIrq()` is what
        // publishes IFR&IER onto the slot bus, and an MMIO access that
        // cleared an interrupt flag and then took this early-out left the
        // card asserting IRQ with nothing pending (or the reverse).
        updateIrq();
        return;
    }
    advanceVias(now - lastSyncCycle_);
    lastSyncCycle_ = now;
    updateIrq();
}

// Full-page VIA selection. Caller holds mtx_.
int PhasorCard::viaSelect(uint8_t low8) const
{
    // [D] AppleWin 6c579da5bd94 Mockingboard.cpp:683-692,780-790.
    // Decode the address bits over the whole page, without MAME's range
    // gate. Echo+ maps the second VIA into every 16-byte window. [A] A real Phasor
    // (tomcw, mb-audit issue #11): the first VIA "isn't accessible" there.
    if (mode_ == PH_Mockingboard) return (low8 & 0x80) ? 0x2 : 0x1;
    if (mode_ == PH_Phasor) return ((low8 & 0x80) >> 6) | ((low8 & 0x10) >> 4);
    return mode_ == PH_EchoPlus ? 0x2 : 0;
}

// ─── Slot ROM ($Cs00-$CsFF) — dual VIA decode ────────────────────────────

uint8_t PhasorCard::slotRomRead(uint8_t low8)
{
    std::lock_guard<std::mutex> lk(mtx_);
    syncToCpuCycle();
    // SSI263 drives D7 only. Other bits retain the floating bus value.
    const int viaSel = viaSelect(low8);
    uint8_t out = 0;
    if (viaSel & 0x1) out |= via_[0]->read(low8 & 0x0F);
    if (viaSel & 0x2) out |= via_[1]->read(low8 & 0x0F);
    if (!viaSel) out = openBus();
    // [A] A real Phasor: tomcw's $Cs map, AppleWin issue #175, and mb-audit
    // T263_9 (A at A6, B at A5). [D] AppleWin 6c579da5bd94 Mockingboard.cpp:698-711: reads need
    // A7=A4=0. At $60 both select: follow reference secondary precedence.
    if (mode_ == PH_Phasor && !(low8 & 0x90) && (low8 & 0x60)) {
        if (low8 & 0x40) out = (out & 0x7F) | ssi_[0].read(low8 & 7);
        if (low8 & 0x20) out = (out & 0x7F) | ssi_[1].read(low8 & 7);
    }
    updateIrq();
    return out;
}

void PhasorCard::slotRomWrite(uint8_t low8, uint8_t v)
{
    std::lock_guard<std::mutex> lk(mtx_);
    syncToCpuCycle();
    // Broadcast to every selected VIA; undecoded offsets are dropped.
    const int viaSel = viaSelect(low8);
    for (int chip = 0; chip < 2; ++chip) {
        if (!(viaSel & (1 << chip))) continue;
        const uint8_t events = via_[chip]->write(low8 & 0x0F, v);
        ++viaWriteCount_[chip];
        // Port A / Port B output change triggers AY routing.
        if (events & 0x03) onViaPortBChange(chip);
    }
    // Write selects are A6/A5 alone, including aliases sharing a VIA.
    // [A] A real Phasor, AppleWin issue #175 (tomcw): B at b5=1, A at b6=1,
    // both at $Cs60. [D] AppleWin 6c579da5bd94 Mockingboard.cpp:800-819.
    if (mode_ == PH_Mockingboard || mode_ == PH_Phasor) {
        for (int i = 0; i < 2; ++i) {
            if (!(low8 & (i == 0 ? 0x40 : 0x20))) continue;
            ssi_[i].prepareTimedPlayback();
            ssi_[i].write(low8 & 7, v);
            // busNow_, not lastSyncCycle_: the render cursor is anchored to
            // busNow_ and paced at the bus clock, so a CPU-clock stamp runs
            // away from it under any accelerator and the speech never plays.
            // See the Mockingboard's copy of this call for the long form.
            ssi_[i].queuePlaybackEvent(low8 & 7, v, busNow_);
        }
    }
    updateIrq();
}

// ─── Device select ($C0(8+s)X) — mode soft-switch ────────────────────────

uint8_t PhasorCard::deviceSelectRead(uint8_t low4)
{
    // Real Phasor mode-switch responds to BOTH reads and writes, with
    // identical bit decoding (the address — not the data — drives the
    // mode). The read returns the FLOATING BUS, and both references say so:
    // [D] MAME's `a2bus_phasor_device::read_c0nx` ends on `return
    // get_open_bus();` (a2mockingboard.cpp:576 @ a2b6ba2d; $FF at
    // mame0289), AppleWin's `PhasorIOInternal` on `return
    // MemReadFloatingBus(...)`. POM2 answered a hard $FF until 2026-09-12,
    // as MAME itself did up to mame0289. Returning the
    // mode value, as POM2 did before that, gave detection routines a
    // readable register real hardware does not have.
    applyModeSwitch(low4);
    return openBus();
}

void PhasorCard::deviceSelectWrite(uint8_t low4, uint8_t /*v*/)
{
    applyModeSwitch(low4);
}

void PhasorCard::applyModeSwitch(uint8_t offset)
{
    std::lock_guard<std::mutex> lk(mtx_);
    // The mode carries the AY CLOCK SCALE, and the scale is a timeline
    // quantity: stamp it like a register write so the audio thread applies
    // it where it happened instead of two bursts (~40 ms) early. Sync first
    // — nothing else on this path advances `lastSyncCycle_`, and an event
    // stamped in the past is applied by the render loop's front-drain on the
    // very next fill, which is the bug all over again.
    syncToCpuCycle();
    const int before = clockScale();
    const bool wasEcho = mode_ == PH_EchoPlus;
    const Mode oldMode = mode_;
    uint8_t m = static_cast<uint8_t>(mode_);
    if (offset & 0x8) m &= ~0x7;      // bit 3 clears mode bits 2:0
    m |= (offset & 0x7);              // OR in low 3 bits
    mode_ = static_cast<Mode>(m);
    // Re-publish a pending request when changing its interrupt route.
    // [A] A real Phasor: AppleWin issue #175 and mb-audit T263_8 (tomcw).
    // [D] AppleWin SSI263.cpp SetCardMode — 6c579da5bd94:852-869, unchanged at
    // 3f2fe6612d:740-758 (re-read 2026-11-29).
    if (mode_ != oldMode && mode_ == PH_Mockingboard)
        for (int i = 0; i < 2; ++i)
            if (ssi_[i].aRequest() && ssi_[i].irqEnabled() && !ssi_[i].powerDown())
                via_[1 - i]->setCa1NegativeEdge();
    updateIrq();
    const int after = clockScale();
    const bool echo = mode_ == PH_EchoPlus;
    if (after != before || echo != wasEcho)
        queueAyEvent(0, kRegClockScale, static_cast<uint8_t>(after | (echo ? 0x80 : 0)));
}

// ─── AY routing ──────────────────────────────────────────────────────────

void PhasorCard::onViaPortBChange(int viaIdx)
{
    // The two AY chips controlled by this VIA. VIA0 → {AY0, AY1};
    // VIA1 → {AY2, AY3}. Index 0 = primary, 1 = secondary.
    const int ayBase = (viaIdx == 0) ? 0 : 2;

    auto& v  = *via_[viaIdx];
    // PA *pins*, not the output latch — undriven bits float high. See the
    // MAME citation in MockingboardCard::onViaPortBChange (same wiring, [D]
    // `6522via.cpp:584-588 @ mame0289 output_pa()` = `(m_out_a & m_ddr_a) | ~m_ddr_a`).
    const uint8_t pa = v.readPortA();
    // ...and PB likewise (`output_pb()`, :613-621, = `(m_out_b & m_ddr_b) | ~m_ddr_b`).
    // Here it decides two things at once: PB2 is /RESET, and PB3/PB4 are the
    // ACTIVE-LOW chip selects, so reading an undriven pin as 0 both wiped the
    // pair and reported "select BOTH" where the board selects neither.
    const uint8_t pb = v.readPortB();

    // PB2 directly drives BOTH AY /RESET pins, independently of mode and
    // chip select.
    // [A] (by report) a real Phasor under mb-audit: /RESET resets both AYs
    //     of a 6522 whatever the mode and the selects (AppleWin GH#1197; the
    //     raw capture is not in the issue).
    // [D] AppleWin Mockingboard.cpp:253, :331-335 @ 6c579da5 — the same.
    //     MAME a2mockingboard.cpp:474-483, :519-532 @ a2b6ba2d is WRONG
    //     (AMONT FAUX, audit parite-queue-audio 2026-11-01): in compatible
    //     mode VIA2's PB2 resets m_ay2, which VIA1 drives, and leaves m_ay3
    //     — the chip VIA2 actually plays — running. Do not align on it.
    // In compatibility mode the second chip is hidden, not immune to reset:
    // otherwise its old tone returns when native mode is restored.
    if ((pb & pom2::Ay3_8910::kPbBitReset) == 0) {
        // Stamp only the FALLING edge, exactly as MockingboardCard's
        // ResetOnly branch does with `ayResetHeld_`. `onViaPortBChange` runs
        // on every port-A/B output change and holding /RESET low across a
        // run of writes is legal, so an un-gated push queued one idempotent
        // reset per write: 16384 of them break the timeline (queueAyEvent's
        // overflow guard) and take the whole live backlog with them.
        // `ayResetCount_` stays per-strobe — it is UI telemetry.
        ay_[ayBase]->reset();
        ++ayResetCount_[ayBase];
        if (!ayResetHeld_[ayBase]) {
            ayResetHeld_[ayBase] = true;
            queueAyEvent(ayBase, kRegAyReset, 0);
        }
        ay_[ayBase + 1]->reset();
        ++ayResetCount_[ayBase + 1];
        if (!ayResetHeld_[ayBase + 1]) {
            ayResetHeld_[ayBase + 1] = true;
            queueAyEvent(ayBase + 1, kRegAyReset, 0);
        }
        v.setPortAInput(0xFF);          // a chip in reset drives nothing
        return;
    }
    // PB2 is high again: the next falling edge may arm.
    ayResetHeld_[ayBase] = ayResetHeld_[ayBase + 1] = false;

    // Decide which of the two AYs in the pair receive this strobe.
    // bit0 = primary, bit1 = secondary.
    int targetMask = 0;
    if (mode_ == PH_Mockingboard) {
        // Compat: primary AY only (the secondary "extra" Phasor chip
        // stays silent on MB-mode software).
        targetMask = 0b01;
    } else {
        // Primary = PB4, secondary = PB3, active low; an undriven pin reads
        // high, so it selects no chip ([F]: a GAL sits between).
        // [A] PB4 = the first AY, active low: "confirmed on real Phasor h/w", AppleWin
        // 3f2fe6612d Mockingboard.cpp:286. [D] The rest, same file :237-262.
        targetMask = ((pb & 0x10) ? 0 : 1) | ((pb & 0x08) ? 0 : 2);
    }

    const int command = pb & 3;
    if (mode_ == PH_Phasor) {
        // Native GAL: secondary LATCH addresses both AYs. Primary
        // READ/WRITE also reaches secondary if its last latch selected it.
        // A primary LATCH deselects secondary until a secondary LATCH.
        if (command == 3 && (targetMask & 2)) targetMask |= 1;
        if ((command == 1 || command == 2) && (targetMask & 1) &&
            !(ay_[ayBase + 1]->latchedAddr & kGalDeselected)) targetMask |= 2;
    }
    uint8_t readBus = 0;
    bool readDriven = false;

    auto routeOne = [&](int chipIdx) {
        const auto latch = ay_[chipIdx]->latchedAddr;
        if (mode_ == PH_Phasor && command != 3 && (latch & kGalDeselected)) return;
        if (command == 1 && (latch & pom2::Ay3_8910::kDeselected)) return;
        const auto res = ay_[chipIdx]->applyControl(pa, pb);
        if (mode_ == PH_Phasor && command == 3 && pa < 16 && chipIdx == ayBase)
            ay_[ayBase + 1]->latchedAddr |= kGalDeselected;
        if (res == pom2::Ay3_8910::ApplyResult::Wrote) {
            ++ayWriteCount_[chipIdx];
            // R13 (envelope shape) restarts the envelope on every store,
            // even of the same value (set_shape runs on every R13 store):
            // the stamped event below sets `envRetrigger` (applyEvent). The
            // counter is telemetry.
            const uint8_t reg = static_cast<uint8_t>(ay_[chipIdx]->latchedAddr & 0x0F);
            if (reg == 13) {
                ++ayEnvWriteCount_[chipIdx];
            }
            // The stamped event the audio thread replays at this cycle.
            queueAyEvent(chipIdx, reg, ay_[chipIdx]->regs[reg]);
        } else if (res == pom2::Ay3_8910::ApplyResult::Read) {
            // Native simultaneous reads are the OR-sum, not the byte from
            // whichever chip was visited last (AppleWin GH#1192).
            readBus |= ay_[chipIdx]->busOut;
            readDriven = true;
        } else if (res == pom2::Ay3_8910::ApplyResult::ResetOnly) {
            ++ayResetCount_[chipIdx];
        }
    };
    if (targetMask & 0b01) routeOne(ayBase);
    if (targetMask & 0b10) routeOne(ayBase + 1);
    // Only a READ drives the bus; every other function leaves it undriven
    // and it floats back high at once (mb-audit TestAYReadHiZ, test 21:14 —
    // same rule as MockingboardCard).
    v.setPortAInput(command == 1 && readDriven ? readBus : 0xFF);
}

// ─── Cycle pacing + IRQ ──────────────────────────────────────────────────

pom2::AyInspector PhasorCard::inspectAy(int socket) const
{
    if (socket < 0 || socket >= 4) return {};
    std::lock_guard<std::mutex> lock(mtx_);
    auto snapshot = inspector_[socket];
    std::memcpy(snapshot.cpu, ay_[socket]->regs, 16);
    return snapshot;
}

void PhasorCard::queueAyEvent(int chip, uint8_t reg, uint8_t val)
{
    // Overflow (audio device stalled or absent): break the timeline rather
    // than evict — an evicted write diverges the two banks for good.
    if (ayEvents_.size() >= kMaxAyEvents) invalidateAyTimeline();
    inspector_[chip].push(busNow_, reg, val);
    ayEvents_.push_back(AyRegEvent{ busNow_,
                                    static_cast<uint8_t>(chip), reg, val });
    latestAyEventCycle_.store(busNow_, std::memory_order_relaxed);
}

void PhasorCard::invalidateAyTimeline(bool resetChips)
{
    for (auto& view : inspector_) view = {};
    ayBreakResetsGens_ = resetChips;
    ayEvents_.clear();
    latestAyEventCycle_.store(0, std::memory_order_relaxed);
    ++ayQueueGen_;
}

void PhasorCard::advanceCycles(int cycles)
{
    // Same guard as MockingboardCard::advanceCycles. A zero slice is a
    // no-op, and a negative one would be cast to uint64_t below — turning
    // `getCycleCountNow() - cycles` into a jump ~2^64 cycles into the
    // future, which pins lastSyncCycle_ there and kills both VIAs' timers
    // for the rest of the session.
    if (cycles <= 0) return;
    std::lock_guard<std::mutex> lk(mtx_);
    if (cpu_) {
        // Same protocol as MockingboardCard::advanceCycles — sync up to
        // (now - cycles) only. Memory::advanceCycles folded `cycles` into
        // cycleCounter BEFORE dispatching, yet cpu->cycles still holds
        // them, so getCycleCountNow() overshoots the true "now" by
        // exactly one instruction. Subtracting `cycles` lands us at the
        // real end-of-instruction time; the VIAs are then correctly at
        // that point. Adding another via_->advance(cycles) here would
        // double-charge T1 by one instruction per slice (pinned by
        // testNoEndOfStepOvershoot in phasor_card_smoke).
        syncToCpuCycleAt(cpu_->getCycleCountNow() -
                         static_cast<uint64_t>(cycles));
    } else {
        advanceVias(static_cast<uint64_t>(cycles));
    }
    updateIrq();
}

void PhasorCard::updateIrq()
{
    bool combined = via_[0]->irqOut() || via_[1]->irqOut();
    if (mode_ == PH_Phasor)
        for (const auto& chip : ssi_)
            combined |= chip.aRequest() && chip.irqEnabled() && !chip.powerDown();
    assertIrq(combined);
}

PhasorCard::Diagnostics PhasorCard::captureDiagnostics() const
{
    Diagnostics d;
    std::lock_guard<std::mutex> lk(mtx_);
    for (int c = 0; c < 2; ++c) {
        for (int r = 0; r < 16; ++r) d.via[c][r] = peekViaRegisterLocked(c, r);
        d.viaWrites[c] = viaWriteCount_[c];
        d.viaIrq[c] = via_[c]->irqOut();
    }
    for (int c = 0; c < 4; ++c) {
        std::memcpy(d.ay[c], ay_[c]->regs, sizeof(d.ay[c]));
        d.ayWrites[c] = ayWriteCount_[c];
        d.ayResets[c] = ayResetCount_[c];
    }
    d.irqAsserted = slotIrqAsserted();
    d.mode        = static_cast<uint8_t>(mode_);
    d.clockScale  = (mode_ == PH_Phasor) ? 2 : 1;
    return d;
}

void PhasorCard::setAyVoicing(int chip, pom2::ay::Voicing voicing)
{
    if (chip >= 0 && chip < 4)
        ayVoicing_[chip].store(static_cast<int8_t>(voicing), std::memory_order_relaxed);
}

pom2::ay::Voicing PhasorCard::ayVoicing(int chip) const
{
    const int8_t own = (chip >= 0 && chip < 4)
        ? ayVoicing_[chip].load(std::memory_order_relaxed) : int8_t{-1};
    return own < 0 ? pom2::ay::voicing() : static_cast<pom2::ay::Voicing>(own);
}

uint8_t PhasorCard::getAyRegister(int chip, int reg) const
{
    if (chip < 0 || chip > 3 || reg < 0 || reg > 15) return 0;
    std::lock_guard<std::mutex> lk(mtx_);
    return ay_[chip]->regs[reg];
}

uint8_t PhasorCard::peekViaRegister(int chip, int reg) const
{
    if (chip < 0 || chip > 1 || reg < 0 || reg > 15) return 0xFF;
    std::lock_guard<std::mutex> lk(mtx_);
    return peekViaRegisterLocked(chip, reg);
}

uint8_t PhasorCard::peekViaRegisterLocked(int chip, int reg) const
{
    // The guest's read, minus its side effects.
    return via_[chip]->peek(static_cast<uint8_t>(reg & 0x0F));
}

bool PhasorCard::peekSlotRom(uint8_t low8, uint8_t& out) const
{
    std::lock_guard<std::mutex> lk(mtx_);
    const int viaSel = viaSelect(low8);
    if (!viaSel) return false;
    out = 0;
    if (viaSel & 0x1) out |= via_[0]->peek(low8 & 0x0F);
    if (viaSel & 0x2) out |= via_[1]->peek(low8 & 0x0F);
    return true;
}

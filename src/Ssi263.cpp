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

// Ssi263 — see header for register layout + protocol notes.

#include "Ssi263.h"
#include "HostPacing.h"
#include "Ssi263PhonemeData.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pom2 {

namespace {

// SSI263 phoneme CODE ($00-$3F) → index into the 62-entry PCM table.
//
// The blob in `Ssi263PhonemeData.cpp` is AppleWin's `g_nPhonemeInfo[62]`
// byte for byte, and AppleWin indexes it by code MINUS TWO
// ([D] SSI263.cpp:360-366 @ 6c579da5, `SSI263::Play`):
//
//     if (nPhoneme == 1) nPhoneme = 2;   // "Missing this sample, so map to phoneme-2"
//     if (nPhoneme == 0) bPause = true;  // PA — silence
//     else               nPhoneme -= 2;  // "Missing phoneme-1"
//
// So code $00 is the PA pause ([B] data sheet p. 3, Phoneme Chart; a speech driver
// emits it between words), code $01 folds onto entry 0, and codes $02..$3F are
// entries 0..61. Indexing the table by the raw code played every phoneme
// as the sound two codes higher, turned every pause into an audible
// vowel, and left codes $3E/$3F silent because they fell off the end of
// the 62-entry table.
//
// Returns -1 for "render silence".
constexpr int kPhonemePause = -1;
inline int phonemePcmIndex(int code)
{
    code &= 0x3F;
    if (code == 0) return kPhonemePause;
    if (code == 1) return 0;
    return code - 2;
}

int playbackDuration(uint8_t durPhon, Ssi263::SsiMode mode)
{
    // [D] AppleWin 6c579da5bd94 SSI263.cpp:613-617, the primary audio path of
    // the recorded voice (deleted upstream at 3f2fe6612d; kept pinned here).
    return mode == Ssi263::MODE_FRAME_IMMEDIATE_INFLECTION
        ? 3 : (durPhon >> Ssi263::DURATION_MODE_SHIFT);
}

} // namespace

void Ssi263::reset(bool powerCycle)
{
    if (!powerCycle) {
        // PD/RST (pin 18) low on a running machine — the board's RESET line,
        // where the card wires it (Phasor; see the owners for the others).
        // [B] SSI 263A data sheet, pin 18: "Power Down Control Input —
        //     Silences audio output and retains DC bias without disturbing
        //     register contents. Disables A/R output." and, under Control
        //     Bit: CTL "is also set high when the PD/RST pin is brought low".
        // [D] Appletini ONE ssi263_bus_wrapper.sv / ssi263_native_controller.sv
        //     @ d225b751 — the same: CTL set, A/R released, DUR, INF, RATE
        //     and FF kept "so software can resume by lowering CTL".
        // [D] AppleWin SSI263.h ResetState(false) @ 3f2fe6612d (and
        //     @ 6c579da5) also wipes DURPHON to $C0, INFLECT and RATEINF to 0
        //     and FILFREQ to 0. POM2 followed that until 2026-11-29; the data
        //     sheet outranks it (CLAUDE.md, grades), and nothing measured
        //     backs the wipe — only D7 can be read back, the rest is heard.
        cttrAmp_ |= CONTROL_MASK;
        aRequest_ = false;
        irqEnabled_ = false;          // re-latched from DR1:DR0 at CTL H->L
        phonemeRemainingCycles_ = 0;
        anchorUniform_ = true;
        ctlEvents_.clear();
        aPrimed_ = false;
        timedPlayback_ = false;
        nativeStale_.store(true, std::memory_order_relaxed);
        return;
    }
    // Power-on. [D] AppleWin SSI263.h ResetState(true) @ 3f2fe6612d: the
    // typical power-on phoneme/mode, and FILFREQ = $FF "empirically observed
    // at chip power-on (GH#1302)" — [A] as AppleWin reports it; "other regs
    // are seemingly random". The function and interrupt enable are not
    // latched until the first CTL H->L.
    durPhon_ = 0xC0;
    inflect_ = 0;
    rateInf_ = 0;
    cttrAmp_ = CONTROL_MASK;     // CTL=1 → power-down at reset
    filFreq_ = FILTER_FREQ_SILENCE;
    mode_ = MODE_IRQ_DISABLED;
    irqEnabled_ = false;
    phonemeRemainingCycles_ = 0;
    anchorUniform_ = true;
    aRequest_ = false;
    phonemeWriteCount_ = 0;
    playbackPhoneme_ = 0;
    playbackOffset_  = 0;
    resampleAccum_   = 0.0f;
    nativeStale_.store(true, std::memory_order_relaxed);
    // The audio-side timeline is not guest state, but it MUST die with
    // the chip: a Sound II queuePlaybackEvent + F12 otherwise leaves
    // ctlEvents_ and aPrimed_ armed, so fillAudioTimed keeps rendering
    // the abandoned phoneme (and applyPlaybackEvent rewinds the cursor
    // the blob just restored — the double-rewind write() no longer does).
    ctlEvents_.clear();
    aPrimed_        = false;
    timedPlayback_  = false;
    aCttrAmp_       = CONTROL_MASK;
    aDurPhon_       = 0;
    aFilFreq_       = 0;
}

uint8_t Ssi263::peekRegister(uint8_t reg) const
{
    switch (reg & 0x07) {
    case REG_DURPHON: return durPhon_;
    case REG_INFLECT: return inflect_;
    case REG_RATEINF: return rateInf_;
    case REG_CTTRAMP: return cttrAmp_;
    case REG_FILFREQ:
    default:          return filFreq_;   // A2 alone decodes FILFREQ: 4..7
    }
}

uint8_t Ssi263::read(uint8_t /*reg*/) const
{
    // AppleWin: every register read returns a status byte whose bit 7
    // mirrors the A/!R signal. The other bits are documented as "don't
    // care" by Silicon Systems. Return only the driven bit; the card
    // supplies floating-bus bits where its read decode exposes them.
    return aRequest_ ? 0x80 : 0x00;
}

int Ssi263::computePhonemeDurationCycles() const
{
    // The chip's own timing (SSI 263A data sheet, "Rate"): a frame lasts
    // 4096 x (16 - R) XCK periods and a phoneme (4 - D) frames; frame mode
    // requests every frame (D = 3 here). The Apple cards clock XCK from the
    // bus's phase 0 (setXckHz; [B] Arnold clone schematic, [D] AppleWin's
    // SSI263 log formula — grades at setXckHz). The PCM
    // phonemes stay what is heard — cut at the transition when the chip is
    // faster, looped when slower — but the A/!R cadence the guest's IRQ
    // handler sees follows R and D, as on the chip. It used to follow the
    // PCM length, so the rate nibble changed nothing (AUDIO-011).
    const int dur   = playbackDuration(durPhon_, mode_);
    const int64_t xck = xckHz_;
    const int64_t periods = int64_t{4096} * (16 - rate()) * (4 - dur);
    const int64_t cycles = (periods * cpuClockHz_ + xck - 1) / xck;
    return static_cast<int>(std::clamp<int64_t>(cycles, 1, std::numeric_limits<int>::max()));
}

void Ssi263::rescaleForRate(int oldRate)
{
    // A phoneme (or a frame) is SIXTEEN slots, and each slot takes the rate
    // that is live when it is loaded — so a RATEINF write lengthens or
    // shortens the slots still to come, not the one running.
    // [B] SSI 263A data sheet p. 2-3: Frame Duration = 4096 x (16 - R) / XCK,
    //     Phoneme Duration = Frame Duration x (4 - D); "All internal
    //     attribute transitioning is performed relative to the Speech Rate
    //     Register setting." (The sixteen slots are not on the sheet.)
    // [D] AppleWin SSI263.cpp AdvanceResponseTiming / the RATEINF case @
    //     3f2fe6612d: 16 slots of 256 x (16 - R) [x (4 - D)] ticks, "RATE is
    //     live at each reload", and "a RATE write on a slot boundary feeds
    //     that reload". [D] Appletini ONE ssi263_response_timing.sv @
    //     d225b751: the same counters, in the FPGA. Both read them off the
    //     SC-02 prototype schematic's duration counter (U37's low nibble).
    // POM2 computed the whole period at the DURPHON write and kept it: a
    // driver that writes DURPHON then RATEINF (the order the A/R handler
    // naturally takes) got the OLD rate for the whole phoneme.
    if (phonemeRemainingCycles_ <= 0) return;
    const int dur = playbackDuration(durPhon_, mode_);
    const int64_t slotOld = int64_t{256} * (16 - oldRate) * (4 - dur);
    const int64_t slotNew = int64_t{256} * (16 - rate()) * (4 - dur);
    const int64_t ticks = static_cast<int64_t>(phonemeRemainingCycles_) * xckHz_ / cpuClockHz_;
    // Less than one XCK tick left: the last slot is ending, no reload is to
    // come. Only a CPU faster than XCK gets here (an accelerator, the //c+'s
    // 4x, a raised speed), where one tick is several cycles — and the walk
    // below read "zero ticks left" as "on a reload" and added a whole slot at
    // the new rate, so a RATEINF written in the period's last cycles pushed
    // A/!R out by up to 16 ms (bug hunt 2026-11-29).
    if (ticks <= 0) return;
    // Where the period stands: the running slot's remainder and the count of
    // whole slots after it. From the period start while every slot so far
    // had one length; from the last re-timing otherwise — a second RATEINF
    // write in the same slot must not re-cut a slot the first one left long.
    int64_t runRem = 0, after = 0;     // runRem == 0: exactly on a reload
    if (anchorUniform_) {
        const int64_t elapsed = std::max<int64_t>(0, int64_t{16} * slotOld - ticks);
        const int64_t idx = elapsed / slotOld, within = elapsed % slotOld;
        if (elapsed == 0)       { runRem = slotOld; after = 15; }   // slot 0 was loaded before the write
        else if (within == 0)   { runRem = 0; after = 16 - idx; }
        else                    { runRem = slotOld - within; after = 15 - idx; }
    } else {
        const int64_t elapsed = std::max<int64_t>(0, anchorTicks_ - ticks);
        if (elapsed < anchorRun_) {
            runRem = anchorRun_ - elapsed; after = anchorAfter_;
        } else {
            const int64_t e = elapsed - anchorRun_;
            const int64_t idx = e / anchorSlot_, within = e % anchorSlot_;
            if (within == 0)    { runRem = 0; after = anchorAfter_ - idx; }
            else                { runRem = anchorSlot_ - within; after = anchorAfter_ - 1 - idx; }
        }
    }
    if (runRem == 0) {                 // on a boundary: the reload takes the new rate
        runRem = slotNew;
        after = std::max<int64_t>(0, after - 1);
    }
    after = std::max<int64_t>(0, after);
    const int64_t next = runRem + after * slotNew;
    anchorUniform_ = false;
    anchorTicks_ = next;
    anchorRun_ = runRem;
    anchorAfter_ = after;
    anchorSlot_ = slotNew;
    const int64_t cycles = (next * cpuClockHz_ + xckHz_ - 1) / xckHz_;
    phonemeRemainingCycles_ = static_cast<int>(
        std::clamp<int64_t>(cycles, 1, std::numeric_limits<int>::max()));
}

void Ssi263::setCpuClockHz(double hz)
{
    if (!(hz > 0.0) || !std::isfinite(hz) ||
        hz >= static_cast<double>(std::numeric_limits<int64_t>::max())) return;
    const auto next = static_cast<int64_t>(hz + 0.5);
    if (next <= 0 || next == cpuClockHz_) return;
    // The chip oscillator does not accelerate with the 6502. Preserve the
    // remaining real time when its CPU-cycle representation changes.
    if (phonemeRemainingCycles_ > 0) {
        const long double scaled = std::ceil(
            static_cast<long double>(phonemeRemainingCycles_) * next / cpuClockHz_);
        phonemeRemainingCycles_ = static_cast<int>(std::min<long double>(
            scaled, std::numeric_limits<int>::max()));
    }
    cpuClockHz_ = next;
}

bool Ssi263::write(uint8_t reg, uint8_t val)
{
    bool aRequestCleared = false;

    // The untimed path (EchoPlusCard) hands the native voice every store in
    // order at its next render — see `untimed_` in the header.
    if (!timedPlayback_) {
        if (untimedCount_ < untimed_.size()) {
            untimed_[untimedCount_++] = UntimedStore{static_cast<uint8_t>(reg & 0x07), val};
        } else {
            untimedCount_ = 0;           // a stalled render: rebuild from the registers
            nativeStale_.store(true, std::memory_order_relaxed);
        }
    }

    // Writes to $00..$02 clear A/!R and the chip's pending IRQ
    // (AppleWin: any of the first 3 registers' writes count as the
    // host "acknowledging" the previous phoneme request).
    if (reg <= REG_RATEINF) {
        if (aRequest_) aRequestCleared = true;
        aRequest_ = false;
    }

    switch (reg & 0x07) {
    case REG_DURPHON: {
        // [A, reported] Appletini ONE docs/SSI263_CAPTURE_COMPARISON.md @
        // d225b751 (2026-10-06 Phasor log, ticks 840-854): a second R0
        // while D7 is low changes the phone within an ongoing response.
        // The capture holds RATE and DUR constant and changes the phone.
        const bool keepDeadline = !aRequestCleared && anchorUniform_ &&
            phonemeRemainingCycles_ > 0 && (val & PHONEME_MASK) != currentPhoneme() &&
            playbackDuration(val, mode_) == playbackDuration(durPhon_, mode_);
        durPhon_ = val;
        // [F] A DURPHON in power-down starts the period there: only the
        // untouched-register case is measured (CTL H->L below).
        if (!keepDeadline) {
            phonemeRemainingCycles_ = computePhonemeDurationCycles();
            anchorUniform_ = true;
        }
        if (!powerDown()) {
            ++phonemeWriteCount_;
            // Reset audio playback cursor to the start of the newly
            // latched phoneme. Without this, a new phoneme would
            // resume mid-sample at the previous cursor.
            //
            // ONLY on the untimed path (EchoPlusCard's own fillAudio). When
            // the owner stamps its stores, `applyPlaybackEvent` does this at
            // the audio cursor instead, and doing it here as well switched the
            // phoneme ~40 ms early and then replayed its first 40 ms.
            if (!timedPlayback_) {
                playbackPhoneme_ = currentPhoneme();
                playbackOffset_  = 0;
                resampleAccum_   = 0.0f;
            }
        }
        break;
    }
    case REG_INFLECT: inflect_ = val; break;
    case REG_RATEINF: {
        const int oldRate = rate();
        rateInf_ = val;
        if (rate() != oldRate) rescaleForRate(oldRate);
        break;
    }
    case REG_CTTRAMP: {
        const uint8_t prevCtl = cttrAmp_ & CONTROL_MASK;
        cttrAmp_ = val;
        const uint8_t newCtl  = cttrAmp_ & CONTROL_MASK;
        // CTL H→L (1→0): exit power-down. The duration counter is NOT
        // restarted: it runs on through power-down.
        // [A] Real Phasor, tomcw's GH1302 program (AppleWin issue #1302): CTL
        // pulsed 1→0 with no other write, time to D7 = $28194 first, then
        // $3FDED / $3FDD7, never a full $40000. Its replay here gives those
        // two values to the cycle (chip IRQ on, as the photo's fourth byte
        // says); a restart gives $4003C each time.
        // [F] Same issue, comment 2105770429: a case "over 0x70000 cycles",
        // A/!R disabled, that no single period explains. Settled by: his
        // program with DR = 00, registers logged, on a real chip.
        // [D] AppleWin SSI263.cpp:200-209 @ 6c579da5 restarts.
        if (prevCtl != 0 && newCtl == 0) {
            // [B] data sheet, Selectable Operation Modes: DR1/DR0 set the mode
            // "when the Control bit (CTL) is changed from a logic one to a
            // logic zero". [D] AppleWin SSI263.cpp SetDeviceModeAndInts()
            // 6c579da5:234-243 = 3f2fe6612d:246-259 (DR=00: ints off, mode kept).
            // DURPHON writes while running do not alter these latches.
            // Mode 00 disables IRQ while retaining the previous function.
            const auto requested = static_cast<SsiMode>(
                (durPhon_ & DURATION_MODE_MASK) >> DURATION_MODE_SHIFT);
            const int oldDur = playbackDuration(durPhon_, mode_);
            irqEnabled_ = requested != MODE_IRQ_DISABLED;
            if (irqEnabled_) mode_ = requested;
            // [F] A new period only with no phase yet (first power-up) or
            // when frame mode comes or goes and changes its length.
            if (phonemeRemainingCycles_ <= 0 || playbackDuration(durPhon_, mode_) != oldDur) {
                phonemeRemainingCycles_ = computePhonemeDurationCycles();
                anchorUniform_ = true;
            }
            // Power-up doesn't itself bump phonemeWriteCount_ — only
            // an explicit DURPHON write does.
            //
            // [D] AppleWin SSI263.cpp 6c579da5:200-209 (3f2fe6612d:211-220:
            // Play() now restarts the response counters) — the CTL H→L branch runs
            // `Play(m_durationPhoneme & PHONEME_MASK)`, which rewinds
            // the PCM playback cursor to the start of the LATCHED
            // phoneme. Without this
            // the audio side resumed mid-sample at whatever cursor the
            // pre-power-down phoneme left behind.
            //
            // Untimed path only — see the DURPHON case above.
            if (!timedPlayback_) {
                playbackPhoneme_ = currentPhoneme();
                playbackOffset_  = 0;
                resampleAccum_   = 0.0f;
            }
        }
        // CTL L→H (0→1): power-down silences audio + clears A/!R + drops
        // any pending IRQ ([D] AppleWin SSI263.cpp @ 3f2fe6612d:225-234; [B]
        // data sheet: Power Down "Disables A/R output").
        if (prevCtl == 0 && newCtl != 0) {
            if (aRequest_) aRequestCleared = true;
            aRequest_ = false;               // the counter runs on, above
        }
        break;
    }
    case REG_FILFREQ:
    default:
        // [B] Data sheet p. 4, Register Input Formats: Filter Frequency is
        // RS2-RS0 = HI X X ([D] AppleWin SSI263.cpp:222-228 @ 6c579da5 too) — the chip
        // decodes FILFREQ on A2 alone, so register addresses 4, 5, 6 and 7 all
        // land on it. Dropping 5-7 meant a Sound II driver writing the
        // $FF silence sentinel through `$Cs45`/`$Cs46`/`$Cs47` (which
        // `MockingboardCard::slotRomWrite` forwards as `low8 & 0x07`) was
        // ignored and the chip kept talking.
        filFreq_ = val;
        break;
    }
    return aRequestCleared;
}

bool Ssi263::advance(int cycles)
{
    if (cycles <= 0) return false;
    if (phonemeRemainingCycles_ <= 0) return false;
    const int64_t remaining = static_cast<int64_t>(phonemeRemainingCycles_) - cycles;
    if (remaining > 0) {
        phonemeRemainingCycles_ = static_cast<int>(remaining);
        return false;
    }
    // Phonemes repeat until replaced or powered down ([D] AppleWin SSI263.cpp
    // :727-745, :806-838 @ 6c579da5). Keep the repeat phase even while D7 is
    // held high, so acknowledging via INFLECT/RATEINF permits another
    // request at the next boundary without restarting the phoneme.
    const int period = std::max(1, computePhonemeDurationCycles());
    phonemeRemainingCycles_ = period - static_cast<int>((-remaining) % period);
    anchorUniform_ = true;             // a new period: sixteen slots at today's rate
    if (powerDown()) return false;     // counted, but A/!R is held off
    // Phoneme just finished. [D] AppleWin SSI263.cpp:836-838 @ 6c579da5: the
    // request (D7) is raised on phoneme completion regardless of the DR1:0
    // mode bits (only power-down — already handled above — suppresses it).
    // The mode bits only gate whether the *host IRQ* fires. The return
    // value signals an IRQ-worthy edge, so in MODE_IRQ_DISABLED (00) we
    // still set D7 (pollable via read()) but report no IRQ edge to the host.
    if (aRequest_) return false;   // already requesting; no new edge
    aRequest_ = true;
    return irqEnabled();
}

// ─── The native voice (Ssi263Native.h) ───────────────────────────────────

void Ssi263::primeNative(uint8_t durPhon, uint8_t inflect, uint8_t rateInf,
                         uint8_t cttrAmp, uint8_t filFreq, SsiMode mode)
{
    // [D] AppleWin SSI263::ResetSynthesis @ 3f2fe6612d: a fresh synth, the
    // registers written back, CTL last so a running chip restarts its phone.
    native_.reset();
    nativeTickPhase_ = 0;
    nativeQuiet_ = 0;
    nativeHeld_ = 0;
    nFwd_ = NativeRegs{{0xC0, 0, 0, CONTROL_MASK, FILTER_FREQ_SILENCE}};
    nativeActive_ = false;
    forwardNative(REG_DURPHON, durPhon);
    forwardNative(REG_INFLECT, inflect);
    forwardNative(REG_RATEINF, rateInf);
    forwardNative(REG_FILFREQ, filFreq);
    forwardNative(REG_CTTRAMP, cttrAmp);
    // The latched function survives a DUR=00 write the CTL edge would miss.
    if (mode != MODE_IRQ_DISABLED) native_.setFunction(mode);
}

void Ssi263::forwardNative(uint8_t reg, uint8_t val)
{
    reg &= 0x07;
    const uint8_t r = std::min<uint8_t>(reg, REG_FILFREQ);
    const bool ctlWasHigh = (nFwd_.r[REG_CTTRAMP] & CONTROL_MASK) != 0;
    // Upstream's m_chipActive: a phoneme starts on DURPHON with CTL low, or
    // on CTL H->L.
    if ((r == REG_DURPHON && !ctlWasHigh) ||
        (r == REG_CTTRAMP && ctlWasHigh && !(val & CONTROL_MASK)))
        nativeActive_ = true;
    nativeQuiet_ = 0;                  // any store wakes a dormant chip
    nFwd_.r[r] = val;
    native_.write(r, val);
}

void Ssi263::renderNative(float* output, int frameCount, uint32_t sampleRate, bool squeeze)
{
    // An inactive chip is not clocked: it has never been asked to speak since
    // power-on (or since a rebuild found it powered down), and its output is
    // exactly zero. [D] AppleWin @ 3f2fe6612d clocks it anyway (SSI263.cpp
    // :489-492) and gates only its buffer on m_chipActive (:476): nothing a
    // cold chip clocks before its first phone survives into it (the glide
    // seeds there), so skipping it is a POM2 cost choice, not a difference.
    if (!nativeActive_ || !native_.hasTable()) return;
    const bool poweredDown = (nFwd_.r[REG_CTTRAMP] & CONTROL_MASK) != 0;
    if (!poweredDown) nativeQuiet_ = 0;
    // FILFREQ = $FF is SILENCE on the chip (Ssi263.h, FILTER_FREQ_SILENCE:
    // [A] a real Phasor). Only the output is gated: the model and its A/R
    // timing keep running, as the measurement found them to.
    const bool muted = nFwd_.r[REG_FILFREQ] == FILTER_FREQ_SILENCE;
    const uint64_t xck = static_cast<uint64_t>(xckHz_);
    for (int i = 0; i < frameCount; ++i) {
        if (nativeQuiet_ >= kNativeDormantSamples) {
            // Dormant: powered down and settled. Hold the last output.
            output[i] += static_cast<float>(nativeHeld_) * kNativeGain;
            continue;
        }
        // The XCK ticks this host sample spans, carried exactly (no drift).
        const uint64_t acc = nativeTickPhase_ + xck;
        const uint32_t ticks = static_cast<uint32_t>(acc / sampleRate);
        nativeTickPhase_ = static_cast<uint32_t>(acc % sampleRate);
        int16_t v;
        if (squeeze && ticks > 1) {
            // Faster than x1 (HostPacing.h): one host sample spans k times
            // the ticks it spans at x1, and picking the last one would fold
            // what the x1 render keeps under the host's Nyquist into it.
            // Average them instead (a box over the sample).
            int64_t sum = 0;
            for (uint32_t t = 0; t < ticks; ++t) {
                native_.advance(1);
                sum += native_.sample();
            }
            v = static_cast<int16_t>(sum / static_cast<int64_t>(ticks));
        } else {
            native_.advance(ticks);
            v = native_.sample();
        }
        if (poweredDown)
            nativeQuiet_ = v == nativeHeld_ && native_.glideSettled() ? nativeQuiet_ + 1 : 0;
        nativeHeld_ = v;
        if (!muted) output[i] += static_cast<float>(v) * kNativeGain;
    }
}

// ─── Audio render — native PCM grouping + host-rate sample hold ──────────
//
// Native output rate is 22050 Hz, as in AppleWin. DUR selects source
// consumption/averaging on that grid. The host (44100/48000 typical)
// holds each native output frame until resampleAccum_ advances to the
// next one. Inflection, articulation and analog filtering are not modelled.
//
// Power-down + amp=0 + filFreq=$FF (silence sentinel) all squelch
// the contribution. Otherwise we sum (not overwrite) into `output`
// so the host's AudioSrc can mix multiple sources.

// ONE prime for the audio-side register bank, used by both primers. Two
// copies drifted: the pitch registers (aInflect_ / aRateInf_, 2026-11-06)
// reached fillAudioTimed's and not this one, which both cards call before
// every SSI write — so after a session load, a rewind or a reset the
// formant voice spoke at a stale or zero inflection (~31 Hz from a fresh
// chip) until the driver wrote INFLECT again (bug hunt 2026-11-07).
void Ssi263::primeShadow()
{
    if (aPrimed_) return;
    aDurPhon_ = durPhon_;
    aCttrAmp_ = cttrAmp_;
    aFilFreq_ = filFreq_;
    aInflect_ = inflect_;
    aRateInf_ = rateInf_;
    aMode_    = mode_;
    aPrimed_  = true;
}

void Ssi263::prepareTimedPlayback()
{
    primeShadow();
    timedPlayback_ = true;
}

void Ssi263::queuePlaybackEvent(uint8_t reg, uint8_t val, uint64_t cycle)
{
    // From here on the PCM cursor belongs to `applyPlaybackEvent`, which runs
    // at the audio cursor. See `timedPlayback_` in the header.
    timedPlayback_ = true;
    if (!ctlEvents_.push_back(CtlEvent{cycle, static_cast<uint8_t>(reg & 0x07),
                                       val})) {
        // Full — the audio device is stalled or absent, and a stale backlog
        // is worse than none: drop it and re-prime from the live registers
        // on the next buffer, the same policy the PSG timeline uses.
        ctlEvents_.clear();
        aPrimed_ = false;
        // The dropped stores never reach the native voice either: rebuild it
        // from the registers, as a restore does.
        nativeStale_.store(true, std::memory_order_relaxed);
    }
}

void Ssi263::applyPlaybackEvent(uint8_t reg, uint8_t val)
{
    // The native voice takes every store, in order, at its own sample — the
    // same write AppleWin hands SSI263Synth::Write at that cycle.
    if (effectiveVoice() == Voice::Native) {
        if (!nativeStale_.load(std::memory_order_relaxed)) forwardNative(reg, val);
    } else {
        nativeStale_.store(true, std::memory_order_relaxed);
    }
    switch (reg & 0x07) {
    case REG_DURPHON:
        aDurPhon_ = val;
        // Mirrors `write()`: a DURPHON store rewinds the PCM cursor to the
        // start of the newly latched phoneme — unless the chip is down.
        if ((aCttrAmp_ & CONTROL_MASK) == 0) {
            playbackPhoneme_ = aDurPhon_ & PHONEME_MASK;
            playbackOffset_  = 0;
            resampleAccum_   = 0.0f;
        }
        break;
    case REG_CTTRAMP: {
        const uint8_t prevCtl = aCttrAmp_ & CONTROL_MASK;
        aCttrAmp_ = val;
        // CTL H→L: leave power-down and restart the latched phoneme.
        if (prevCtl != 0 && (aCttrAmp_ & CONTROL_MASK) == 0) {
            const auto requested = static_cast<SsiMode>(aDurPhon_ >> DURATION_MODE_SHIFT);
            if (requested != MODE_IRQ_DISABLED) aMode_ = requested;
            playbackPhoneme_ = aDurPhon_ & PHONEME_MASK;
            playbackOffset_  = 0;
            resampleAccum_   = 0.0f;
        }
        break;
    }
    case REG_FILFREQ:
    case 5: case 6: case 7: aFilFreq_ = val; break;
    // The recorded phonemes ignore these two; the formant voice is made of
    // them (the pitch is the 12 inflection bits they share).
    case REG_INFLECT: aInflect_ = val; break;
    case REG_RATEINF: aRateInf_ = val; break;
    default: break;
    }
}

void Ssi263::fillAudioTimed(float* output, int frameCount, uint32_t sampleRate,
                            double startCycle, double cyclesPerSample, double pacing)
{
    if (frameCount <= 0 || sampleRate == 0) return;
    if (!(cyclesPerSample > 0.0)) {           // no timeline: render as-is
        fillAudio(output, frameCount, sampleRate, pacing);
        return;
    }
    primeShadow();                            // first buffer, or after a drop
    // The speed menu's pacing k (HostPacing.h): the cursor already walks k
    // times the emulated cycles per host sample (`cyclesPerSample` is the
    // card's paced one); the voices render that emulated time at the host
    // rate over k, so the phonemes are k times higher as well as k times
    // shorter. The rate is the host's own at x1.
    const uint32_t rate    = pom2::pacedRenderRate(sampleRate, pacing);
    const bool     squeeze = pacing > 1.0;

    int    i     = 0;
    double cycle = startCycle;
    while (i < frameCount) {
        // Everything already due happens BEFORE this sample.
        while (!ctlEvents_.empty() &&
               static_cast<double>(ctlEvents_.front().cycle) <= cycle) {
            applyPlaybackEvent(ctlEvents_.front().reg, ctlEvents_.front().val);
            ctlEvents_.pop_front();
        }
        // Render up to the next event, so a phoneme boundary lands on the
        // sample the driver's write falls in rather than at a buffer edge.
        int n = frameCount - i;
        if (!ctlEvents_.empty()) {
            const double ahead =
                (static_cast<double>(ctlEvents_.front().cycle) - cycle) /
                cyclesPerSample;
            if (ahead < static_cast<double>(n))
                n = std::max(1, static_cast<int>(ahead));
        }
        renderSamples(output + i, n, rate, aCttrAmp_, aFilFreq_, aDurPhon_, aMode_,
                      aInflect_, aRateInf_, squeeze);
        i     += n;
        cycle += static_cast<double>(n) * cyclesPerSample;
    }
}

void Ssi263::fillAudio(float* output, int frameCount, uint32_t sampleRate, double pacing)
{
    // Emulated time at the host rate over the pacing k (fillAudioTimed).
    renderSamples(output, frameCount, pom2::pacedRenderRate(sampleRate, pacing),
                  cttrAmp_, filFreq_, durPhon_, mode_, inflect_, rateInf_, pacing > 1.0);
}

std::atomic<uint8_t> Ssi263::voice_{static_cast<uint8_t>(Ssi263::Voice::Recorded)};

Ssi263::RomRefresh Ssi263::refreshVoice(const std::string& romPath,
                                        const std::string& voiceSetting,
                                        const char* expectedSha256)
{
    RomRefresh r;
    if (!nativeAvailable() && !romPath.empty()) {
        r.newlyInstalled =
            Ssi263NativeVoice::loadParameterRomFile(romPath, &r.error, expectedSha256);
    }
    r.available = nativeAvailable();
    if (r.available) r.error.clear();
    setVoice(voiceFromSetting(voiceSetting));
    return r;
}

void Ssi263::renderSamples(float* output, int frameCount, uint32_t sampleRate,
                           uint8_t cttrAmp, uint8_t filFreq,
                           uint8_t durPhon, SsiMode mode,
                           uint8_t inflect, uint8_t rateInf, bool squeeze)
{
    if (frameCount <= 0 || sampleRate == 0) return;
    const Voice v = effectiveVoice();
    if (v != Voice::Native) {
        nativeStale_.store(true, std::memory_order_relaxed);
        untimedCount_ = 0;               // the rebuild reads the registers
    }
    if (v == Voice::Native) {
        formantStale_.store(true, std::memory_order_relaxed);
        if (nativeStale_.exchange(false, std::memory_order_relaxed)) {
            primeNative(durPhon, inflect, rateInf, cttrAmp, filFreq, mode);
            untimedCount_ = 0;           // already in the registers it was built from
        } else if (!timedPlayback_) {
            // Untimed (EchoPlusCard): nothing stamped the stores, so hand over
            // every one since the last render, IN ORDER — quantised to the
            // buffer, as the recordings are on this path. [D] AppleWin
            // SSI263.cpp @ 3f2fe6612d:148-149 writes each store to the synth.
            // Until 2026-11-29 this forwarded the registers that had CHANGED,
            // DURPHON first and CTTRAMP last: a CTL 1-then-0 pulse inside one
            // buffer left CTTRAMP as it was and never reached the model (no
            // restart, no function re-latch), and a DURPHON stored after a
            // CTL fall was forwarded before it, so the edge latched the NEW
            // DUR bits where the chip latches the old (bug hunt 2026-11-29).
            for (std::size_t k = 0; k < untimedCount_; ++k)
                forwardNative(untimed_[k].reg, untimed_[k].val);
        }
        untimedCount_ = 0;
        renderNative(output, frameCount, sampleRate, squeeze);
        renderRecorded(nullptr, frameCount, sampleRate, cttrAmp, filFreq, durPhon, mode, squeeze);
        return;
    }
    if (v == Voice::Formant) {
        if (formantStale_.exchange(false, std::memory_order_relaxed)) formant_.reset();
        Ssi263FormantVoice::Params p;
        p.phoneme      = static_cast<uint8_t>(playbackPhoneme_ & PHONEME_MASK);
        p.amplitude    = cttrAmp & AMPLITUDE_MASK;
        p.articulation = static_cast<uint8_t>((cttrAmp & ARTICULATION_MASK) >> 4);
        // [B] data sheet, Register Input Formats: I11 is R/I bit 3, I10-I3
        //     the Inflection register, I2-I0 R/I bits 2-0.
        p.inflection   = static_cast<uint16_t>(((rateInf & 0x08) ? 0x800 : 0) |
                                               (static_cast<uint16_t>(inflect) << 3) |
                                               (rateInf & 0x07));
        p.rate         = static_cast<uint8_t>(rateInf >> 4);
        p.transitioned = mode == MODE_PHONEME_TRANSITIONED_INFLECTION;
        p.filter       = filFreq;
        p.xckHz        = static_cast<double>(xckHz_);
        // Power-down and FILFREQ = $FF are silence, as for the recordings —
        // reached through the release, not a cut. A phoneme otherwise sounds
        // for as long as it is the latched one: the chip repeats it.
        p.sounding     = (cttrAmp & CONTROL_MASK) == 0 && filFreq != FILTER_FREQ_SILENCE;
        formant_.render(output, frameCount, sampleRate, p);
        renderRecorded(nullptr, frameCount, sampleRate, cttrAmp, filFreq, durPhon, mode, squeeze);
        return;
    }
    // The other voice left its filters wherever they were; start clean if
    // the user switches back to it.
    formantStale_.store(true, std::memory_order_relaxed);
    renderRecorded(output, frameCount, sampleRate, cttrAmp, filFreq, durPhon, mode, squeeze);
}

void Ssi263::renderRecorded(float* output, int frameCount, uint32_t sampleRate,
                            uint8_t cttrAmp, uint8_t filFreq, uint8_t durPhon, SsiMode mode,
                            bool squeeze)
{
    // `output == nullptr`: the formant or native voice speaks, and this only
    // walks the cursor, step for step as below, so the snapshot does not
    // depend on the voice (the header). Every early return and every break
    // is the same in both uses: the walk is the render's, minus the sums.
    if ((cttrAmp & CONTROL_MASK) != 0) return;      // power-down
    const uint8_t amp = cttrAmp & AMPLITUDE_MASK;

    // Phoneme CODE → PCM table index (AppleWin `Play()`; see the mapper).
    // `kPhonemePause` ($00, the PA phoneme) renders nothing, which is
    // exactly what summing a silent buffer does.
    const int   ph = phonemePcmIndex(playbackPhoneme_);
    if (ph == kPhonemePause)      return;
    if (static_cast<size_t>(ph) >= ssi263_data::kNumPhonemes) return;
    const auto& info = ssi263_data::kPhonemeInfo[ph];
    if (info.length == 0)         return;

    // Re-clamp the cursor to THIS phoneme. `playbackPhoneme_` and
    // `playbackOffset_` are restored as an unvalidated pair by
    // `loadSnapshot` (rewind, or a hand-edited/older .pom2snap), so an
    // offset captured mid-way through a long phoneme can come back
    // attached to a short one. `info.offset + playbackOffset_` then reads
    // PCM belonging to the NEXT phoneme in the blob — an audible burst of
    // the wrong sound until the driver latches its next DURPHON — or
    // walks off the end of the blob and silently truncates the buffer at
    // the `idx >= kPhonemeDataLen` break below. Cheap enough to keep in
    // the steady-state path (one compare per callback), which also covers
    // any future writer of these members.
    if (playbackOffset_ >= info.length) {
        playbackOffset_ = 0;
        resampleAccum_  = 0.0f;
    }

    // Silence is an output gain, not a pause. [D] AppleWin SSI263.cpp at
    // 6c579da5bd94, Update():605-654 zeros amplitude for AMP=0 or
    // FILFREQ=$FF but still consumes PCM. Freezing here resumed the old
    // phoneme position when a guest speech driver restored its gain.
    const int level = filFreq == FILTER_FREQ_SILENCE ? 0 : amp;
    const double gain = static_cast<double>(level) / 15.0;
    const int dur = playbackDuration(durPhon, mode);
    const unsigned group = dur < 2 ? 1 : dur == 2 ? 2 : 4;
    const float step = static_cast<float>(ssi263_data::kPhonemeSampleRateHz)
                     / static_cast<float>(sampleRate);

    // One native output frame: DUR's group of 1/2/4 source samples, averaged.
    // AppleWin Update(): scale/truncate each source sample, then average
    // groups of 1/2/4. A partial final group produces silence.
    const auto frameValue = [&](size_t idx) {
        int sum = 0;
        if (playbackOffset_ + group <= info.length) {
            for (unsigned n = 0; n < group; ++n)
                sum += static_cast<int>(
                    static_cast<int16_t>(ssi263_data::kPhonemeData[idx + n]) * gain);
        }
        return static_cast<float>(sum / static_cast<int>(group)) / 32768.0f;
    };
    // Move the source cursor on by one native frame.
    const auto nextFrame = [&]() {
        playbackOffset_ += dur == 1 && playbackOffset_ % 5 == 2 ? 2 : group;
        // Phoneme ran out of samples: loop it back to start (see below).
        if (playbackOffset_ >= info.length) playbackOffset_ = 0;
    };

    if (squeeze && step > 1.0f) {
        // Faster than x1 (HostPacing.h) and more than one native frame per
        // host sample: a sample-and-hold would pick one frame in `step` and
        // fold the rest of the phoneme's band into the audible one. Average
        // the frames the sample spans instead, each weighted by the part of
        // it the sample covers (a box, like the AY's). Never reached at x1:
        // a host at 22.05 kHz or above has step <= 1.
        for (int i = 0; i < frameCount; ++i) {
            float acc = 0.0f;
            float remaining = step;
            bool  ended = false;
            while (remaining > 0.0f) {
                const size_t idx = info.offset + playbackOffset_;
                if (idx >= ssi263_data::kPhonemeDataLen) { ended = true; break; }
                const float avail = 1.0f - resampleAccum_;
                if (remaining < avail) {
                    if (output) acc += frameValue(idx) * remaining;
                    resampleAccum_ += remaining;
                    remaining = 0.0f;
                } else {
                    if (output) acc += frameValue(idx) * avail;
                    remaining -= avail;
                    resampleAccum_ = 0.0f;
                    nextFrame();
                }
            }
            if (ended) break;
            if (output) output[i] += acc / step;
        }
        return;
    }

    for (int i = 0; i < frameCount; ++i) {
        const size_t idx = info.offset + playbackOffset_;
        if (idx >= ssi263_data::kPhonemeDataLen) break;
        if (output) output[i] += frameValue(idx);

        // Advance the source cursor by `step` (typically < 1 at host
        // rates ≥ source rate). A phoneme that runs out of samples loops
        // back to its start (nextFrame): the aRequest/phonemeRemainingCycles
        // state machine on the CPU thread decides when to stop calling
        // fillAudio for this phoneme (by writing a new DURPHON or going
        // power-down); audio-side just keeps the chip "voiced" until then.
        resampleAccum_ += step;
        while (resampleAccum_ >= 1.0f) {
            resampleAccum_ -= 1.0f;
            nextFrame();
        }
    }
}

} // namespace pom2

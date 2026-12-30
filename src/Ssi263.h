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

// Ssi263 — Silicon Systems Inc. SSI263A phoneme speech synthesiser.
// Shared between PhasorCard (two SSI263APs), MockingboardCard
// (Sound II variant — one SSI263,
// selected by slot address bit 6) and EchoPlusCard (standalone). The chip plays one
// of 64 phonemes for a duration determined by its rate/duration
// registers, then signals the host (A/!R bit going high in the
// readback + an IRQ edge per the configured mode).
//
// POM2's own code modelling the chip's protocol; the reference is the
// silicon, through these sources (pin table: DEV.md § SSI263, "Pin table"):
// [B] SSI 263A data sheet (Silicon Systems; reactivemicro.com mirror
//     "SSI-263A Data Sheet.pdf"): the register formats, the four modes, the
//     frame / phoneme duration formulas, D7 = inverted A/R on any read
//     ("the register address bits are ignored"), PD/RST keeping the
//     registers. Read 2026-11-29.
// [D] AppleWin `source/SSI263.cpp` @ 3f2fe6612d (2026-11-28, PR #1536) for
//     the protocol: which writes acknowledge, CTL edges, the latched function,
//     the sixteen-slot response counters. Its recorded-phoneme path (and
//     `SSI263Phonemes.h`) was DELETED there; POM2's recorded voice stays
//     pinned to the last revision that had it, 6c579da5bd94.
// [D] Appletini ONE (github.com/hasseily/appletini-one) @ d225b751: the FPGA
//     model AppleWin's new code comes from, and its capture of two real
//     SSI 263 AP chips ([A] as it reports it).
// MAME is not a reference:
// [D] MAME src/devices/sound/ssi263hle.cpp @ ba60c481b5 (2024-01-07, still
//     on master 2026-11-05) — a placeholder that maps the 64 phoneme codes
//     onto a Votrax SC-01A, and says of itself "This is completely wrong,
//     and exists only to have working audio in Thayer's Quest".
// The imported phoneme PCM is attributed in Ssi263PhonemeData.cpp and
// THIRD-PARTY.md; the native voice's port in Ssi263Native.h.
//
// Register layout (5 registers, $00-$04 within the chip's window):
//
//   $00 DURPHON  bits 7:6 = mode (see SsiMode below)
//                bits 5:0 = phoneme code (0..63; [B] SSI 263A data sheet
//                pp. 2-3, page image: 64 phonemes, $00 = PA; the recorded
//                voice has 62 takes, code 1 folds onto 2 — Ssi263.cpp
//                phonemePcmIndex)
//   $01 INFLECT  bits 7:0 = I10-I3 of the 12-bit inflection ([B] SSI 263A data sheet p. 4)
//   $02 RATEINF  bits 7:4 = rate (frame length: 4096 x (16-R) XCK periods)
//                bits 3:0 = I11 (bit 3) and I2-I0 (bits 2-0)
//   $03 CTTRAMP  bit 7    = CTL (1 = power-down / silence; 0 = run)
//                bits 6:4 = articulation
//                bits 3:0 = amplitude
//   $04 FILFREQ  bits 7:0 = filter clock of ALL the vocal-tract filters, XCK / (2 x (256 - FF))
//   [B] SSI 263A User's Guide for Phonetic Programming p. 4 (page image),
//   suggested values: amplitude C (0 = silent), duration 0 (the longest),
//   filter E9, rate A, articulation 5, transitioned inflection 04.
//
// Reading any register returns a status byte with bit 7 = the inverse of the A/R pin
// (Acknowledge / not Request) — high while the chip is requesting the
// next phoneme (i.e. the current one is done). The CPU clears A/!R by
// writing to one of $00..$02 (which also de-asserts the IRQ in the
// Mockingboard / Phasor wiring).
//
// IRQ wiring (host card decides):
//
//   * Mockingboard C: enabled A/!R drives CA1 on VIA2. The VIA latches an
//     interrupt when CA1 sees the configured edge.
//   * SSI263 Echo: A/!R drives the slot IRQ directly. Phasor uses direct
//     slot IRQ in native mode and VIA CA1 routing in compatibility mode.
//
// `Ssi263::advance(cycles)` ticks the playback counter. When the
// configured phoneme duration elapses, A/!R goes 0 → 1 and `advance`
// returns `true` if the IRQ is enabled (mode ≠ 00; D7 is set either way) —
// the host card then takes the appropriate IRQ
// action (CA1 strobe vs direct slot IRQ).
//
// Audio: three voices (`Voice`), one protocol. The recorded phonemes
// (`Ssi263PhonemeData.cpp`, grouped by DUR on a 22050 Hz grid, scaled by
// AMP), the formant model (`Ssi263Formant.h`) and the chip model from its
// parameter ROM (`Ssi263Native.h`, when roms/ssi263a.bin is present — the
// default then). Host cards mix them in their AudioSrc: EchoPlusCard calls
// fillAudio(), MockingboardCard (Sound II) and PhasorCard fillAudioTimed(),
// all under their card mutex.

#ifndef POM2_SSI263_H
#define POM2_SSI263_H

#include "ByteIO.h"
#include "CpuClock.h"

#include <array>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "AyEventRing.h"
#include "Ssi263Formant.h"
#include "Ssi263Native.h"

#include <atomic>

namespace pom2 {

class Ssi263
{
public:
    // ─── Register bit layouts ────────────────────────────────────────────
    enum : uint8_t {
        REG_DURPHON  = 0x0,
        REG_INFLECT  = 0x1,
        REG_RATEINF  = 0x2,
        REG_CTTRAMP  = 0x3,
        REG_FILFREQ  = 0x4,
    };

    // DURPHON bit decode.
    static constexpr uint8_t DURATION_MODE_MASK  = 0xC0;
    static constexpr uint8_t DURATION_MODE_SHIFT = 6;
    static constexpr uint8_t PHONEME_MASK        = 0x3F;

    // Mode bits (DR1:0) — bits 7:6 of DURPHON, after shift.
    enum SsiMode : uint8_t {
        MODE_IRQ_DISABLED                    = 0x0, // 00 — host IRQ suppressed; A/!R (D7) still set on completion
        MODE_FRAME_IMMEDIATE_INFLECTION      = 0x1, // 01
        MODE_PHONEME_IMMEDIATE_INFLECTION    = 0x2, // 10
        MODE_PHONEME_TRANSITIONED_INFLECTION = 0x3, // 11
    };

    // RATEINF bit decode.
    static constexpr uint8_t RATE_MASK         = 0xF0;
    static constexpr uint8_t INFLECTION_LOW    = 0x0F;

    // CTTRAMP bit decode.
    static constexpr uint8_t CONTROL_MASK      = 0x80;
    static constexpr uint8_t ARTICULATION_MASK = 0x70;
    static constexpr uint8_t AMPLITUDE_MASK    = 0x0F;

    // FILFREQ = $FF is silence, in every voice.
    // [A] Measured on a real Phasor (chip version not stated there): AppleWin issue #1302, tomcw,
    //     2024-05-11 — "C144:0 ; a low freq purring", "C144:FF ; silence",
    //     "C144:FE ; buzzing noise"; at power-on "phonemes are silent until a
    //     non-0xFF value is written", the A/!R timing still running.
    // [B] The data sheet (9/85, p. 2) gives the filter clock as
    //     XCK / (2 x (256 - FF)) with no exception at $FF: the measurement
    //     outranks it.
    // [D] AppleWin's SSI263Synth @ 3f2fe6612d and Appletini ONE @ d225b751
    //     (ssi263_native_controller.sv; no SSI 263 model file changed up to
    //     c2dc67d5) keep speaking at $FF, against that measurement; POM2's port of the
    //     former did too until the bug hunt of 2026-12-20.
    // [F] Why it is silent, and how abruptly it cuts.
    static constexpr uint8_t FILTER_FREQ_SILENCE = 0xFF;

    // ─── State accessors ─────────────────────────────────────────────────
    // Warm reset (PD/RST low) keeps every register and sets CTL; power-on uses
    // the observed FILFREQ = $FF.
    // Callers modelling a board without chip /RESET retain their own policy.
    void reset(bool powerCycle = true);

    /// Read a register. Side effect: returns current status byte with
    /// bit 7 = A/!R. Every register reads the same: [B] SSI 263A data
    /// sheet p. 3 (page image), "The register address bits are ignored."
    uint8_t read(uint8_t reg) const;

    /// Write a register. Side effects:
    ///   - Writes to $00..$02 de-assert IRQ + clear A/!R (CPU
    ///     acknowledged the request).
    ///   - Write to $00 (DURPHON) starts a new phoneme: store the
    ///     duration + phoneme code, compute the duration in cycles from
    ///     the current rate + duration mode, arm the playback timer (a
    ///     different phone written while A/!R is low keeps the pending
    ///     deadline: Ssi263.cpp).
    ///   - Write to $03 (CTTRAMP) toggles CTL: setting bit 7 puts
    ///     the chip in power-down (silences audio + de-asserts IRQ);
    ///     clearing bit 7 (H→L transition) exits power-down and
    ///     latches mode/IRQ enable from DURPHON and starts the loaded phoneme.
    /// Returns true if A/!R was just cleared (caller may need to
    /// drop the IRQ line in that case).
    bool write(uint8_t reg, uint8_t val);

    /// Advance the repeating phoneme timer by CPU cycles at the live clock.
    /// Returns true for a new enabled IRQ request. Completion still sets
    /// D7 status when IRQ is disabled; an unacknowledged request is sticky.
    bool advance(int cycles);

    /// Queue a control write on the AUDIO timeline — bug hunt #19.
    ///
    /// `write()` mutates the chip at CPU-NOW, and the audio thread rendered
    /// a whole buffer from whatever state it happened to find at the
    /// callback. On a Sound II, whose PSG side replays cycle-stamped events
    /// through a jitter buffer, that put the SPEECH ahead of the music it
    /// shares a card with by the whole buffer latency (~40 ms here), and
    /// quantised every phoneme boundary to the CPU worker's chunk instead
    /// of the cycle the driver actually wrote it on. A card that carries a
    /// cycle cursor calls this in ADDITION to `write()`; the audio side
    /// then applies each change at its own sample position.
    ///
    /// Caller holds the card mutex (the chip is not internally locked).
    // Seed the replay bank BEFORE the first CPU-side write. Otherwise a
    // first render can hear the producer's future CTL/amplitude immediately.
    // Holds no lock; caller uses the card mutex as for the write/event pair.
    void prepareTimedPlayback();
    /// Seed the audio-side register bank from the CPU side, once (both
    /// primers go through it, so a new register cannot reach only one).
    void primeShadow();
    void queuePlaybackEvent(uint8_t reg, uint8_t val, uint64_t cycle);

    /// Render `frameCount` samples, applying the queued playback events at
    /// their own cycle positions. `startCycle` is the CPU cycle the first
    /// sample begins at, `cyclesPerSample` the width of one sample. Mixes
    /// additively, like `fillAudio`. `pacing` is the speed menu's k
    /// (HostPacing.h): the chip renders emulated time at `sampleRate / k`,
    /// so x2 is twice the tempo AND an octave up; 1 changes nothing.
    void fillAudioTimed(float* output, int frameCount, uint32_t sampleRate,
                        double startCycle, double cyclesPerSample,
                        double pacing = 1.0);

    // ─── Readable state ──────────────────────────────────────────────────
    bool    aRequest()       const { return aRequest_; }
    bool    irqEnabled()     const { return irqEnabled_; }
    bool    powerDown()      const { return (cttrAmp_ & CONTROL_MASK) != 0; }
    uint8_t currentPhoneme() const { return durPhon_ & PHONEME_MASK; }
    SsiMode currentMode()    const { return mode_; }
    uint8_t amplitude()      const { return cttrAmp_ & AMPLITUDE_MASK; }
    uint8_t articulation()   const { return (cttrAmp_ & ARTICULATION_MASK) >> 4; }
    uint8_t rate()           const { return (rateInf_ & RATE_MASK) >> 4; }
    int     phonemeRemainingCycles() const { return phonemeRemainingCycles_; }

    /// The CPU clock the phoneme timer is counted down in. The chip's own
    /// oscillator is real time, so a phoneme lasts the same milliseconds
    /// whatever the 6502 does — under a TransWarp (3.5x) or the //c+'s 4x
    /// it therefore lasts 3.5x / 4x as many CPU cycles. Set by the owning
    /// card from its machine clock (`setMachineCpuClock`); the power-on value is the NTSC nominal. Not
    /// serialised: it is a property of the machine, not of the chip.
    /// XCK, the chip's own clock: the slot bus's phase 0 (1.0227 MHz NTSC,
    /// 1.0156 MHz PAL), which no accelerator raises. Sets the A/!R period
    /// (computePhonemeDurationCycles). [B] for a clone: T. Arnold's
    /// MockingBoard clone schematic v1.0 (2010, ReactiveMicro wiki) feeds
    /// XCK (pin 22) net O1-BUF (buffered phase 1, the bus clock's rate;
    /// the 6522s' PHI2 is the same net) and grounds DIV2 (pin 23). [A] An
    /// original Phasor rev. F does the same: solder-side photo (Apple II
    /// Documentation Project), pin 22 to the 6522's pin 25, pin 23 to ground,
    /// both sockets (traces followed by eye, no continuity test). Sweet
    /// Micro's own drawing was not found; [B] SSI 263A data sheet (page
    /// image) p. 3 "Time Base": 800-1000 kHz with DIV2 low, twice that with
    /// DIV2 high; p. 4 pin 22: "≈1 or 2 MHz". [D] AppleWin's log formula.
    void    setXckHz(double hz) { if (hz > 0.0 && std::isfinite(hz)) xckHz_ = static_cast<int64_t>(hz + 0.5); }
    void    setCpuClockHz(double hz);

    /// Direct peek into a register (no A/!R overlay) — for the UI panel.
    uint8_t peekRegister(uint8_t reg) const;

    // ─── Snapshot (rewind) ───────────────────────────────────────────────
    // The 5 latched registers + the phoneme playback cursor/timing. The
    // 62-phoneme PCM blob is static data, not state. Restores speech to its
    // exact mid-utterance position so a rewind doesn't blip. The cursor is
    // the recorded voice's, and every voice walks it (`renderRecorded`), so
    // these bytes do not say which voice spoke. A session record zeroes it
    // (SessionSnapshot.cpp `resetSessionSpeechCursors`): it is host-sample
    // state, kept here only for the rewind ring and the SDK's states.
    static constexpr std::size_t kSnapshotBytesV1 = 30;
    static constexpr std::size_t kSnapshotBytes = 31;
    void appendSnapshot(std::vector<uint8_t>& o) const
    {
        byteio::putU8(o, durPhon_); byteio::putU8(o, inflect_);
        byteio::putU8(o, rateInf_); byteio::putU8(o, cttrAmp_);
        byteio::putU8(o, filFreq_);
        byteio::putU32(o, static_cast<uint32_t>(phonemeRemainingCycles_));
        byteio::putU8(o, aRequest_ ? 1 : 0);
        byteio::putU32(o, phonemeWriteCount_);
        byteio::putU32(o, static_cast<uint32_t>(playbackPhoneme_));
        byteio::putU64(o, static_cast<uint64_t>(playbackOffset_));
        uint32_t accumBits = 0;
        std::memcpy(&accumBits, &resampleAccum_, sizeof(accumBits));
        byteio::putU32(o, accumBits);
        // Append-only: preserve the old register/cursor offsets. Parent
        // cards version their envelopes to distinguish the new byte.
        byteio::putU8(o, static_cast<uint8_t>(mode_) | (irqEnabled_ ? 0x04 : 0));
    }
    void loadSnapshot(const uint8_t* d, std::size_t len = kSnapshotBytes)
    {
        if (!d || len < kSnapshotBytesV1) return;
        byteio::Reader r(d, len);
        durPhon_ = r.u8(); inflect_ = r.u8(); rateInf_ = r.u8();
        cttrAmp_ = r.u8(); filFreq_ = r.u8();
        phonemeRemainingCycles_ = static_cast<int>(r.u32());
        aRequest_ = r.u8() != 0;
        phonemeWriteCount_ = r.u32();
        playbackPhoneme_ = static_cast<int>(r.u32());
        playbackOffset_ = static_cast<std::size_t>(r.u64());
        const uint32_t accumBits = r.u32();
        std::memcpy(&resampleAccum_, &accumBits, sizeof(accumBits));
        if (len >= kSnapshotBytes) {
            const uint8_t state = r.u8();
            mode_ = static_cast<SsiMode>(state & 0x03);
            irqEnabled_ = (state & 0x04) != 0;
        } else {
            // Old blobs derived IRQ enable directly from DURPHON. They
            // cannot recover a prior function when DUR=00; use the usual
            // transitioned-inflection function with interrupts disabled.
            const uint8_t dur = (durPhon_ & DURATION_MODE_MASK) >> DURATION_MODE_SHIFT;
            irqEnabled_ = dur != MODE_IRQ_DISABLED;
            mode_ = irqEnabled_ ? static_cast<SsiMode>(dur)
                                : MODE_PHONEME_TRANSITIONED_INFLECTION;
            // Legacy one-shot timers stopped at completion. Resume the
            // repeating phoneme from a new period if its phase was lost.
            if (!powerDown() && phonemeRemainingCycles_ == 0)
                phonemeRemainingCycles_ = computePhonemeDurationCycles();
        }
        // The cursor pair (phoneme, offset) is restored from the blob
        // without cross-validation: an offset from a long phoneme landing
        // on a short one reads the NEXT phoneme's PCM (see the matching
        // clamp in fillAudio, which is the audio thread's guard). Clamp the
        // resampler accumulator too — `fillAudio`'s
        // `while (resampleAccum_ >= 1.0f) resampleAccum_ -= 1.0f` spins for
        // ~2^30 iterations on a corrupt large value, on the realtime thread.
        if (!(resampleAccum_ >= 0.0f && resampleAccum_ < 1.0f))
            resampleAccum_ = 0.0f;
        // The queue is not in the blob. A
        // restore that left it intact applied events from a future the
        // blob had just abandoned. Re-prime from the latched registers
        // on the next fillAudioTimed — the comment on aPrimed_ above.
        ctlEvents_.clear();
        aPrimed_ = false;
        anchorUniform_ = true;
        formantStale_.store(true, std::memory_order_relaxed);
        nativeStale_.store(true, std::memory_order_relaxed);
    }
    /// For a rewind replay's check (SlotPeripheral::appendReplayWitness):
    /// the latched registers, the phoneme timer that decides when A/!R rises
    /// (counted in machine cycles, `advance`), A/!R itself and the latched
    /// function. NOT the playback cursor, the resampler or the write count:
    /// the first two belong to the audio thread, the last is a diagnostic.
    void appendWitness(std::vector<uint8_t>& o) const
    {
        byteio::putU8(o, durPhon_); byteio::putU8(o, inflect_);
        byteio::putU8(o, rateInf_); byteio::putU8(o, cttrAmp_);
        byteio::putU8(o, filFreq_);
        byteio::putU32(o, static_cast<uint32_t>(phonemeRemainingCycles_));
        byteio::putU8(o, static_cast<uint8_t>((aRequest_ ? 1 : 0) | (irqEnabled_ ? 2 : 0) |
                                              (static_cast<uint8_t>(mode_) << 2)));
    }

    /// The rate anchors (`anchorUniform_` .. `anchorSlot_`, below): where the
    /// last RATEINF re-timing left the phoneme period. Not in the snapshot —
    /// a load starts the period uniform — so a second RATEINF write after a
    /// restore re-cut the period another way and moved A/!R. A rewind frame
    /// carries them beside the blob instead (the owning card's replay
    /// pacing, SlotPeripheral::appendReplayPacing), and a session or an SDK
    /// state in its optional SSIPACE section (SessionSnapshot.h): the card
    /// records keep their layout. Uniform = nothing to carry.
    static constexpr std::size_t kAnchorWords = 5;
    bool anchorsUniform() const { return anchorUniform_; }
    void getAnchors(uint64_t (&w)[kAnchorWords]) const
    {
        w[0] = anchorUniform_ ? 1 : 0;
        w[1] = static_cast<uint64_t>(anchorTicks_); w[2] = static_cast<uint64_t>(anchorRun_);
        w[3] = static_cast<uint64_t>(anchorAfter_); w[4] = static_cast<uint64_t>(anchorSlot_);
    }
    /// The words a chip can write: a slot is 256 x (16 - R) x (4 - D) XCK
    /// ticks (it divides in rescaleForRate, so never 0) and a period sixteen.
    static bool anchorsSane(const uint64_t* w)
    {
        constexpr uint64_t kMaxSlot = 256u * 16u * 4u;
        return w[0] <= 1 && w[4] >= 1 && w[4] <= kMaxSlot && w[2] <= kMaxSlot &&
               w[3] <= 16 && w[1] <= 16 * kMaxSlot;
    }
    void setAnchors(const uint64_t* w)
    {
        if (!anchorsSane(w)) return;
        anchorUniform_ = w[0] != 0;
        anchorTicks_ = static_cast<int64_t>(w[1]); anchorRun_ = static_cast<int64_t>(w[2]);
        anchorAfter_ = static_cast<int64_t>(w[3]); anchorSlot_ = static_cast<int64_t>(w[4]);
    }

    /// The CPU cycle counter rolled back with no blob for this chip (a bare
    /// `setCycleCounter`, a card plugged after the snapshot): the queued
    /// events belong to the abandoned timeline. Left in place, the in-order
    /// playback held every new phoneme until the audio cursor caught up
    /// with the old stamps, so speech stayed mute for the whole rewind
    /// depth. Same re-prime as `loadSnapshot`; caller holds the card mutex.
    void invalidateTimeline()
    {
        ctlEvents_.clear();
        aPrimed_ = false;
        formantStale_.store(true, std::memory_order_relaxed);
        nativeStale_.store(true, std::memory_order_relaxed);
    }

    /// Total number of phonemes accepted via writes to $00 since reset.
    /// Surfaces in the UI panel as a heartbeat for "the speech driver
    /// is actively pushing data".
    uint32_t phonemeWriteCount() const { return phonemeWriteCount_; }

    /// Which sound the chip makes. `Recorded` is the 62 phoneme takes
    /// (AppleWin's, of a real chip) — the default when the parameter ROM is
    /// absent; they ignore pitch, rate, articulation and filter. `Formant`
    /// computes the sound from the registers (Ssi263Formant.h), unvalidated.
    /// One choice for every SSI 263 in the machine: it is a property of the
    /// listener's setting, not of a card. The protocol — requests,
    /// durations, power-down — is the same code for all three.
    ///
    /// `Native` (2026-11-29) is the chip computed from its parameter ROM and
    /// the SC-02 circuit (Ssi263Native.h, ported from AppleWin 3f2fe6612d):
    /// it follows every register, and it is the one voice measured against
    /// real chips (pitch within 0.02 Hz, level within 1.27 dB RMS — reported
    /// by Appletini ONE). It needs `roms/ssi263a.bin`; without it the chip
    /// speaks with the recordings whatever this says (`effectiveVoice`).
    enum class Voice : uint8_t { Recorded = 0, Formant = 1, Native = 2 };
    static void  setVoice(Voice v) { voice_.store(static_cast<uint8_t>(v), std::memory_order_relaxed); }
    static Voice voice() { return static_cast<Voice>(voice_.load(std::memory_order_relaxed)); }
    /// The parameter ROM is installed, so `Native` can sound.
    static bool  nativeAvailable() { return Ssi263NativeVoice::parameterTable() != nullptr; }
    /// What `voice()` actually renders: `Native` falls back to `Recorded`
    /// while the ROM is missing.
    static Voice effectiveVoice()
    {
        const Voice v = voice();
        return v == Voice::Native && !nativeAvailable() ? Voice::Recorded : v;
    }
    /// The settings value (`ssi263_voice`): "recorded", "formant", "native".
    /// Anything else — the key absent included — is "auto": the native voice
    /// when its ROM is installed, else the recordings (DEV § SSI263, voices).
    static Voice voiceFromSetting(const std::string& s)
    {
        if (s == "recorded") return Voice::Recorded;
        if (s == "formant")  return Voice::Formant;
        if (s == "native")   return Voice::Native;
        return nativeAvailable() ? Voice::Native : Voice::Recorded;
    }
    static const char* voiceSettingName(Voice v)
    {
        return v == Voice::Formant ? "formant" : v == Voice::Native ? "native" : "recorded";
    }
    /// The parameter ROM may arrive AFTER start-up — ROM Status ▸ Import, a
    /// dump dropped on the window, a Rescan once the user copied it into
    /// roms/ (2026-11-29; until then it was looked for once per process and an
    /// import stayed unusable until a restart). This installs `romPath` when
    /// no table is installed yet (empty = not found: nothing to install), then
    /// re-resolves `voiceSetting` — "auto" turns into the native voice the
    /// moment the table is there. Live and thread-safe: the table is published
    /// before any render can see it (Ssi263NativeVoice::installParameterRom),
    /// and a chip whose voice turns native re-primes its model from the
    /// registers on the next buffer (`nativeStale_`), which is where it reads
    /// the table. File I/O: UI thread, never under stateMutex.
    struct RomRefresh {
        bool        available = false;       ///< a table is installed now
        bool        newlyInstalled = false;  ///< ...by THIS call
        std::string error;                   ///< why `romPath` was refused
    };
    static RomRefresh refreshVoice(const std::string& romPath, const std::string& voiceSetting,
                                   const char* expectedSha256 = Ssi263NativeVoice::kImageSha256);
    /// [F] Output gain of the native voice against the recordings: chosen so
    /// a sustained vowel at the same AMP is about as loud in both voices
    /// (POM2 mixing choice; AppleWin raises its native output 20 dB for its
    /// own mixer). Not a measured analog level.
    static constexpr float kNativeGain = 4.0f / 32768.0f;
    /// The native voice has gone dormant (see kNativeDormantSamples) — for
    /// tests and the UI; audio-thread state, read under the card mutex.
    bool nativeDormant() const { return nativeQuiet_ >= kNativeDormantSamples; }

    // ─── Audio render ─────────────────────────────────────────────────────
    /// Sum the chip's current audio output into `output` (does NOT
    /// overwrite). Pulls samples from the 62-phoneme PCM blob in
    /// `Ssi263PhonemeData.cpp` (ported from AppleWin), resampling
    /// from the chip's native 22050 Hz to `sampleRate` and scaling
    /// by the current amplitude register (R3 bits 3:0).
    ///
    /// State (the audio thread's playback cursor) lives in mutable
    /// members so the call signature stays simple; the host card's
    /// mutex serialises both audio-thread reads and CPU-thread
    /// register writes.
    ///
    /// `pacing` is the speed menu's k, as for `fillAudioTimed`.
    void fillAudio(float* output, int frameCount, uint32_t sampleRate,
                   double pacing = 1.0);

private:
    /// Render with an EXPLICIT register pair, so the timed path can render
    /// the chip as it was at a past cycle rather than as it is now.
    /// `sampleRate` is the rate EMULATED time is rendered at (the host rate
    /// over the pacing k); `squeeze` is k > 1, where one host sample spans
    /// more of the chip's output than at x1 and the recorded and native
    /// voices average what it spans instead of picking one value of it.
    void renderSamples(float* output, int frameCount, uint32_t sampleRate,
                       uint8_t cttrAmp, uint8_t filFreq, uint8_t durPhon, SsiMode mode,
                       uint8_t inflect, uint8_t rateInf, bool squeeze = false);
    /// The recorded voice: sum its samples into `output`, or, with
    /// `output == nullptr`, only walk its cursor (`playbackOffset_`,
    /// `resampleAccum_`) as rendering would. The formant and native voices
    /// walk it too, so the snapshot — which carries the cursor for run-ahead
    /// and rollback — is the same bytes whichever voice speaks (netplay
    /// peers with and without `ssi263a.bin`, 2026-12-22).
    void renderRecorded(float* output, int frameCount, uint32_t sampleRate,
                        uint8_t cttrAmp, uint8_t filFreq, uint8_t durPhon, SsiMode mode,
                        bool squeeze);
    /// Apply one queued event to the audio-side shadow state.
    void applyPlaybackEvent(uint8_t reg, uint8_t val);
    static std::atomic<uint8_t> voice_;
    /// The formant voice's filters. Audio thread only, and not in the
    /// snapshot: a rewind or a timeline drop restarts them
    /// (`formantStale_`), which is inaudible.
    Ssi263FormantVoice formant_;
    std::atomic<bool>  formantStale_{false};
    /// The native voice — audio thread only, not in the snapshot, exactly as
    /// the formant voice: a rewind, a reset or a switch back to it rebuilds
    /// it from the registers (`nativeStale_`), as AppleWin's ResetSynthesis
    /// does (DURPHON, INFLECT, RATEINF, FILFREQ, then CTTRAMP last).
    Ssi263NativeVoice  native_;
    std::atomic<bool>  nativeStale_{true};
    /// Upstream's m_chipActive: set once a phoneme starts (DURPHON with CTL=0,
    /// or CTL H->L), cleared only by a rebuild of a powered-down chip. An
    /// inactive chip is not clocked at all (a Phasor's idle second chip costs
    /// nothing).
    bool     nativeActive_ = false;
    uint32_t nativeTickPhase_ = 0;   ///< XCK ticks owed, x sampleRate
    /// POM2 cost policy, not chip behaviour: clocking the model costs ~4 %
    /// of a core per chip (Apple M1, -O2), so a chip that is POWERED DOWN and
    /// whose output has not moved for this many host samples stops being
    /// clocked and holds its last output; any store wakes it where it froze.
    /// It waits for the transitioned-inflection glide to reach its target
    /// (it runs in power-down, and the next phone starts from it); what it
    /// still freezes — the voice divider's and the noise register's phase —
    /// is not heard. The render runs under the card mutex like every voice,
    /// so a speaking native chip lengthens the CPU thread's MMIO waits by
    /// its render time per buffer.
    static constexpr uint32_t kNativeDormantSamples = 8192;
    uint32_t nativeQuiet_ = 0;
    int16_t  nativeHeld_ = 0;
    /// The registers last handed to the native voice (its CTL edge test).
    struct NativeRegs { uint8_t r[5]; };
    NativeRegs nFwd_{};
    /// Untimed path (EchoPlusCard): every store `write()` took since the last
    /// render, in order, forwarded to the native voice at the next one — the
    /// stores themselves, not the registers they left, so a CTL pulse inside
    /// one buffer still reaches it. Both sides run under the card mutex. Full
    /// (a render stalled): dropped, and the voice is rebuilt from the
    /// registers (`nativeStale_`). Not state: a restore rebuilds it.
    struct UntimedStore { uint8_t reg; uint8_t val; };
    std::array<UntimedStore, 256> untimed_{};
    std::size_t untimedCount_ = 0;
    void primeNative(uint8_t durPhon, uint8_t inflect, uint8_t rateInf,
                     uint8_t cttrAmp, uint8_t filFreq, SsiMode mode);
    void forwardNative(uint8_t reg, uint8_t val);
    void renderNative(float* output, int frameCount, uint32_t sampleRate, bool squeeze);
    uint8_t aInflect_ = 0;      ///< audio-side shadows, as aCttrAmp_ below
    uint8_t aRateInf_ = 0;

    // ── Audio-side shadow of the registers that affect RENDERING ─────────
    // The latched registers below belong to the CPU thread: they drive the
    // phoneme countdown and the A/!R IRQ, which are guest-visible and must
    // stay at CPU-NOW. These follow them through the stamped queue, so what
    // the audio thread renders at sample N is the chip as it stood at the
    // CPU cycle that sample covers. Derived state — deliberately NOT in the
    // snapshot blob; a restore re-primes
    // them from the latched registers.
    uint8_t aCttrAmp_ = 0;
    uint8_t aDurPhon_ = 0;
    uint8_t aFilFreq_ = 0;
    SsiMode aMode_ = MODE_IRQ_DISABLED;
    bool    aPrimed_  = false;
    struct CtlEvent { uint64_t cycle; uint8_t reg; uint8_t val; };
    /// Fixed capacity, allocated once: the audio thread pops from this, and
    /// speech is a few writes per phoneme, so this is minutes of backlog.
    static constexpr std::size_t kMaxCtlEvents = 1024;
    AyEventRing<CtlEvent> ctlEvents_{kMaxCtlEvents};

    // Latched register values (last write).
    uint8_t durPhon_ = 0xC0;
    uint8_t inflect_ = 0;
    uint8_t rateInf_ = 0;
    uint8_t cttrAmp_ = CONTROL_MASK;
    uint8_t filFreq_ = FILTER_FREQ_SILENCE;
    SsiMode mode_ = MODE_IRQ_DISABLED;
    bool irqEnabled_ = false;

    // Playback timing — countdown in CPU cycles to the end of the
    // current phoneme period. Runs on in power-down; zero = never started.
    int phonemeRemainingCycles_ = 0;
    /// Where the running period's sixteen slots stand, for `rescaleForRate`
    /// (in XCK ticks). `anchorUniform_`: every slot of this period so far has
    /// one length, so the position follows from the period start; set at a
    /// start, a repeat and a restore. Otherwise the last re-timing anchored
    /// it: `anchorTicks_` remaining then, of which `anchorRun_` in the
    /// running slot and `anchorAfter_` whole slots of `anchorSlot_` after.
    /// Not in the card's record: a load sets it uniform, then the rewind's
    /// pacing or a session's SSIPACE section puts it back (getAnchors).
    bool    anchorUniform_ = true;
    int64_t anchorTicks_ = 0, anchorRun_ = 0, anchorAfter_ = 0, anchorSlot_ = 1;

    // A/!R flag — high when the chip is requesting the next phoneme
    // (the current phoneme completed; power-down clears this flag).
    bool aRequest_ = false;

    uint32_t phonemeWriteCount_ = 0;

    // ── Audio playback state (touched by audio thread under host mutex)
    // Current phoneme being rendered + position into its PCM segment.
    // `playbackPhoneme_` is sticky — it follows the most recently
    // WRITTEN phoneme; when the chip is requesting next (aRequest=true)
    // we keep playing the same phoneme in a loop ([A] real cards, tomcw,
    // AppleWin issue #175; the data sheet does not say).
    int    playbackPhoneme_ = 0;
    size_t playbackOffset_  = 0;
    // Resampler accumulator (host-rate fraction of a source-rate sample).
    float  resampleAccum_   = 0.0f;
    /// True once an owner has queued a STAMPED playback event, i.e. this chip
    /// is rendered through `fillAudioTimed` at the audio cursor rather than
    /// through the untimed `fillAudio`. The three members above are then owned
    /// by `applyPlaybackEvent` alone: letting `write()` also rewind them at
    /// CPU-now moved the phoneme switch off the timeline the stamps build, so
    /// a phoneme began ~40 ms early (the jitter buffer's lag) and then replayed
    /// its first ~40 ms when the stamped copy arrived. Not serialised: it is a
    /// property of the WIRING, not of guest state, and the owner re-establishes
    /// it on its next queued store.
    bool   timedPlayback_   = false;
    /// See setCpuClockHz. Integer so the duration math stays deterministic.
    int64_t cpuClockHz_     = static_cast<int64_t>(POM2_CPU_CLOCK_HZ);
    int64_t xckHz_          = static_cast<int64_t>(POM2_CPU_CLOCK_HZ);   // see setXckHz

    /// The phoneme (or frame) period in CPU cycles, [B] data sheet p. 3 (page image):
    /// 4096 x (16 - R) x (4 - D) XCK periods, XCK = the bus's 1.023 MHz,
    /// frame mode forcing D = 3. Inflection and articulation synthesis
    /// remain outside the PCM model; the A/!R cadence does not.
    int computePhonemeDurationCycles() const;
    /// A RATEINF write while a period runs: re-time the slots still to come.
    void rescaleForRate(int oldRate);
};

} // namespace pom2

#endif // POM2_SSI263_H

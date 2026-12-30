// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// Copyright (C) 2026 Henri Asseily (the model this file ports, see below)
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ssi263NativeVoice — the SSI 263's sound computed from its PARAMETER ROM and
// the Votrax SC-02 prototype circuit, as a third voice beside the recorded
// phonemes (Ssi263PhonemeData) and the formant model (Ssi263Formant).
//
// Provenance — a port, and of what:
//
// [D] AppleWin `source/SSI263Synth.cpp/.h` @ 3f2fe6612d (2026-11-28, PR #1536,
//     © 2026 Henri Asseily, GPL-2.0-or-later), "adapted from the Appletini ONE
//     project" (github.com/hasseily/appletini-one, GPL-3.0, same author; read
//     at d225b751). Both licences combine into POM2's GPL-3.0-or-later. The
//     control scan, the source gates, the noise register, the pitch glide and
//     the charge-transfer tract below are that code, restated; the capacitor
//     values are its reading of the SC-02 prototype schematic.
// [B] SSI 263A data sheet (Silicon Systems; reactivemicro.com mirror, "SSI-263A
//     Data Sheet.pdf", page image) p. 2: "Inflection Frequency = XCK / (8 x
//     (4096 - I))", "Filter Frequency = XCK / (2 x (256 - FF))"; p. 3: "Frame
//     Duration = 4096 x (16 - R) / XCK", "Phoneme Duration = Frame Duration
//     x (4 - D)". The
//     model's voice divider (4 x (4096 - I) per half period), its filter phase
//     (256 - FF per half period) and its duration counter (256 x (16 - R) x
//     (4 - D) per sixteenth) are those formulas in XCK ticks.
// [A] (reported, not re-measured here) Appletini ONE
//     docs/SSI263_CAPTURE_COMPARISON.md and SSI263_SC02_ROM_FORMAT.md @
//     d225b751: a Phasor rev E with two SSI 263 AP chips recorded speaking all
//     64 phonemes. Steady pitch agrees with this model within 0.02 Hz over
//     65-280 Hz; per-phoneme level within 1.27 dB RMS (2.9 dB worst) over the
//     55 phonemes that sound. Known residuals, in the same document: voiced TH
//     far too rich above 4 kHz, frication 15-17 dB too strong against vowels
//     in the first comparison (a balance change followed on 2026-10-07), tone
//     that does not darken with AMP as the chips' does.
// [F] Everything the circuit does not fix: the cold state of the latches
//     (-1 = unknown, as upstream; [B] SSI 263A data sheet (page image) p. 3:
//     CTL is set at power-up; p. 2: "nominal values should be loaded" — the rest
//     is undefined), the voice and noise drive levels (±16384, ±301 in Q16),
//     "CTL keeps filter charge" (the sheet's CTL mutes the excitation and
//     keeps the registers, [B]; the charge is not stated). The
//     schematic is the PROTOTYPE's; that the production die is wired the same
//     is not proven (Appletini says so itself).
//
// The parameter ROM is the chip's own data (read from die photos) and is not in POM2's source (CLAUDE.md:
// no firmware in the repository). AppleWin embeds the table; POM2 reads
// `roms/ssi263a.bin` (2 KiB, CRC32 CC0A72EE, SHA-256 kImageSha256 — the
// image Appletini calls `ssi263a.bin`, whose first 512 bytes are the table
// and whose last 1536 are zero) and refuses any other file. Without it this
// voice is unavailable and the chip speaks with the recorded phonemes.
//
// This class only makes sound. The protocol — A/!R, IRQ, durations as the
// guest sees them — stays `Ssi263`'s, counted in CPU cycles on the CPU side;
// this model keeps its own duration counter for the envelopes, on the audio
// thread, from the same writes at the same cycles.

#ifndef POM2_SSI263_NATIVE_H
#define POM2_SSI263_NATIVE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace pom2 {

class Ssi263NativeVoice {
public:
    static constexpr std::size_t kTableBytes = 512;
    static constexpr std::size_t kImageBytes = 2048;
    static constexpr const char* kRomPath = "roms/ssi263a.bin";
    /// SHA-256 of the whole 2 KiB image ([D] Appletini SSI263_SC02_ROM_FORMAT.md
    /// @ d225b751; recomputed here from its `ssi263_sc02_rom.mem` + 1536 zeros).
    static constexpr const char* kImageSha256 =
        "9c3bba73319e1ed3652c85dac19874df04cbb72e62fdd63d6cbd7b34ff81f941";
    static constexpr std::uint32_t kImageCrc32 = 0xCC0A72EEu;

    // ─── The process-wide parameter ROM ──────────────────────────────────
    /// Check `image` (size and SHA-256) and make it THE table every voice
    /// reads. Safe while the audio thread renders (2026-11-29, a ROM
    /// imported after start-up): the 512 bytes are written BEFORE the
    /// release-store that publishes them, a render reads them only after an
    /// acquire-load says they are there, and once published they never
    /// change — a second install is a no-op that keeps the first table.
    /// Installers are serialised among themselves. `expectedSha256` is the
    /// gate; anything but the default is for tests, which have no dump.
    static bool installParameterRom(const std::uint8_t* image, std::size_t n,
                                    std::string* why = nullptr,
                                    const char* expectedSha256 = kImageSha256);
    /// Read and install a file. File I/O: never call it from the audio thread
    /// or under stateMutex.
    static bool loadParameterRomFile(const std::string& path, std::string* why = nullptr,
                                     const char* expectedSha256 = kImageSha256);
    /// The installed table (512 bytes), or nullptr when there is none.
    static const std::uint8_t* parameterTable();

    /// `table` = 512 bytes, `{phoneme[5:0], selector[2:0]}`; nullptr = the
    /// installed ROM. A voice with no table makes silence.
    explicit Ssi263NativeVoice(const std::uint8_t* table = nullptr) { reset(table); }

    /// Power-on state. Keeps nothing.
    void reset(const std::uint8_t* table = nullptr);
    /// Restore a latched function (1..3) without a CTL edge.
    void setFunction(std::uint8_t function);
    /// A register write, as the chip sees it (A2 alone selects FILFREQ).
    void write(std::uint8_t reg, std::uint8_t value);
    /// Run `ticks` periods of the effective XCK (after DIV2).
    void advance(std::uint32_t ticks);
    /// The output held by the reconstruction latch, as 16-bit PCM.
    std::int16_t sample() const;
    bool hasTable() const { return rom_ != nullptr; }
    /// The glide counter has reached its target. It runs during power-down
    /// and in EVERY function ([D] AppleWin SSI263Synth.cpp @ 3f2fe6612d: "The
    /// counters run in all function modes"), so a caller that stops clocking
    /// a silent chip must wait for this, or a later transitioned phone would
    /// start from a pitch the chip had already left. (Until 2026-11-29 this
    /// answered "settled" in functions 1-2, freezing a slide mid-way.)
    bool glideSettled() const { return glide_ == (control_.regs[1] & 0xF8); }

private:
    struct Ramp {
        int value = 0;
        int step = 0;
        int fraction = 8;
        int target = 0;
        bool upward = true;
        void retarget(int v);
        void advance();
    };

    struct Control {
        Control();
        void write(int reg, int value);
        void tick(int amplitudeZero);
        void restartDuration();
        void writeParameter();
        void latchParameter(bool rising, int amplitudeZero);
        int  target(int selector) const;
        bool permitTransition(int selector) const;
        int  articulationPeriod() const;
        int  durationPeriod() const;
        int  amplitudePeriod() const;
        int  romByte(int selector) const;

        const std::uint8_t* rom = nullptr;
        std::array<int, 5> regs = {{0xC0, 0, 0, 0x80, 0xFF}};
        std::array<Ramp, 8> ramps;
        // F1, F2, F2Q, shared F3/F4, filter gain, voice, noise, unused.
        std::array<int, 8> codes = {{0}};
        int selector = 0;
        int scanPhase = 0;
        int durationPhase = 0;
        int durationLeft = 0;
        int articulationLeft = 0;
        int amplitudeLeft = 0;
        bool active = false;
        bool phoneValid = false;
        bool phoneSetupPending = false;
        bool phoneSetupWindow = false;
        bool controlSetupPending = false;
        bool controlSetupWindow = false;
        bool articulationPending = false;
        bool articulationWindow = false;
        bool amplitudePending = false;
        bool amplitudeWindow = false;
        bool durationPending = false;
        bool durationWindow = false;
        // -1 = a latch whose cold state is unknown (three-valued, as upstream).
        int pw0 = -1, pw1 = -1, pw2 = -1, pw3 = -1, pw5 = -1;
        int route = -1, fric1 = -1, fric2 = -1;
        int filterLeft = 1;
        bool filterPhase = false;
        bool filterEdge = false;
    };

    struct Codes {
        int f1 = 0, f2 = 0, f2q = 0, f3 = 0, f4 = 0;
        int filterAmp = 0, voiceAmp = 0, fricAmp = 0;
        bool operator==(const Codes& o) const;
    };

    struct FilterEvent {
        bool phase = false;      // false = Phi0, true = Phi1
        bool phaseEdge = false;
        Codes codes;
        int voiceDrive = 0;
        int fricDrive = 0;
        bool fric1 = false;
        bool fric2 = false;
        bool outputOpen = true;
    };

    struct Source {
        Source();
        void tick(const Control& control, int inflection);
        void settle(const Control& control);
        bool resetVoice(const Control& control) const;
        int  amplitudeZero() const { return (amplitude & 14) == 0 ? 1 : 0; }
        void shiftNoise();

        FilterEvent output;
        int noise1 = 1, noise2 = 0, noise3 = 0, noise4 = 0;
        int noiseCount = 15;
        int voiceLeft = 16384;
        int voiceCount = 15;
        int amplitude = 0;
        bool voiceToggle = false;
        bool envelopeClock = false;
        bool noiseClock = false;
        bool pitchSync = false;
        bool loadPending = false;
    };

    struct Formant {
        int out = 0;
        int history = 0;
        int fixedPlate = 0;
        std::array<int, 4> plates = {{0}};
    };

    struct Tract {
        // Voltages are signed 24-bit Q16; capacitances are in pF.
        void process(const FilterEvent& event);
        std::int16_t sample() const;
        void moveFormant(int index, int mask, int fixedCap, const std::array<int, 4>& caps,
                         int denominator, std::int64_t extraCharge = 0);

        int voice = 0;
        int fric1 = 0;
        int fric2Source = 0;
        int fric2Shape = 0;
        std::array<int, 4> voicePlates = {{0}};
        std::array<int, 4> fric1Plates = {{0}};
        std::array<int, 4> f2qPlates = {{0}};
        std::array<int, 4> filterPlates = {{0}};
        std::array<Formant, 5> formants;
        int c143Plate = 0;
        int c151Plate = 0;
        int c150Delta = 0;
        int c151Delta = 0;
        int out = 0;
        int reconstruction = 0;
        FilterEvent applied;
        bool hasExcitation = false;
    };

    int  liveInflection() const;
    int  activeInflection() const;
    void startPitch();
    void advanceGlide();

    const std::uint8_t* rom_ = nullptr;
    Control control_;
    Source  source_;
    Tract   tract_;
    int  function_ = 0;
    // The glide counter I[10:3] and its dividers.
    int  glide_ = 0;
    int  glideSel1_ = 0;
    int  glideRateLeft_ = 16;
    int  glideMoveLeft_ = 8;
    bool glideRateClk_ = false;
    bool pitchSeeded_ = false;
};

}  // namespace pom2

#endif  // POM2_SSI263_NATIVE_H

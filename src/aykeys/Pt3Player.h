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

// Pt3Player — a ProTracker 3.x module (ZX Spectrum AY music, the format
// Vortex Tracker II writes) played into AY registers, one 50 Hz frame at a
// time. Pure: module bytes in, fourteen registers per frame out; no ImGui,
// no audio, no POM2 header.
//
// ─── Whose code this is ──────────────────────────────────────────────────
//
// POM2's own implementation, written for this file. The playback rules it
// follows are Sergey Bulba's (Ay_Emul / Vortex Tracker II), as read in two
// licence-compatible ports that agree with each other wherever both cover a
// rule — neither was copied, the structure here is not theirs:
//   [D] zxtune by vitamin.caig, LGPL-3.0, github.com/vitamin-caig/zxtune
//       @ 736bf6006bb86993b3b256ac7fd47a572f8def19:
//       src/formats/chiptune/aym/protracker3_compiled.cpp (header, sample
//       line bits, pattern bytes) and src/module/players/aym/vortex.cpp
//       (the per-frame rules, the version quirks).
//   [D] pt3_lib by Vince Weaver, 0BSD / GPL-2.0-only, dos33fsprogs
//       music/pt3_lib/pt3_lib_core.s @ aa67034ee5389c661a69f5db5a40dae03661ed18
//       — a 6502 port "roughly based on the Formats.pas Pascal code from
//       Ay_Emul", which also carries the original C expressions as comments.
// Where they differ, this file follows zxtune, which follows Bulba more
// closely; pt3_lib's simplifications are named where they matter:
//   * pattern end — Bulba and zxtune end a pattern when CHANNEL A meets a
//     $00; pt3_lib ends it at line 64 or when all three channels meet one.
//   * envelope offsets — signed bytes, as in Bulba's own Pascal (Vortex
//     Tracker II trfuncs.pas, read as a witness only: that repository has
//     no licence); pt3_lib adds them unsigned.
//     (Run on 2026-12-28 with these two rules put right in a copy of pt3_lib:
//     fourteen registers identical over twenty whole modules.)
//     Vortex Tracker is cited [C] throughout aykeys/: the tracker that
//     WRITES the format is proof of the contract, like a ROM's code.
//   * the version-7 glissando fix and repeated effect bytes — zxtune only.
// A third port was read to settle details, then RUN against this one:
// [D] Volutar's "C version of PT3 player by Bulba", MIT,
// github.com/Volutar/pt3player @ aaa5c321 (the position list ends at $FF; a
// note skip of 0 waits 256 lines). On 2026-11-29, 20 000 frames of each of
// the twenty modules in dos33fsprogs music/pt3_player/music (@ aa67034e)
// came out register-identical in 16; the other four differ ONLY where that
// port is wrong, each difference counted to the frame:
//   * its 3.3/3.4 volume table has 11 at [12][13], where zxtune, pt3_lib's
//     listing and Ivan Roshin's VolTableCreator (the Z80 routine pt3_lib
//     transcribes, which regenerates both tables cell for cell) have 10 —
//     every R8-R10 difference in BH, CH, EA and VC is a frame on that cell;
//   * `j = (b0>>1) | 0xF0 + sliding` (and the `& 0x0f +` twin) parse as
//     `a | (0xF0 + b)` in C — CH's 366 R11 differences are exactly the
//     frames with a non-zero envelope slide (Bulba's Pascal adds the two:
//     Vortex Tracker trfuncs.pas `j := Current_Envelope_Sliding + ...`);
//   * its setup does not reset a channel's vibrato counters, so one process
//     playing several modules carries the last one's into the next: EA's
//     channel B toggled on at frame 10 with DY's on/off counter (10/1) and
//     played until its first note at frame 420 — 410 frames of R2/R3, the
//     ~10/11 of them it was on in R7/R9. `load` starts from a fresh player.
//     [F] Inferred from the counts, not re-run: the comparison of EA.PT3
//     ALONE (expected: only the R8/R10 volume-table cells) was not done.
//     Settled by: that single-module run.
// Pinned by tests/ay_keys_test.cpp (volume table vs the generator, the
// envelope-slide sum, a second load in the same player).
// The note and volume tables: Pt3Tables.cpp.
//
// ─── Format coverage ─────────────────────────────────────────────────────
//
// Versions 3.0-3.9 and Vortex Tracker II files (no version digit: played as
// 3.6, the rule both ports share); the four note tables in their 3.3 and
// 3.4+ variants, and Vortex Tracker's NATURAL table 4 (Pt3Tables.cpp); the
// 3.3/3.4 and 3.5+ volume tables; samples (tone offset
// and accumulation, amplitude and its slide, noise or envelope offset and
// their slides, tone/noise masks, loops); ornaments; the envelope commands
// and the envelope slide (effect 8); noise base; glissando (1), portamento
// (2), sample and ornament offsets (3, 4), vibrato on/off (5), tempo (9);
// note skip ($B1), volume, rest ($C0).
// NOT played, and reported in `Pt3Header`: TurboSound — the six-channel
// mode of Vortex Tracker 3.7+ (header byte $62 != $20) and the two-module
// file closed by a "02TS" footer. The first chip's three channels are
// played; the second chip is detected and named, not invented.
//
// ─── The clock ───────────────────────────────────────────────────────────
//
// A PT3 file carries NO clock. Its periods are for the AY of the machine
// the tune was written on: [C] Vortex Tracker II options.dfm @ 5be961f6
// lists "1.7734 MHz (ZX Spectrum)" and "1.75 MHz (Pentagon 128K)" among its
// chip frequencies, and its own AY.pas default is 1 750 000 Hz (with
// 1 773 400 commented out beside it). POM2 assumes the Spectrum's
// 1 773 400 Hz (`kSpectrumClockHz`, AyTimeline.h — [B] Leonard's YM format
// page gives the same figure, "1773400 for ZX-SPECTRUM"), and says in the
// window that it is an assumption (ClockSource::Convention).
// [F] Which of the two a given tune was written for is not in the file.
//     Settled by: the tune's Vortex text module (`ChipFreq=` line), or its
//     author. At 1.75 MHz a tune plays 1.3 % (23 cents) flat of 1.7734 —
//     so a tune WRITTEN on a Pentagon plays 23 cents sharp under POM2's
//     assumption, before any rescale to the target chip.
//     The note table is a hint, not proof: [B] PTDOC3.7 (Pt3Player.cpp) says
//     which clock each table was laid out for, and the tables here agree
//     (mean offset from A4 = 440 Hz, computed 2026-12-23): table 2 is in tune
//     at 1 750 000 Hz in its 3.4+ form and at 1 773 400 Hz in its older one,
//     table 0 at 1 625 000 Hz, table 1 at 1 773 400 Hz two semitones down.
// The frame rate is 50 Hz — the Spectrum's interrupt, which is what a PT3
// player is called from. [F] 50 exactly: the Spectrum's real frame rate is
// near 50 Hz but not 50, and POM2 does not model the difference. [B]
// Spectrum 128 Service Manual (Amstrad; transcription, spectrumcomputing.co.uk
// ZXSpectrum128K_TechnicalManual.pdf, "Clock pulses"): crystal 17.73447 MHz,
// Z80 3.54689 MHz. [E] World of Spectrum 128K reference FAQ: 228 T-states x
// 311 lines = 70908 T-states a frame (no method given). Together: 50.021 Hz
// (the FAQ's own "50.01 Hz" does not match its figures) — 0.04 %, under
// a cent. Settled for good by: a counter on a real 128K's /INT.

#ifndef AYKEYS_PT3_PLAYER_H
#define AYKEYS_PT3_PLAYER_H

#include "aykeys/AyTimeline.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aykeys {

// The Spectrum 128's AY clock POM2 assumes for a PT3 (see the header) is
// `kSpectrumClockHz`, in AyTimeline.h beside the other clocks a tune can be
// written for; renderPt3 marks it ClockSource::Convention.
/// The PT3 frame rate (see the header).
inline constexpr uint32_t kPt3FrameRate = 50;

struct Pt3Header {
    int  version      = 6;     // the minor digit of "3.x"
    int  noteTable    = 0;     // header byte $63, as found
    int  tempo        = 3;
    int  positions    = 0;
    int  loopPosition = 0;
    std::string program;       // "ProTracker 3.5", "Vortex Tracker II"
    std::string title, author;
    bool turboSoundMode   = false;   // 3.7+, $62 != $20: six channels in one module
    bool turboSoundFooter = false;   // "02TS" footer: two modules in one file
};

class Pt3Player {
public:
    /// Parse and reset to the first frame. False, with `error` set, when the
    /// bytes are not a PT3 module this player can read. The bytes are copied.
    /// `chip` 1 reads the SECOND AY's part of a TurboSound file: the second
    /// module after a "02TS" footer, or the mirrored patterns of a six-channel
    /// one. Each chip has a player of its own.
    bool load(const uint8_t* data, std::size_t size, std::string& error, int chip = 0);

    const Pt3Header& header() const { return header_; }

    /// Produce one frame: R0-R13 in `regs`. `r13Written` is true when the
    /// module set an envelope shape this frame — the only frames that may
    /// store R13, since a store restarts the envelope.
    void nextFrame(uint8_t regs[14], bool& r13Written);

    /// The frame just produced started the song's SECOND pass (the position
    /// list ran out and play went back to the loop position).
    bool wrapped() const { return wrapped_; }
    /// The frame index (from 0) at which the loop position first started.
    int  loopFrame() const { return loopFrame_; }
    /// A read fell outside the module: the file is truncated or corrupt.
    bool corrupt() const { return corrupt_; }
    std::size_t corruptOffset() const { return corruptAt_; }

private:
    struct Channel {
        std::size_t addr = 0;           // pattern data pointer
        int  skip = 1, skipCounter = 1; // $B1 note skip, its countdown
        std::size_t samplePtr = 0; int sampleLoop = 0, sampleLen = 0, samplePos = 0;
        bool sampleValid = false;
        std::size_t ornPtr = 0;    int ornLoop = 0, ornLen = 0, ornPos = 0;
        bool ornValid = false;
        int  volume = 15, note = 0, slideToNote = 0;
        bool enabled = false, envEnabled = false;
        int  tone = 0, amplitude = 0;
        int  toneAcc = 0, toneSliding = 0, toneSlideStep = 0;
        int  toneSlideDelay = 0, toneSlideCount = 0, toneDelta = 0;
        bool simpleGliss = false;
        int  ampSliding = 0, noiseSliding = 0, envSliding = 0;
        int  onOff = 0, onOffDelay = 0, offOnDelay = 0;
    };

    uint8_t  rd(std::size_t off);
    int      rdLe16s(std::size_t off);
    void     loadSample(Channel& c, int n);
    void     loadOrnament(Channel& c, int n);
    void     loadPosition(int pos);
    void     interpret(Channel& c);
    void     computeChannel(Channel& c, int& mixer);
    uint16_t period(int note) const;

    std::vector<uint8_t> data_;
    Pt3Header header_;
    Channel   ch_[3];
    int  delay_ = 3, delayCounter_ = 1;
    int  curPos_ = 0;
    int  mirror_ = -1;    // six-channel second chip: pattern*3 becomes mirror_ - it
    int  noiseBase_ = 0, addToNoise_ = 0, addToEnv_ = 0;
    int  envBase_ = 0, curEnvSlide_ = 0, envSlideAdd_ = 0;
    int  envDelay_ = 0, curEnvDelay_ = 0;
    int  envShape_ = 0;
    bool envShapePending_ = false;
    int  frame_ = 0, loopFrame_ = 0;
    std::vector<int> posStartFrame_;
    bool wrapped_ = false;
    bool corrupt_ = false;
    std::size_t corruptAt_ = 0;
};

/// True when `data` carries a PT3 header's text after an overwritten
/// signature (see load()). The loader's detection uses it too.
bool pt3HeaderTextAt(const uint8_t* data, std::size_t size);

/// Render a module's first pass (to the point it would loop) as a timeline
/// at 50 ticks a second, clocked for the Spectrum: one chip, or two for a
/// TurboSound file. The FIRST chip's module decides the length and the loop;
/// a second module of another length runs on under it, repeating by itself.
/// A second part that cannot be read leaves the first one playing alone, and
/// `notes` says so. A module that
/// has not looped after `maxFrames` frames is cut there and says so in
/// `notes`. False, with `error`, when the module cannot be played.
/// The loop is an approximation: pass 2 replays pass 1's frames from the
/// loop position, so a tempo set after the loop point (effect 9), or a
/// channel B/C line still counting down when the position wraps, plays as
/// pass 1 had it rather than as a player carrying its state would.
bool renderPt3(const uint8_t* data, std::size_t size, AyTimeline& out,
               std::string& error, uint32_t maxFrames = 50u * 60u * 30u);

}  // namespace aykeys

#endif  // AYKEYS_PT3_PLAYER_H

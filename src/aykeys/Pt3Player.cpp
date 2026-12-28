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

// Pt3Player — see the header for whose rules these are and what is covered.
// Citations below name the two witnesses by a short tag:
//   zxtune  = vitamin-caig/zxtune @ 736bf600 (LGPL-3.0)
//   pt3_lib = deater/dos33fsprogs music/pt3_lib @ aa67034e (0BSD / GPL-2.0-only)
//
// EVERY byte of the module is read through `rd`, which answers 0 past the
// end and marks the module corrupt: a PT3 is a web of 16-bit offsets, and
// the files come from the internet.

#include "aykeys/Pt3Player.h"

#include "aykeys/Pt3Tables.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace aykeys {

namespace {

// [C] Vortex Tracker 5be961f, trfuncs.pas TSpeccyModule and VTM2PT3 write
// the table at $63, pattern pointer at $67 and first position at $C9.
// [B] "Pro Tracker v3.7x module format" (PTDOC3.7-en.txt in
// github.com/Volutar/pt3player @ aaa5c321; its author is not named) gives
// the same offsets — +13 subversion, +98 mode (#20, or the pattern count of
// a TurboSound module), +99 table, +100 tempo, +102 loop, +103 pattern
// table, +105 samples, +169 ornaments, +201 positions ended by #FF — and
// says the length byte at +101 is "not used in player".
// [D] zxtune protracker3_compiled.cpp `RawHeader` (static
// size check 202 bytes incl. one position) and pt3_lib_core.s's PT3_*
// equates agree on every offset.
constexpr std::size_t kOffVersion   = 0x0D;   // "ProTracker 3." then the digit
constexpr std::size_t kOffTitle     = 0x1E;   // 32 bytes
constexpr std::size_t kOffBy        = 0x3E;   // " by " (4 bytes)
constexpr std::size_t kOffAuthor    = 0x42;   // 32 bytes
constexpr std::size_t kOffMode      = 0x62;   // $20 = one AY (zxtune SINGLE_AY_MODE)
constexpr std::size_t kOffNoteTable = 0x63;
constexpr std::size_t kOffTempo     = 0x64;
constexpr std::size_t kOffLoop      = 0x66;
constexpr std::size_t kOffPatterns  = 0x67;   // LE16
constexpr std::size_t kOffSamples   = 0x69;   // 32 x LE16
constexpr std::size_t kOffOrnaments = 0xA9;   // 16 x LE16
constexpr std::size_t kOffPositions = 0xC9;   // pattern*3 each, $FF ends
constexpr std::size_t kHeaderMin    = kOffPositions + 1;

/// A pattern line may not take more command bytes than this before its note
/// or rest. No real module comes near it; a corrupt one would otherwise
/// interpret zeros until the end of time.
constexpr int kMaxCommandBytes = 256;

int s8(int v) { return static_cast<int8_t>(static_cast<uint8_t>(static_cast<unsigned>(v) & 0xFFu)); }
int s16(int v) { return static_cast<int16_t>(static_cast<uint16_t>(static_cast<unsigned>(v) & 0xFFFFu)); }
/// `v` modulo 2^bits as a non-negative int — the register width, for sums
/// that may run negative.
int lowBits(int v, unsigned mask) { return static_cast<int>(static_cast<unsigned>(v) & mask); }

std::string trimmed(const uint8_t* p, std::size_t n)
{
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        const char c = static_cast<char>(p[i]);
        s.push_back((p[i] >= 0x20 && p[i] < 0x7F) ? c : ' ');
    }
    const auto b = s.find_first_not_of(' ');
    if (b == std::string::npos) return {};
    return s.substr(b, s.find_last_not_of(' ') - b + 1);
}

bool startsWith(const uint8_t* d, std::size_t n, const char* sig)
{
    const std::size_t len = std::strlen(sig);
    return n >= len && std::memcmp(d, sig, len) == 0;
}

}  // namespace

bool pt3HeaderTextAt(const uint8_t* d, std::size_t n)
{
    // Some players' copies overwrite the first 13 bytes (the signature) and
    // keep the rest of the header; the " compilation of " that follows the
    // version digit is then the module's only text mark (seen 2026-11-29 in
    // dos33fsprogs music/pt3_player/music/SD.PT3). The structure checks in
    // load() still apply in full.
    static const char kText[] = " compilation of ";
    return n > kOffTitle && std::memcmp(d + 0x0E, kText, sizeof kText - 1) == 0;
}

uint8_t Pt3Player::rd(std::size_t off)
{
    if (off < data_.size()) return data_[off];
    if (!corrupt_) { corrupt_ = true; corruptAt_ = off; }
    return 0;
}

int Pt3Player::rdLe16s(std::size_t off)
{
    return s16(rd(off) | (rd(off + 1) << 8));
}

uint16_t Pt3Player::period(int note) const
{
    return pt3::notePeriod(header_.noteTable, header_.version, note);
}

bool Pt3Player::load(const uint8_t* data, std::size_t size, std::string& error, int chip)
{
    *this = Pt3Player{};
    if (!data || size < kHeaderMin) { error = "too short for a PT3 header"; return false; }
    const bool signed_ = startsWith(data, size, "ProTracker 3.") || startsWith(data, size, "Vortex Tracker II");
    if (!signed_ && !pt3HeaderTextAt(data, size)) {
        error = "no \"ProTracker 3.\" / \"Vortex Tracker II\" signature";
        return false;
    }

    // TurboSound, two-module form: [first][second][16-byte footer ending
    // "02TS"], the footer giving both sizes. [C] Vortex Tracker 5be961f,
    // main.pas TSData and its BlockWrite calls. [D] zxtune
    // formats/chiptune/aym/turbosound.cpp `Footer`. This player takes the
    // module of its chip, and nothing past it is read as that module.
    std::size_t useSize = size, start = 0;
    bool tsFooter = false;
    if (size > 16 && std::memcmp(data + size - 4, "02TS", 4) == 0) {
        const std::size_t f = size - 16;
        const std::size_t size1 = data[f + 4] | (data[f + 5] << 8);
        const std::size_t size2 = data[f + 10] | (data[f + 11] << 8);
        if (size1 + size2 == f && size1 >= kHeaderMin) { useSize = size1; tsFooter = true; }
        if (tsFooter && chip == 1) {
            if (size2 < kHeaderMin) { error = "too short for a PT3 header"; return false; }
            start = size1;
            useSize = size2;
            if (!startsWith(data + start, useSize, "ProTracker 3.") &&
                !startsWith(data + start, useSize, "Vortex Tracker II") && !pt3HeaderTextAt(data + start, useSize)) {
                error = "no signature";
                return false;
            }
        }
    }
    data += start;
    data_.assign(data, data + useSize);
    header_.turboSoundFooter = tsFooter;

    // [D] zxtune RawHeader::GetVersion and pt3_lib_init.s ("ldx #6") agree:
    // a non-digit there (a Vortex Tracker II header) plays as 3.6.
    const uint8_t v = data_[kOffVersion];
    header_.version = std::isdigit(v) ? v - '0' : 6;
    header_.program = !signed_ ? "PT3 (signature overwritten)"
                    : startsWith(data, size, "Vortex") ? "Vortex Tracker II"
                                                       : "ProTracker 3." + std::string(1, static_cast<char>(v));
    // " by " present: title and author are separate fields; otherwise the
    // whole 68 bytes are a title (zxtune RawId::HasAuthor).
    const std::string by = trimmed(&data_[kOffBy], 4);
    if (by == "by" || by == "BY" || by == "By") {
        header_.title  = trimmed(&data_[kOffTitle], 32);
        header_.author = trimmed(&data_[kOffAuthor], 32);
    } else {
        header_.title = trimmed(&data_[kOffTitle], 68);
    }
    // The six-channel form exists from 3.7 on; an older module's byte there
    // means nothing (A2 File Cmd's demo, a 3.6, has 0). [D] French Touch's
    // 6502 player, pts.a "v0.12" (GROUiK, 2020, GPL-3.0) INIT: `CMP #7 / BCC
    // NOTS`, then `CMP #$20 / BEQ NOTS`. zxtune does not test the version.
    header_.turboSoundMode = header_.version >= 7 && data_[kOffMode] != 0x20;
    header_.noteTable = data_[kOffNoteTable];
    header_.tempo     = data_[kOffTempo];
    if (header_.tempo < 1) { error = "tempo 0"; return false; }   // zxtune CheckTempo

    // Positions: up to the $FF that ends the list — not the header's length
    // byte at $65, which zxtune (ParsePositions), pt3_lib (pt3_set_pattern)
    // and Volutar's C port of Bulba's player (MIT, github.com/Volutar/
    // pt3player @ aaa5c321, func_setup_music) all ignore. Each entry is a
    // pattern number times three (zxtune requires it).
    int n = 0;
    while (n < 255) {
        const uint8_t p = rd(kOffPositions + static_cast<std::size_t>(n));
        if (p == 0xFF) break;
        if (p % 3 != 0) { error = "position list entry not a multiple of 3"; return false; }
        ++n;
    }
    if (corrupt_) { error = "truncated in the position list"; return false; }
    if (n == 0) { error = "no positions"; return false; }
    header_.positions = n;
    header_.loopPosition = data_[kOffLoop] < n ? data_[kOffLoop] : 0;

    // Six channels: the second chip plays, at each position, the pattern
    // counted from the other end, mode - 1 - pattern. [D] zxtune @ 736bf600
    // vortex.cpp TurboSoundDataIterator::Advance; [D] pts.a PLNLP / TSSub,
    // the same on the times-three numbers the list holds.
    if (chip == 1 && !tsFooter) {
        if (!header_.turboSoundMode) { error = "one chip only"; return false; }
        mirror_ = 3 * (data_[kOffMode] - 1);
        for (int i = 0; i < n; ++i)
            if (data_[kOffPositions + static_cast<std::size_t>(i)] > mirror_) {
                error = "a pattern has no counterpart";
                return false;
            }
    }

    // Initial state. [D] pt3_lib_init.s: every channel at volume 15,
    // ornament 0, sample 1; zxtune DEFAULT_SAMPLE / DEFAULT_ORNAMENT agree.
    delay_ = header_.tempo;
    delayCounter_ = 1;
    for (Channel& c : ch_) {
        c = Channel{};
        loadOrnament(c, 0);
        loadSample(c, 1);
    }
    posStartFrame_.assign(static_cast<std::size_t>(n), -1);
    curPos_ = 0;
    loadPosition(0);
    if (corrupt_) { error = "truncated in the pattern table"; return false; }
    return true;
}

void Pt3Player::loadSample(Channel& c, int n)
{
    n &= 31;
    const std::size_t off = static_cast<uint16_t>(rdLe16s(kOffSamples + 2u * static_cast<std::size_t>(n)));
    // An offset of 0 names no sample: play silence (zxtune "Stub sample")
    // instead of reading the header as one.
    c.sampleValid = off != 0;
    if (!c.sampleValid) { c.sampleLoop = 0; c.sampleLen = 1; c.samplePtr = 0; return; }
    c.sampleLoop = rd(off);
    c.sampleLen  = rd(off + 1);
    c.samplePtr  = off + 2;
}

void Pt3Player::loadOrnament(Channel& c, int n)
{
    n &= 15;
    const std::size_t off = static_cast<uint16_t>(rdLe16s(kOffOrnaments + 2u * static_cast<std::size_t>(n)));
    c.ornValid = off != 0;
    c.ornPos = 0;
    if (!c.ornValid) { c.ornLoop = 0; c.ornLen = 1; c.ornPtr = 0; return; }
    c.ornLoop = rd(off);
    c.ornLen  = rd(off + 1);
    c.ornPtr  = off + 2;
}

void Pt3Player::loadPosition(int pos)
{
    const std::size_t patternsOff = static_cast<uint16_t>(rdLe16s(kOffPatterns));
    std::size_t pat3 = rd(kOffPositions + static_cast<std::size_t>(pos));
    if (mirror_ >= 0) pat3 = static_cast<std::size_t>(mirror_) - pat3;
    // Three LE16 channel pointers per pattern: pattern*6 = (pattern*3)*2.
    const std::size_t at = patternsOff + pat3 * 2;
    for (int i = 0; i < 3; ++i)
        ch_[i].addr = static_cast<uint16_t>(rdLe16s(at + 2u * static_cast<std::size_t>(i)));
    // [D] zxtune GetNewLineState: line 0 of every pattern clears the noise
    // base; pt3_lib_core.s pt3_set_pattern does the same.
    noiseBase_ = 0;
    if (posStartFrame_[static_cast<std::size_t>(pos)] < 0)
        posStartFrame_[static_cast<std::size_t>(pos)] = frame_;
}

// One channel's line: commands up to and including a note, a rest ($C0) or
// an empty cell ($D0), then the parameters of the effects named on the way,
// LAST-named first ([D] zxtune ParseChannel walks `commands.rbegin()`; Bulba's
// flag counter does the same).
void Pt3Player::interpret(Channel& c)
{
    const int prevNote = c.note;
    const int prevSliding = c.toneSliding;
    int effects[kMaxCommandBytes];
    int nEffects = 0;

    auto resetNote = [&] {   // pt3_lib_core.s reset_note
        c.samplePos = 0; c.ampSliding = 0; c.noiseSliding = 0; c.envSliding = 0;
        c.ornPos = 0; c.toneSlideCount = 0; c.toneSliding = 0; c.toneAcc = 0;
        c.onOff = 0;
    };
    auto setEnvelope = [&](int shape) {
        envShape_ = shape;
        envShapePending_ = true;
        // [C] Vortex Tracker 5be961f trfuncs.pas lines 2027 and 2060:
        // both envelope commands shift the first parameter left eight.
        envBase_ = (rd(c.addr) << 8);
        envBase_ |= rd(c.addr + 1);
        c.addr += 2;
        c.envEnabled = true;
        curEnvSlide_ = 0;
        curEnvDelay_ = 0;
        c.ornPos = 0;
    };

    for (int guard = 0;; ++guard) {
        if (guard >= kMaxCommandBytes || corrupt_) { corrupt_ = true; break; }
        const int b = rd(c.addr++);
        if (b >= 0xF0) {                       // ornament + sample, envelope off
            c.envEnabled = false;
            loadOrnament(c, b - 0xF0);
            loadSample(c, rd(c.addr++) / 2);
        } else if (b >= 0xD1) {                // sample
            loadSample(c, b - 0xD0);
        } else if (b == 0xD0) {                // empty cell: end of line
            break;
        } else if (b >= 0xC1) {                // volume
            c.volume = b - 0xC0;
        } else if (b == 0xC0) {                // rest
            c.enabled = false;
            resetNote();
            break;
        } else if (b >= 0xB2) {                // envelope shape + period
            setEnvelope(b - 0xB1);
        } else if (b == 0xB1) {                // note skip
            c.skip = rd(c.addr++);
        } else if (b == 0xB0) {                // envelope off
            c.envEnabled = false;
            c.ornPos = 0;
        } else if (b >= 0x50) {                // note
            c.note = b - 0x50;
            resetNote();
            c.enabled = true;
            break;
        } else if (b >= 0x40) {                // ornament
            loadOrnament(c, b - 0x40);
        } else if (b >= 0x20) {                // noise base
            noiseBase_ = b - 0x20;
        } else if (b >= 0x10) {                // envelope (or off) + sample
            if (b == 0x10) c.envEnabled = false;
            else           setEnvelope(b - 0x10);
            loadSample(c, rd(c.addr++) / 2);
            c.ornPos = 0;
        } else {                               // $01-$0F: an effect, params later
            effects[nEffects++] = b;
        }
    }

    for (int i = nEffects - 1; i >= 0 && !corrupt_; --i) {
        switch (effects[i]) {
        case 1: {                              // glissando
            c.simpleGliss = true;
            c.onOff = 0;
            c.toneSlideDelay = c.toneSlideCount = rd(c.addr++);
            c.toneSlideStep = rdLe16s(c.addr); c.addr += 2;
            // [D] zxtune vortex.cpp GLISS: from 3.7 a delay of 0 still slides.
            // [B] PTDOC3.7 words it as "accumulated during whole note"; POM2,
            // like zxtune, applies ONE shift and holds it for the note, which
            // fits the document's stated purpose, "tone shift to fit envelope
            // frequency".
            if (c.toneSlideCount == 0 && header_.version >= 7) ++c.toneSlideCount;
            break;
        }
        case 2: {                              // portamento to the new note
            c.simpleGliss = false;
            c.onOff = 0;
            c.toneSlideDelay = c.toneSlideCount = rd(c.addr++);
            c.addr += 2;                       // a 16-bit limit no player reads
            const int step = rdLe16s(c.addr); c.addr += 2;
            c.toneSlideStep = step < 0 ? -step : step;
            c.toneDelta = s16(period(c.note) - period(prevNote));
            c.slideToNote = c.note;
            c.note = prevNote;
            // [D] zxtune GLISS_NOTE and pt3_lib's version_smc: from 3.6 the
            // slide starts from where the previous one stood.
            if (header_.version >= 6) c.toneSliding = prevSliding;
            if (c.toneDelta - c.toneSliding < 0) c.toneSlideStep = -c.toneSlideStep;
            break;
        }
        case 3: c.samplePos = rd(c.addr++); break;     // sample offset
        case 4: c.ornPos    = rd(c.addr++); break;     // ornament offset
        case 5:                                        // vibrato (on/off)
            c.onOffDelay = rd(c.addr++);
            c.offOnDelay = rd(c.addr++);
            c.onOff = c.onOffDelay;
            c.toneSlideCount = 0;
            c.toneSliding = 0;
            break;
        case 8:                                        // envelope slide
            envDelay_ = curEnvDelay_ = rd(c.addr++);
            envSlideAdd_ = rdLe16s(c.addr); c.addr += 2;
            break;
        case 9: {                                      // tempo
            const int t = rd(c.addr++);
            delay_ = t > 0 ? t : 1;
            break;
        }
        default: break;                                // no parameters
        }
    }
    // A skip of 0 waits 256 lines: the counter is a byte decremented before
    // its test ([D] Volutar's port, pt3player.c:199 @ aaa5c321 — an int8_t,
    // 256 decrements to come back to 0; [D] zxtune
    // protracker3_compiled.cpp:692 @ 736bf600 stores skip-1 in a uint8_t,
    // the same 256).
    c.skipCounter = c.skip > 0 ? c.skip : 256;
}

// The per-frame half: sample line, ornament, slides, amplitude, mixer bits.
// [D] pt3_lib_core.s calculate_note (with its C comments) and zxtune
// vortex.cpp SynthesizeChannel.
void Pt3Player::computeChannel(Channel& c, int& mixer)
{
    if (c.enabled) {
        const std::size_t line = c.samplePtr + 4u * static_cast<std::size_t>(c.samplePos);
        const int b0 = c.sampleValid ? rd(line) : 0;
        const int b1 = c.sampleValid ? rd(line + 1) : 0;
        const int toneOffset = c.sampleValid ? rdLe16s(line + 2) : 0;

        c.tone = s16(toneOffset + c.toneAcc);
        if (b1 & 0x40) c.toneAcc = c.tone;               // keep the tone offset
        const int orn = c.ornValid
            ? static_cast<int8_t>(rd(c.ornPtr + static_cast<std::size_t>(c.ornPos))) : 0;
        const int j = std::clamp(c.note + orn, 0, 95);
        c.tone = lowBits(c.tone + c.toneSliding + period(j), 0x0FFFu);

        if (c.toneSlideCount > 0 && --c.toneSlideCount == 0) {
            c.toneSliding = s16(c.toneSliding + c.toneSlideStep);
            c.toneSlideCount = c.toneSlideDelay;
            if (!c.simpleGliss &&
                ((c.toneSlideStep < 0 && c.toneSliding <= c.toneDelta) ||
                 (c.toneSlideStep >= 0 && c.toneSliding >= c.toneDelta))) {
                c.note = c.slideToNote;                  // portamento arrived
                c.toneSlideCount = 0;
                c.toneSliding = 0;
            }
        }

        if (b0 & 0x80) {                                 // amplitude slide
            if (b0 & 0x40) { if (c.ampSliding < 15)  ++c.ampSliding; }
            else           { if (c.ampSliding > -15) --c.ampSliding; }
        }
        const int amp = std::clamp((b1 & 0x0F) + c.ampSliding, 0, 15);
        c.amplitude = pt3::volume(header_.version, c.volume, amp);
        if (!(b0 & 0x01) && c.envEnabled) c.amplitude |= 0x10;

        if (b1 & 0x80) {
            // Noise masked: b0 bits 1-5 are a SIGNED envelope offset.
            // Bulba's player keeps the offset, the slide and their frame sum
            // in SIGNED BYTES ([C] Vortex Tracker II trfuncs.pas @ 5be961f6:
            // `Current_Envelope_Sliding: shortint`, `AddToEnv: shortint`,
            // read as a witness only — that repository has no licence), so
            // they wrap at 8 bits; zxtune uses wider ints, pt3_lib adds the
            // sum UNSIGNED. The wrap matters only past +-127.
            const int off = (b0 & 0x20) ? (((b0 >> 1) & 0x0F) - 16) : ((b0 >> 1) & 0x0F);
            const int e = s8(off + c.envSliding);
            if (b1 & 0x20) c.envSliding = e;
            addToEnv_ = s8(addToEnv_ + e);
        } else {
            // Noise on: the same bits are a noise offset. Bulba adds b0>>1
            // whole; only its low 5 bits reach R6, so that equals zxtune's
            // sign-extended form modulo 32.
            addToNoise_ = (b0 >> 1) + c.noiseSliding;
            if (b1 & 0x20) c.noiseSliding = addToNoise_;
        }
        mixer |= (b1 >> 1) & 0x48;                       // tone mask b4, noise mask b7

        if (++c.samplePos >= c.sampleLen) c.samplePos = c.sampleLoop;
        if (++c.ornPos >= c.ornLen) c.ornPos = c.ornLoop;
    } else {
        c.amplitude = 0;
    }
    mixer >>= 1;   // after three channels: A at bits 0/3, B at 1/4, C at 2/5

    if (c.onOff > 0 && --c.onOff == 0) {                 // vibrato on/off
        c.enabled = !c.enabled;
        c.onOff = c.enabled ? c.onOffDelay : c.offOnDelay;
    }
}

void Pt3Player::nextFrame(uint8_t r[14], bool& r13Written)
{
    wrapped_ = false;
    if (--delayCounter_ <= 0) {
        for (int i = 0; i < 3; ++i) {
            Channel& c = ch_[i];
            if (--c.skipCounter > 0) continue;
            // A pattern ends when CHANNEL A meets $00 (zxtune HasLine).
            if (i == 0 && rd(c.addr) == 0x00) {
                if (++curPos_ >= header_.positions) {
                    curPos_ = header_.loopPosition;
                    wrapped_ = true;
                }
                loadPosition(curPos_);
            }
            interpret(c);
        }
        delayCounter_ = delay_;
    }

    int mixer = 0;
    addToEnv_ = 0;
    for (Channel& c : ch_) computeChannel(c, mixer);

    for (int i = 0; i < 3; ++i) {
        r[i * 2]     = static_cast<uint8_t>(ch_[i].tone & 0xFF);
        r[i * 2 + 1] = static_cast<uint8_t>((ch_[i].tone >> 8) & 0x0F);
        r[8 + i]     = static_cast<uint8_t>(ch_[i].amplitude & 0x1F);
    }
    r[6] = static_cast<uint8_t>(lowBits(noiseBase_ + addToNoise_, 0x1Fu));
    r[7] = static_cast<uint8_t>(mixer & 0x3F);
    const int env = lowBits(envBase_ + addToEnv_ + curEnvSlide_, 0xFFFFu);
    r[11] = static_cast<uint8_t>(env & 0xFF);
    r[12] = static_cast<uint8_t>(env >> 8);
    r13Written = envShapePending_;
    r[13] = static_cast<uint8_t>(envShape_ & 0x0F);
    envShapePending_ = false;

    if (curEnvDelay_ > 0 && --curEnvDelay_ == 0) {       // envelope slide
        curEnvDelay_ = envDelay_;
        curEnvSlide_ = s16(curEnvSlide_ + envSlideAdd_);
    }
    if (posStartFrame_[static_cast<std::size_t>(header_.loopPosition)] >= 0)
        loopFrame_ = posStartFrame_[static_cast<std::size_t>(header_.loopPosition)];
    ++frame_;
}

namespace {

/// The first pass of `first`, with `second` under it when there is one.
/// False, with the player at fault in `bad`, on a read past a module's end.
bool renderPass(Pt3Player& first, Pt3Player* second, AyTimeline& out, uint32_t maxFrames,
                const Pt3Player*& bad)
{
    uint8_t prev[2][14] = {};
    uint8_t regs[2][14];
    uint32_t f = 0;
    out.events.clear();
    for (; f < maxFrames; ++f) {
        bool r13[2] = {};
        first.nextFrame(regs[0], r13[0]);
        if (first.corrupt()) { bad = &first; return false; }
        if (first.wrapped()) break;                  // this frame starts pass 2
        const bool full = f == 0 || static_cast<int>(f) == first.loopFrame();
        appendFrame(out, f, 0, regs[0], r13[0], prev[0], full);
        if (!second) continue;
        second->nextFrame(regs[1], r13[1]);
        if (second->corrupt()) { bad = second; return false; }
        appendFrame(out, f, 1, regs[1], r13[1], prev[1], full);
    }
    out.lengthTicks = f;
    return true;
}

}  // namespace

bool renderPt3(const uint8_t* data, std::size_t size, AyTimeline& out,
               std::string& error, uint32_t maxFrames)
{
    Pt3Player p, q;
    if (!p.load(data, size, error)) return false;
    const Pt3Header h = p.header();

    out = AyTimeline{};
    out.format   = h.program;
    out.title    = h.title;
    out.author   = h.author;
    out.clockHz  = kSpectrumClockHz;
    out.clockSource = ClockSource::Convention;
    out.clockName   = knownClockName(kSpectrumClockHz);
    out.clockOrigin = "no clock in a PT3: a ZX Spectrum 128 assumed "
                      "(written on a Pentagon, 1.75 MHz, it would sound 23 cents sharp)";
    out.tickRate = kPt3FrameRate;
    if (h.noteTable > 4)
        out.notes.push_back("note table " + std::to_string(h.noteTable) +
                            " is not one PT3 or Vortex Tracker defines: played with table 0");

    std::string why;
    const bool turbo = h.turboSoundMode || h.turboSoundFooter;
    bool two = turbo && q.load(data, size, why, 1);
    const Pt3Player* bad = nullptr;
    if (!renderPass(p, two ? &q : nullptr, out, maxFrames, bad)) {
        if (bad == &q) {                             // the first chip plays alone
            why = "it reads past its end";
            two = false;
            p.load(data, size, error);
            renderPass(p, nullptr, out, maxFrames, bad);
        }
        if (p.corrupt()) {
            error = "truncated or corrupt: read past the end at offset " +
                    std::to_string(p.corruptOffset());
            return false;
        }
    }
    out.chips = two ? 2 : 1;
    if (two)
        out.notes.push_back("TurboSound: six voices on two AY chips");
    else if (turbo)
        out.notes.push_back("TurboSound module: the second AY is not played (" + why + ")");

    const uint32_t f = out.lengthTicks;
    if (f == maxFrames)
        out.notes.push_back("no loop found in the first " + std::to_string(maxFrames / kPt3FrameRate) +
                            " s: cut there");
    out.hasLoop   = f < maxFrames && f > 0;
    out.loopTick  = out.hasLoop ? static_cast<uint32_t>(p.loopFrame()) : 0;
    out.loopEvent = firstEventAtOrAfter(out, out.loopTick);
    return true;
}

}  // namespace aykeys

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

// AyRegisterStream — see the header for the two formats and their sources.
// "spec" below = [B] vgmspec171.txt, "ST-Sound" = [B] StSound @ a27c2933.
//
// Every offset in these files is checked against the size before it is
// read: `Bytes` answers false on any access past the end, and both readers
// stop there.

#include "aykeys/AyRegisterStream.h"
#include "Utf8Path.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace aykeys {

namespace {

/// Bounds-checked little/big-endian reads over [data, data+size).
struct Bytes {
    const uint8_t* d;
    std::size_t    n;
    bool has(std::size_t off, std::size_t len) const { return off <= n && len <= n - off; }
    uint8_t  u8(std::size_t o) const { return d[o]; }
    uint16_t le16(std::size_t o) const { return static_cast<uint16_t>(d[o] | d[o + 1] << 8); }
    uint32_t le32(std::size_t o) const
    {
        return static_cast<uint32_t>(d[o]) | static_cast<uint32_t>(d[o + 1]) << 8 |
               static_cast<uint32_t>(d[o + 2]) << 16 | static_cast<uint32_t>(d[o + 3]) << 24;
    }
    uint16_t be16(std::size_t o) const { return static_cast<uint16_t>(d[o] << 8 | d[o + 1]); }
    uint32_t be32(std::size_t o) const
    {
        return static_cast<uint32_t>(d[o]) << 24 | static_cast<uint32_t>(d[o + 1]) << 16 |
               static_cast<uint32_t>(d[o + 2]) << 8 | static_cast<uint32_t>(d[o + 3]);
    }
};

// The bits each AY register holds. [B] GI AY-3-8910 data sheet register
// table (1982 GI Microelectronics Data Catalog p. 5-20, text layer); YM5/YM6 keep their
// effect flags in the bits the chip ignores, so a register is masked before
// it is played. R7 is kept whole here (its bits 6-7 are the chip's I/O port
// direction, silent), where AyMusicExport.cpp's YM writer clears them as
// Leonard's YM6 frame table asks.
constexpr uint8_t kRegMask[14] = { 0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F, 0x1F, 0xFF,
                                   0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F };

// ── VGM ─────────────────────────────────────────────────────────────────

/// Length in bytes of the VGM command at `cmd`, or 0 for one the spec does
/// not define. [B] spec, "commands" and "reserved ranges". The data-block
/// command $67 is sized by the caller (its length is in the stream).
std::size_t vgmCommandLength(uint8_t cmd, uint32_t version)
{
    if (cmd == 0x00) return 1;                          // no-op
    if (cmd >= 0x30 && cmd <= 0x3F) return 2;           // dd (incl. $30/$31/$3F)
    if (cmd >= 0x40 && cmd <= 0x4E) return version >= 0x160 ? 3 : 2;   // "was one operand til v1.60"
    if (cmd == 0x4F || cmd == 0x50) return 2;
    if (cmd >= 0x51 && cmd <= 0x5F) return 3;
    if (cmd == 0x61) return 3;
    if (cmd == 0x62 || cmd == 0x63 || cmd == 0x66) return 1;
    if (cmd == 0x68) return 12;                         // 68 66 cc oo oo oo dd dd dd ss ss ss
    if (cmd >= 0x70 && cmd <= 0x8F) return 1;
    switch (cmd) {                                      // DAC stream control
    case 0x90: case 0x91: case 0x95: return 5;
    case 0x92: return 6;
    case 0x93: return 11;
    case 0x94: return 2;
    default: break;
    }
    if (cmd >= 0xA0 && cmd <= 0xBF) return 3;
    if (cmd >= 0xC0 && cmd <= 0xDF) return 4;
    if (cmd >= 0xE0) return 5;
    return 0;
}

// Bound the displayed field in characters so a UTF-8 sequence stays intact.
constexpr std::size_t kMaxMetadataChars = 128;

void appendMetadataChar(std::string& out, char32_t cp)
{
    pom2::utf8detail::appendUtf8(out, cp < 0x20 || (cp >= 0x7F && cp < 0xA0) ? '?' : cp);
}

bool gd3String(const Bytes& b, std::size_t& off, std::size_t end, std::string& out)
{
    out.clear();
    for (std::size_t count = 0; end - off >= 2; ++count) {
        char32_t cp = b.le16(off);
        off += 2;
        if (cp == 0) return true;
        if (cp >= 0xD800 && cp <= 0xDFFF) {
            const uint16_t low = end - off >= 2 ? b.le16(off) : 0;
            if (cp <= 0xDBFF && low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                off += 2;
            } else cp = 0xFFFD;
        }
        if (count < kMaxMetadataChars) appendMetadataChar(out, cp);
    }
    return false;
}

}  // namespace

bool readVgm(const uint8_t* data, std::size_t size, AyTimeline& out, std::string& error)
{
    const Bytes b{data, size};
    if (!data || size < 0x40 || std::memcmp(data, "Vgm ", 4) != 0) {
        error = "not a VGM (no \"Vgm \" header)";
        return false;
    }
    // [B] spec $04: "Eof offset", relative to $04.
    const uint64_t eof = static_cast<uint64_t>(b.le32(0x04)) + 4;
    if (eof > size) {
        error = "truncated VGM: header says " + std::to_string(eof) + " bytes, file has " +
                std::to_string(size);
        return false;
    }
    const std::size_t end = static_cast<std::size_t>(eof);
    const uint32_t version = b.le32(0x08);
    // [B] spec $34 (1.50+): relative data offset; before 1.50 the data start at $40.
    std::size_t dataStart = 0x40;
    if (version >= 0x150 && b.le32(0x34) != 0) {
        const uint64_t ds = 0x34ull + b.le32(0x34);
        if (ds < 0x40 || ds >= end) { error = "corrupt VGM: data offset out of the file"; return false; }
        dataStart = static_cast<std::size_t>(ds);
    }
    // Header fields that lie at or past the data are not header fields: the
    // spec makes a short header read them as 0.
    auto hdr32 = [&](std::size_t off) -> uint32_t { return off + 4 <= dataStart ? b.le32(off) : 0; };
    auto hdr8  = [&](std::size_t off) -> uint8_t  { return off + 1 <= dataStart ? b.u8(off) : 0; };

    // [B] spec $74 (1.51+): AY8910 clock, bit 30 = dual chip.
    const uint32_t rawClock = version >= 0x151 ? hdr32(0x74) : 0;
    const uint32_t clock = rawClock & 0x3FFFFFFFu;
    if (clock == 0) { error = "this VGM has no AY-3-8910 in it"; return false; }
    if (clock > kMaxAyClockHz) {
        error = "corrupt VGM: AY clock " + std::to_string(clock) + " Hz";
        return false;
    }

    out = AyTimeline{};
    out.chips    = (rawClock & 0x40000000u) ? 2 : 1;
    out.clockHz  = clock;
    out.clockSource = ClockSource::Header;
    out.clockOrigin = "VGM header, offset $74";
    out.tickRate = 44100;                                // [B] spec: samples at 44.1 kHz
    char ver[16];
    std::snprintf(ver, sizeof ver, "VGM %x.%02x", (version >> 8) & 0xFF, version & 0xFF);
    out.format = ver;

    // [B] spec $78: chip type; $79 flags, bit 4 = YM2149 pin 26 (/2 divider).
    const uint8_t type  = hdr8(0x78);
    const uint8_t flags = hdr8(0x79);
    switch (type) {
    case 0x00: break;
    case 0x01: out.format += ", AY-3-8912"; break;
    case 0x02: out.format += ", AY-3-8913"; break;
    case 0x03: out.format += ", AY8930"; out.notes.push_back("AY8930: its expanded mode is not played"); break;
    default:   out.format += ", YM2149 family"; break;
    }
    // A YM2149 with its pin 26 low divides its input clock by 2 before
    // anything else, so the periods were written for half the header's value.
    if (type >= 0x10 && (flags & 0x10)) {
        out.clockHz = clock / 2.0;
        out.clockOrigin += ", halved by the YM2149's pin 26 ($79 bit 4)";
    }
    out.clockName = knownClockName(out.clockHz);

    // GD3 tag ($14, relative): track (EN), -, game (EN), -, system (EN), -,
    // author (EN). Best effort: a broken tag costs the title, not the tune.
    std::size_t commandEnd = end;
    const uint32_t gd3Rel = b.le32(0x14);
    if (gd3Rel != 0) {
        const uint64_t g = 0x14ull + gd3Rel;
        if (g >= dataStart && g + 4 <= end && std::memcmp(data + g, "Gd3 ", 4) == 0)
            commandEnd = static_cast<std::size_t>(g);
        if (commandEnd != end && g + 12 <= end) {
            std::size_t off = commandEnd + 12;
            const auto payload = b.le32(commandEnd + 8);
            std::string s[7];
            bool ok = payload <= end - off;
            const auto tagEnd = ok ? off + payload : off;
            if (ok) {
                for (int i = 0; i < 7 && ok; ++i) ok = gd3String(b, off, tagEnd, s[i]);
            }
            if (ok) {
                const auto& track = s[0].empty() ? s[1] : s[0];
                const auto& game = s[2].empty() ? s[3] : s[2];
                out.title = track.empty() ? game : track;
                if (!track.empty()) out.comment = game;
                out.author = s[6];
                if (out.author.empty()) {
                    std::string japanese;
                    if (gd3String(b, off, tagEnd, japanese))
                        out.author = std::move(japanese);
                }
            }
        }
    }

    // [B] spec $1C: loop offset relative to $1C (0 = no loop).
    const uint32_t loopRel = b.le32(0x1C);
    const uint64_t loopOff = loopRel ? 0x1Cull + loopRel : 0;

    uint64_t sample = 0;
    bool loopFound = false;
    bool ended = false;
    // Writes to one register on one sample are one write: the last value is
    // what the chip holds when the sample is rendered (an R13 store restarts
    // the envelope once whatever the count). Without the merge a file of N
    // writes on one tick and a one-sample loop made the audio thread apply
    // all N on every sample (bug hunt 2026-12-09: 100 000 writes, 600 times
    // slower than real time). A tick now holds at most 28 events (56 when
    // the loop offset falls between two writes of one sample).
    std::array<std::size_t, 28> sameTick{};
    uint64_t sameTickAt = UINT64_MAX;
    // Keyed on the STORED tick (clamped to 32 bits): keyed on the raw sample,
    // every write past 2^32 samples had its own key and still landed on one
    // tick (round 3 of the same hunt).
    const auto storedTick = [&] { return std::min<uint64_t>(sample, 0xFFFFFFFFu); };
    const auto forgetSameTick = [&] { sameTick.fill(SIZE_MAX); sameTickAt = storedTick(); };
    std::size_t p = dataStart;
    while (p < commandEnd) {
        if (loopOff && p == loopOff) {
            loopFound = true;
            out.loopTick = static_cast<uint32_t>(std::min<uint64_t>(sample, 0xFFFFFFFFu));
            out.loopEvent = out.events.size();
            forgetSameTick();                    // no event may cross loopEvent
        }
        const uint8_t cmd = b.u8(p);
        if (cmd == 0x66) { ended = true; break; }
        std::size_t len;
        if (cmd == 0x67) {
            // 67 66 tt ss ss ss ss <data>  ([B] spec "data blocks")
            if (commandEnd - p < 7) { error = "truncated VGM data block"; return false; }
            const uint64_t blk = b.le32(p + 3) & 0x7FFFFFFFu;   // bit 31: second chip's block
            if (blk > commandEnd - p - 7) { error = "truncated VGM data block"; return false; }
            len = static_cast<std::size_t>(7 + blk);
        } else {
            len = vgmCommandLength(cmd, version);
            if (len == 0) {
                char msg[64];
                std::snprintf(msg, sizeof msg, "corrupt VGM: unknown command $%02X at offset %zu",
                              static_cast<unsigned>(cmd), p);
                error = msg;
                return false;
            }
            if (len > commandEnd - p) { error = "truncated VGM: a command runs past the end"; return false; }
        }
        if (cmd == 0xA0) {
            const uint8_t aa = b.u8(p + 1);
            const uint8_t chip = (aa & 0x80) ? 1 : 0;
            const uint8_t reg  = aa & 0x7F;
            if (reg <= 13) {
                if (chip == 1) out.chips = 2;
                if (storedTick() != sameTickAt) forgetSameTick();
                std::size_t& at = sameTick[static_cast<std::size_t>(chip) * 14 + reg];
                if (at != SIZE_MAX) {
                    out.events[at].val = b.u8(p + 2);
                } else {
                    at = out.events.size();
                    out.events.push_back({static_cast<uint32_t>(std::min<uint64_t>(sample, 0xFFFFFFFFu)),
                                          chip, reg, b.u8(p + 2)});
                }
            }                                            // R14/R15: I/O ports, silent
        } else if (cmd == 0x61) {
            sample += b.le16(p + 1);
        } else if (cmd == 0x62) {
            sample += 735;
        } else if (cmd == 0x63) {
            sample += 882;
        } else if (cmd >= 0x70 && cmd <= 0x7F) {
            sample += (cmd & 0x0F) + 1u;
        } else if (cmd >= 0x80 && cmd <= 0x8F) {
            sample += cmd & 0x0F;                        // "the wait is n, NOT n+1"
        }
        p += len;
    }
    if (!ended) out.notes.push_back("no end-of-data command: played to the end of the file");
    // The stream's own sum is the length: VGMPlay jumps to the loop at the
    // $66 whatever the header's total says, and replaces a total that
    // disagrees with the samples it counted ([D] vgmplay-legacy
    // VGMPlay/VGMPlay.c:4873-4905 @ 8262c685). Trusting a larger header total
    // gave a looping tune up to 27 h of silence first (bug hunt 2026-12-22).
    const uint32_t counted = static_cast<uint32_t>(std::min<uint64_t>(sample, 0xFFFFFFFFu));
    if (b.le32(0x18) != counted)
        out.notes.push_back("the header's length differs from the stream's: the stream's is used");
    out.lengthTicks = counted;
    if (loopOff && !loopFound) out.notes.push_back("the loop offset is not on a command: no loop");
    out.hasLoop = loopFound;
    if (out.events.empty()) { error = "this VGM writes no AY register"; return false; }
    return true;
}

// ── YM ──────────────────────────────────────────────────────────────────

namespace {

/// The frames of a YM: `count` frames of `regsPerFrame` registers starting
/// at `at`, interleaved (every frame's R0, then every frame's R1...) or not.
struct YmFrames {
    const uint8_t* at;
    uint32_t count;
    int      regsPerFrame;
    bool     interleaved;
    uint8_t reg(uint32_t frame, int r) const
    {
        return interleaved ? at[static_cast<std::size_t>(r) * count + frame]
                           : at[static_cast<std::size_t>(frame) * regsPerFrame + static_cast<std::size_t>(r)];
    }
};

bool readNtString(const Bytes& b, std::size_t& off, std::string& out)
{
    if (!b.has(off, 1)) return false;
    const auto* start = b.d + off;
    const auto* end = static_cast<const uint8_t*>(std::memchr(start, 0, b.n - off));
    if (!end) return false;
    const std::string_view raw(reinterpret_cast<const char*>(start), end - start);
    off += raw.size() + 1;
    out.clear();
    std::size_t pos = 0;
    for (std::size_t n = 0; pos < raw.size() && n < kMaxMetadataChars; ++n) {
        char32_t cp = 0;
        const auto width = pom2::utf8detail::sequenceAt(raw, pos, cp);
        if (!width) cp = pom2::utf8detail::windows1252(static_cast<unsigned char>(raw[pos]));
        appendMetadataChar(out, cp);
        pos += width ? width : 1;
    }
    return true;
}

}  // namespace

bool readYm(const uint8_t* data, std::size_t size, AyTimeline& out, std::string& error)
{
    const Bytes b{data, size};
    if (!data || size < 4) { error = "not a YM file"; return false; }
    const auto id = [&](const char* s) { return std::memcmp(data, s, 4) == 0; };

    out = AyTimeline{};
    out.chips = 1;
    YmFrames fr{nullptr, 0, 14, true};
    uint32_t loopFrame = 0;
    bool madMax = false;
    bool effects = false;

    if (id("YM2!") || id("YM3!") || id("YM3b")) {
        // ST-Sound Ymload.cpp: nbFrame = (fileSize-4)/14, 2 MHz, 50 Hz,
        // interleaved; YM3b's loop frame is the LITTLE-endian last dword.
        madMax = id("YM2!");
        out.format   = madMax ? "YM2 (Mad Max)" : id("YM3b") ? "YM3b" : "YM3";
        out.clockHz  = kAtariStClockHz;
        out.clockSource = ClockSource::Convention;
        out.clockName   = knownClockName(kAtariStClockHz);
        out.clockOrigin = std::string("no clock in a ") + (madMax ? "YM2" : id("YM3b") ? "YM3b" : "YM3") +
                          " file: the Atari ST's is assumed, as ST-Sound does (an Amstrad CPC rip "
                          "would want 1 MHz)";
        out.tickRate = 50;
        std::size_t frameBytes = size - 4;
        if (id("YM3b")) {
            if (size < 8) { error = "truncated YM3b"; return false; }
            frameBytes -= 4;
            loopFrame = b.le32(size - 4);
        }
        // Refused on purpose (2026-12-08), where [B] ST-Sound Ymload.cpp:270,
        // 287, 305 @ a27c2933 count (fileSize-4)/14 frames and play them: the
        // data are INTERLEAVED, and a remainder is either padding (harmless)
        // or a cut — and a cut moves every register plane past R0 to the
        // wrong byte, so what ST-Sound plays then is not the tune. The reader
        // cannot tell the two apart. And no file needs the tolerance: of the
        // 415 YM2!/YM3!/YM3b in nguillaumin/ym-jukebox @ a0acaa0 (the
        // BrainBug ST-Sound archive and Modland, unpacked with lha) every
        // YM2!/YM3! is exactly 4 + 14n bytes and every YM3b 4 + 14n + 4
        // (survey of 2026-12-22). Leonard's format page describes only YM6
        // ("YM3 trought YM5 are now old format ... just write me"), so the
        // reference reader is the only other source.
        if (frameBytes % 14 != 0) { error = "incomplete YM register frame"; return false; }
        fr = {data + 4, static_cast<uint32_t>(frameBytes / 14), 14, true};
    } else if (id("YM5!") || id("YM6!")) {
        if (!b.has(4, 30) || std::memcmp(data + 4, "LeOnArD!", 8) != 0) {
            error = "not a valid YM5/YM6 (no \"LeOnArD!\")";
            return false;
        }
        out.format = id("YM5!") ? "YM5" : "YM6";
        const uint32_t frames = b.be32(12);
        const uint32_t attrib = b.be32(16);
        const uint16_t drums  = b.be16(20);
        const uint32_t clock  = b.be32(22);
        const uint16_t rate   = b.be16(26);
        loopFrame             = b.be32(28);
        std::size_t off = 34 + static_cast<std::size_t>(b.be16(32));   // skip the extra data
        for (uint16_t i = 0; i < drums; ++i) {
            if (!b.has(off, 4)) { error = "truncated YM: digidrum table"; return false; }
            const uint32_t len = b.be32(off);
            off += 4;
            if (!b.has(off, len)) { error = "truncated YM: digidrum data"; return false; }
            off += len;
        }
        if (drums) out.notes.push_back(std::to_string(drums) + " digidrum sample(s): not played");
        if (!readNtString(b, off, out.title) || !readNtString(b, off, out.author) ||
            !readNtString(b, off, out.comment)) {
            error = "truncated YM: song strings";
            return false;
        }
        if (clock == 0 || rate == 0) { error = "corrupt YM: clock or frame rate 0"; return false; }
        if (clock > kMaxAyClockHz) {
            error = "corrupt YM: clock " + std::to_string(clock) + " Hz";
            return false;
        }
        if (static_cast<uint64_t>(frames) * 16 > size - off) {
            error = "truncated YM: " + std::to_string(frames) + " frames declared, " +
                    std::to_string((size - off) / 16) + " present";
            return false;
        }
        out.clockHz  = clock;
        out.clockSource = ClockSource::Header;
        out.clockName   = knownClockName(out.clockHz);
        out.clockOrigin = out.format + " header, offset 22";
        out.tickRate = rate;
        fr = {data + off, frames, 16, (attrib & 1u) != 0};
    } else if (id("YM4!")) {
        error = "YM4 is obsolete (ST-Sound dropped it): convert it to YM5";
        return false;
    } else if (id("MIX1") || id("YMT1") || id("YMT2")) {
        error = "YM sample formats (MIX1/YMT) carry no AY registers to play";
        return false;
    } else {
        error = "not a YM file";
        return false;
    }
    if (fr.count == 0) { error = "the YM holds no frame"; return false; }
    if (loopFrame >= fr.count) loopFrame = 0;

    uint8_t prev[14] = {};
    for (uint32_t f = 0; f < fr.count; ++f) {
        uint8_t regs[14];
        for (int r = 0; r < 14; ++r) regs[r] = static_cast<uint8_t>(fr.reg(f, r) & kRegMask[r]);
        const uint8_t r13 = fr.reg(f, 13);
        bool writeR13 = r13 != 0xFF;
        if (madMax) {
            // [B] ST-Sound YmMusic.cpp:404-430 @ a27c2933 (R0-R10 written at
            // 395-396 for every frame), YM_V2: R11, R12 and
            // R13 are written ONLY when R13 != $FF — R11 as found, R12 = 0,
            // shape 10 ("MADMAX specific"); in the other frames R12 is a
            // digi-drum's timer divisor, so the chip keeps its R11/R12 (bug
            // hunt 2026-12-17: the divisor landed in the envelope period).
            // R10 bit 7 starts a digi-drum.
            if (writeR13) { regs[12] = 0; regs[13] = 10; }
            else          { regs[11] = prev[11]; regs[12] = prev[12]; }
            if (fr.reg(f, 10) & 0x80) effects = true;
        } else if (fr.regsPerFrame == 16 && ((fr.reg(f, 1) & 0x30) || (fr.reg(f, 3) & 0x30))) {
            effects = true;                              // ST-Sound readYm6Effect / YM5 decode
        }
        appendFrame(out, f, 0, regs, writeR13, prev, f == 0 || f == loopFrame);
    }
    if (effects)
        out.notes.push_back(madMax ? "Mad Max digi-drums: not played"
                                   : "YM special effects (SID voice / DigiDrum / Sync Buzzer): not played");
    out.lengthTicks = fr.count;
    // Every YM has a loop frame (0 unless the header says otherwise); ST-Sound
    // jumps back to it when its player's loop mode is on (YmMusic.cpp).
    out.hasLoop   = true;
    out.loopTick  = loopFrame;
    out.loopEvent = firstEventAtOrAfter(out, loopFrame);
    return true;
}

}  // namespace aykeys

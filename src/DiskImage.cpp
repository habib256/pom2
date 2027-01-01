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

#include "DiskImage.h"
#include "SectorOrderSniff.h"
#include "WozBitTiming.h"
#include "WozFluxPhase.h"
#include "MacBinary.h"
#include "MediaNotch.h"
#include "TwoImgHeader.h"

#include "Block512Backing.h"
#include "DisketteFile.h"
#include "Logger.h"
#include "PersistentFs.h"
#include "TwoImg.h"
#include "Utf8Path.h"

#include <algorithm>
#include <string_view>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <vector>

namespace {

// 6-bit → on-disk nibble translation table. [B] Beneath Apple DOS pp.
// 3-20/3-21, Fig. 3.23 (page image): bit 7 set, at most one pair of adjacent
// 0 bits, at least one pair of adjacent 1 bits in bits 0-6; $AA and $D5
// reserved. (No adjacent 0s at all is the 5-and-3 rule, kTranslate5.)
constexpr uint8_t kGcrTable[64] = {
    0x96, 0x97, 0x9A, 0x9B, 0x9D, 0x9E, 0x9F, 0xA6,
    0xA7, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF, 0xB2, 0xB3,
    0xB4, 0xB5, 0xB6, 0xB7, 0xB9, 0xBA, 0xBB, 0xBC,
    0xBD, 0xBE, 0xBF, 0xCB, 0xCD, 0xCE, 0xCF, 0xD3,
    0xD6, 0xD7, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE,
    0xDF, 0xE5, 0xE6, 0xE7, 0xE9, 0xEA, 0xEB, 0xEC,
    0xED, 0xEE, 0xEF, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6,
    0xF7, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF,
};

// [C] Apple DOS 3.3 System Master boot sector, $084D (file offset $4D),
// contains the logical-to-physical table; this is its inverse: physical
// sector P on disk holds logical sector kDos33LogicalForPhysical[P]. A .dsk
// stores sectors in logical order, the disk carries them in physical order.
constexpr int kDos33LogicalForPhysical[16] = {
    0, 7, 14, 6, 13, 5, 12, 4, 11, 3, 10, 2, 9, 1, 8, 15
};

// ProDOS sector skewing for 5.25" disks. Mirror skew of the DOS 3.3 table
// — both are constant-skew variants of the standard +7/-8 Apple
// interleave, with sectors 0 and 15 fixed. Used for .po images, which
// store data in ProDOS-logical-sector order.
constexpr int kProDosLogicalForPhysical[16] = {
    0, 8, 1, 9, 2, 10, 3, 11, 4, 12, 5, 13, 6, 14, 7, 15
};

bool endsWithCi(const std::string& s, const char* suffix)
{
    const size_t n = std::strlen(suffix);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i) {
        const char a = s[s.size() - n + i];
        const char b = suffix[i];
        const auto lc = [](char c) -> char {
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
        };
        if (lc(a) != lc(b)) return false;
    }
    return true;
}

// 4-and-4 encoding: split a byte into "odd" (high) and "even" (low) bit
// halves, OR each with $AA so the result is always a valid disk nibble
// (bit-7 set, alternating bits guarantee no zero runs).
inline void write4and4(uint8_t*& dst, uint8_t b)
{
    *dst++ = static_cast<uint8_t>(((b >> 1) & 0x55) | 0xAA);
    *dst++ = static_cast<uint8_t>((b & 0x55) | 0xAA);
}

// Bit-reverse a 2-bit pair: bit 0 ↔ bit 1. Used when packing the low-2-bit
// triples for the 86 secondary nibbles — the swap makes the running-XOR
// checksum recover the original byte cleanly on read-back.
inline uint8_t rev2(uint8_t b) { return ((b & 1) << 1) | ((b >> 1) & 1); }

// Inverse of kGcrTable: maps a disk byte ($96-$FF) back to its 6-bit
// value (0..63), or 0xFF if the byte isn't a valid GCR nibble.
constexpr std::array<uint8_t, 256> makeGcrInverse()
{
    std::array<uint8_t, 256> t{};
    for (int i = 0; i < 256; ++i) t[i] = 0xFF;
    for (uint8_t v = 0; v < 64; ++v) t[kGcrTable[v]] = v;
    return t;
}
constexpr std::array<uint8_t, 256> kGcrInverse = makeGcrInverse();

// 5-bit → on-disk nibble table for 13-sector (5-and-3) GCR, used by
// DOS 3.1/3.2/3.2.1. [D] MAME src/lib/formats/ap2_dsk.cpp:264-269 @ mame0289
// (static translate5[]). [B] Beneath Apple DOS p. 3-15 (text layer): the 34
// bytes $AA-$FF with no adjacent 0 bits, $AA and $D5 reserved.
// [C] Running disk2_13.rom from $Cn00 to $Cn1E populates $0800+symbol
// with its index. All 32 assigned pairs invert to this table exactly.
constexpr uint8_t kTranslate5[32] = {
    0xAB, 0xAD, 0xAE, 0xAF, 0xB5, 0xB6, 0xB7, 0xBA,
    0xBB, 0xBD, 0xBE, 0xBF, 0xD6, 0xD7, 0xDA, 0xDB,
    0xDD, 0xDE, 0xDF, 0xEA, 0xEB, 0xED, 0xEE, 0xEF,
    0xF5, 0xF6, 0xF7, 0xFA, 0xFB, 0xFD, 0xFE, 0xFF,
};

// Inverse of kTranslate5: disk byte → 5-bit value (0..31), 0xFF if invalid.
constexpr std::array<uint8_t, 256> makeUntranslate5()
{
    std::array<uint8_t, 256> t{};
    for (int i = 0; i < 256; ++i) t[i] = 0xFF;
    for (uint8_t v = 0; v < 32; ++v) t[kTranslate5[v]] = v;
    return t;
}
constexpr std::array<uint8_t, 256> kUntranslate5 = makeUntranslate5();

// Decode one 4-and-4 byte (8 nibbles → 4 bytes). Returns the byte; the
// caller advances the cursor by 2.
inline uint8_t decode4and4(const uint8_t* p)
{
    return static_cast<uint8_t>(((p[0] << 1) & 0xAA) | (p[1] & 0x55));
}

// A read-only host file mounts as physically write-protected, so the guest
// sees the error at write time. Without the probe the save would defeat the
// marking: writeFileAtomic renames a sibling over the file, and POSIX rename
// needs write permission on the DIRECTORY only (with that read-only too, the
// save fails and the session's writes are lost). Same probe as
// `Block512Backing::loadFile` and `Disk35Image::loadFile`.
bool hostFileIsReadOnly(const std::string& path)
{
    return pom2::mediaFileIsReadOnly(path);   // MediaNotch.h — one probe everywhere
}

}  // namespace

DiskImage::DiskImage() : tracks(kTracks)
{
    for (auto& t : tracks) t.fill(0xFF);
}

uint8_t DiskImage::nibbleAt(int track, int index) const
{
    if (!loaded || track < 0 || track >= kTracks) return 0xFF;
    const int n = ((index % kNibblesPerTrack) + kNibblesPerTrack) % kNibblesPerTrack;
    return tracks[track][n];
}

// ── Content-driven format detection ────────────────────────────────────────
//
// The single decision point for what an image file is: loadFile() reads the
// file once and dispatches on the ImageKind found here.
DiskImage::DetectResult DiskImage::detectFormat(const std::string& path,
                                                const std::vector<uint8_t>& bytes)
{
    DetectResult r;
    const std::size_t totalLen = bytes.size();
    std::size_t baseOff = 0;
    bool macBinaryStripped = false;

    const auto forkOffset = pom2::macbinary::dataForkOffset(bytes.data(), totalLen);
    // Disk sectors can resemble a MacBinary header. Unwrap only if it reveals
    // a known payload and the file does not already have a valid disk size.
    auto knownPayloadLength = [](std::size_t len) {
        return len == static_cast<std::size_t>(kBytesPerImage)    ||
               len == static_cast<std::size_t>(kBytesPerImage13)  ||
               len == static_cast<std::size_t>(kTracks) * kNibblesPerTrack ||
               len == static_cast<std::size_t>(kTracks) * 6384;
    };
    // Magic-based formats have no fixed length — a 2IMG carries a header, a
    // payload and an optional comment — so they are recognised by signature
    // instead. All loaders consume this detected, unwrapped payload.
    auto magicAfterStrip = [&]() {
        if (totalLen - forkOffset < 4) return false;
        const uint8_t* q = bytes.data() + forkOffset;
        return std::memcmp(q, "2IMG", 4) == 0 ||
               std::memcmp(q, "WOZ1", 4) == 0 ||
               std::memcmp(q, "WOZ2", 4) == 0;
    };
    // The data-fork length, not "everything after the header": the fork may
    // be padded, or followed by a resource fork.
    const std::size_t dataForkLen = pom2::macbinary::dataForkLength(bytes.data(), totalLen);
    if (forkOffset &&
        !knownPayloadLength(totalLen) &&
        (knownPayloadLength(totalLen - forkOffset) || knownPayloadLength(dataForkLen) ||
         magicAfterStrip())) {
        baseOff = forkOffset;
        macBinaryStripped = true;
    }

    const uint8_t* base = bytes.data() + baseOff;
    // A stripped wrapper ends at its data fork; the padding and any
    // resource fork go into the envelope trailer and are written back.
    const std::size_t n = macBinaryStripped && dataForkLen ? dataForkLen
                                                           : totalLen - baseOff;

    auto addMacBinaryNote = [&](DetectResult& res) {
        if (macBinaryStripped) {
            if (!res.diag.empty()) res.diag += "; ";
            res.diag += "MacBinary header stripped";
            // The wrapper goes through the 2IMG envelope plumbing: write-back
            // re-emits its 128 header bytes, and the save's pre-fill read
            // starts past them (else every non-dirty track is corrupted).
            // A 2IMG inside MacBinary already set its own (wider) window.
            if (!res.twoImgWrap) {
                res.twoImgWrap         = true;
                res.twoImgHeaderEnd    = baseOff;
                res.twoImgTrailerStart = baseOff + n;
            }
        }
    };

    // ── 2IMG / .2mg — 64-byte (or longer) envelope around the payload ──
    // Spec: https://apple2.org.za/gswv/a2zine/Docs/DiskImage_2MG_Info.txt
    //   bytes  0..3   magic "2IMG"
    //   bytes  4..7   creator code (4 ASCII, free-form)
    //   bytes  8..9   header length (u16 LE — usually 64)
    //   bytes 10..11  version
    //   bytes 12..15  image format (u32 LE — 0=DOS, 1=ProDOS, 2=NIB)
    //   bytes 16..19  flags (u32 LE — bit 31 = locked/write-protect,
    //                  bit 8 = volume-number-valid, bits 0-7 = vol#)
    //   bytes 20..23  num blocks (ProDOS only — ignored here)
    //   bytes 24..27  data offset (u32 LE — usually 64)
    //   bytes 28..31  data length (u32 LE)
    //   bytes 32..47  comment / creator chunk pointers (preserved verbatim)
    if (n >= 64 &&
        base[0] == '2' && base[1] == 'I' && base[2] == 'M' && base[3] == 'G') {
        auto rd16 = [&](std::size_t o) -> uint16_t {
            return static_cast<uint16_t>(base[o]) |
                   (static_cast<uint16_t>(base[o + 1]) << 8);
        };
        auto rd32 = [&](std::size_t o) -> uint32_t {
            return static_cast<uint32_t>(base[o]) |
                   (static_cast<uint32_t>(base[o + 1]) << 8) |
                   (static_cast<uint32_t>(base[o + 2]) << 16) |
                   (static_cast<uint32_t>(base[o + 3]) << 24);
        };
        const uint16_t headerLen = rd16(8);
        const uint32_t format    = rd32(12);
        const uint32_t flags     = rd32(16);
        const uint32_t dataOff   = rd32(24);
        const uint32_t dataLen   = pom2::twoImgDataLength(base);

        if (headerLen < 52) {
            r.error = "Refused " + path + ": 2IMG header length " +
                      std::to_string(headerLen) + " is too small (need ≥ 52)";
            return r;
        }
        if (dataOff < headerLen || dataOff > n ||   // headerLen >= 52 above
            dataLen == 0 ||
            static_cast<std::size_t>(dataOff) + dataLen > n) {
            r.error = "Refused " + path +
                      ": 2IMG header points outside the file (dataOff=" +
                      std::to_string(dataOff) + ", dataLen=" +
                      std::to_string(dataLen) + ", file=" +
                      std::to_string(n) + ")";
            return r;
        }

        // Flags-word semantics: TwoImg.h, shared with Disk35Image and
        // Block512Backing.
        const uint8_t vol = pom2::twoImgVolume(flags);
        const bool    wp  = pom2::twoImgWriteProtected(flags);

        ImageKind kind = ImageKind::Unknown;
        SectorOrder order = SectorOrder::Dos33;
        switch (format) {
            case 0:
                if (dataLen != static_cast<uint32_t>(kBytesPerImage)) {
                    r.error = "Refused " + path +
                              ": 2IMG DOS payload must be 143360 bytes, got " +
                              std::to_string(dataLen);
                    return r;
                }
                kind = ImageKind::TwoImgDos;
                order = SectorOrder::Dos33;
                break;
            case 1:
                if (dataLen != static_cast<uint32_t>(kBytesPerImage)) {
                    r.error = "Refused " + path +
                              ": 2IMG ProDOS floppy payload must be 143360 "
                              "bytes, got " + std::to_string(dataLen) +
                              " (larger volumes belong on the HDV card)";
                    return r;
                }
                kind = ImageKind::TwoImgProDos;
                order = SectorOrder::ProDOS;
                break;
            case 2:
                if (dataLen != static_cast<uint32_t>(kTracks * kNibblesPerTrack) &&
                    dataLen != static_cast<uint32_t>(kTracks * 6384)) {
                    r.error = "Refused " + path +
                              ": 2IMG NIB payload must be 232960 or 223440 "
                              "bytes, got " + std::to_string(dataLen);
                    return r;
                }
                kind = ImageKind::TwoImgNib;
                break;
            default:
                r.error = "Refused " + path +
                          ": 2IMG header has unsupported format byte " +
                          std::to_string(format);
                return r;
        }

        r.kind               = kind;
        r.order              = order;
        r.payloadOff         = baseOff + dataOff;
        r.payloadLen         = dataLen;
        r.volumeNumber       = vol;
        r.writeProtect       = wp;
        r.twoImgWrap         = true;
        r.twoImgHeaderEnd    = baseOff + dataOff;
        r.twoImgTrailerStart = baseOff + dataOff + dataLen;
        const char* fmtName = (format == 0) ? "DOS 3.3"
                            : (format == 1) ? "ProDOS"
                                            : "NIB";
        r.diag = std::string("2IMG/.2mg wrapper, ") + fmtName +
                 " payload (" + std::to_string(dataLen) + " bytes)" +
                 (wp ? ", write-protected" : "") +
                 ", volume " + std::to_string(static_cast<int>(vol));
        addMacBinaryNote(r);
        return r;
    }

    // ── WOZ — magic bytes (case-sensitive ASCII + sentinel) ────────────
    // Per Applesauce WOZ 2.1 spec: first 8 bytes are 'WOZ1' or 'WOZ2'
    // followed by 0xFF 0x0A 0x0D 0x0A. The extension is a hint but the
    // magic is authoritative.
    if (n >= 8 &&
        base[0] == 'W' && base[1] == 'O' && base[2] == 'Z' &&
        (base[3] == '1' || base[3] == '2') &&
        base[4] == 0xFF && base[5] == 0x0A &&
        base[6] == 0x0D && base[7] == 0x0A) {
        r.kind       = ImageKind::Woz;
        r.payloadOff = baseOff;
        r.payloadLen = n;
        r.diag       = "WOZ" + std::string(1, static_cast<char>(base[3])) +
                       " bit-cell image (" + std::to_string(n) + " bytes)";
        addMacBinaryNote(r);
        return r;
    }

    // ── Raw .nib — exactly 232 960 bytes (35 × 6656) ──────────────────
    if (n == static_cast<std::size_t>(kTracks) * kNibblesPerTrack) {
        r.kind       = ImageKind::Nib232k;
        r.payloadOff = baseOff;
        r.payloadLen = n;
        r.diag       = ".nib raw nibble stream (35 × 6656 bytes)";
        addMacBinaryNote(r);
        return r;
    }

    // ── CNib2 .nib variant — exactly 223 440 bytes (35 × 6384) ────────
    // Rarer 6384/track encoding used by some pre-WOZ tooling. The loader
    // pads each track to the standard 6656 width with $FF sync bytes;
    // saveDirty truncates back when writing.
    if (n == static_cast<std::size_t>(kTracks) * 6384) {
        r.kind       = ImageKind::CNib2;
        r.payloadOff = baseOff;
        r.payloadLen = n;
        r.diag       = ".nib (CNib2) raw nibble stream (35 × 6384 bytes)";
        addMacBinaryNote(r);
        return r;
    }

    // ── 116 480-byte 13-sector image (DOS 3.1/3.2/3.2.1) ──────────────
    // 35 × 13 × 256. Pre-DOS-3.3, 5-and-3 GCR. Always DOS sector order
    // (ProDOS predates this format's relevance and is 16-sector only).
    if (n == static_cast<std::size_t>(kBytesPerImage13)) {
        r.kind         = ImageKind::Dos32_13;
        r.payloadOff   = baseOff;
        r.payloadLen   = n;
        r.order        = SectorOrder::Dos33;
        r.volumeNumber = 254;
        r.diag = "116 480-byte image, DOS 3.x 13-sector (5-and-3 GCR)";
        addMacBinaryNote(r);
        return r;
    }

    // ── 143 360-byte sector image — DOS 3.3 vs ProDOS skew ─────────────
    if (n == static_cast<std::size_t>(kBytesPerImage)) {
        // Extension hint: `.po` → ProDOS, else DOS 3.3.
        const bool extIsProdos = endsWithCi(path, ".po");
        SectorOrder order = extIsProdos ? SectorOrder::ProDOS
                                        : SectorOrder::Dos33;

        // The contents decide where they can, whatever the extension says
        // (SectorOrderSniff.h, shared with the ADTPro server).
        const bool prodosOrder = pom2::sectorOrderIsProdos(base, n, extIsProdos);
        const bool overridden = prodosOrder != extIsProdos;
        if (overridden) order = prodosOrder ? SectorOrder::ProDOS : SectorOrder::Dos33;

        r.kind = (order == SectorOrder::ProDOS) ? ImageKind::ProDos143k
                                                : ImageKind::Dsk143k;
        r.payloadOff   = baseOff;
        r.payloadLen   = n;
        r.order        = order;
        r.volumeNumber = 254;  // DOS 3.3 default; 2MG header may override later
        r.diag = std::string("143 360-byte image, ") +
                 (order == SectorOrder::ProDOS ? "ProDOS" : "DOS 3.3") +
                 " sector order" +
                 (overridden ? " (overridden by vol-dir content sniff)" : "");
        addMacBinaryNote(r);
        return r;
    }

    // ── No match → Unknown with a diagnostic error ─────────────────────
    r.error = "Refused " + path + ": " +
              (macBinaryStripped
                ? "after stripping the MacBinary header, payload "
                : "file ") +
              "size " + std::to_string(n) +
              " bytes doesn't match any supported format "
              "(143360=.dsk/.po, 232960=.nib, 223440=.nib/CNib2, "
              "WOZ magic missing)";
    return r;
}

bool DiskImage::loadNibFromBuffer(const uint8_t* data, std::size_t len,
                                  int nibblesPerTrack,
                                  const std::string& imgPath)
{
    if (nibblesPerTrack <= 0 || nibblesPerTrack > kNibblesPerTrack) {
        lastError = "loadNibFromBuffer: invalid nibblesPerTrack=" +
                    std::to_string(nibblesPerTrack);
        loaded = false;
        return false;
    }
    const std::size_t expected =
        static_cast<std::size_t>(kTracks) * static_cast<std::size_t>(nibblesPerTrack);
    if (len != expected) {
        lastError = "loadNibFromBuffer: expected " +
                    std::to_string(expected) + " bytes, got " +
                    std::to_string(len);
        loaded = false;
        return false;
    }
    // Non-WOZ images always use the standard 4 µs bit cell — clear any
    // WOZ2 INFO value left by a previous image in this (reused) drive slot.
    optimalBitTiming = 32;
    for (int t = 0; t < kTracks; ++t) {
        // CNib2 (6384/track): the 272 trailing nibbles become $FF, a normal
        // sync run at the track's wrap-around point.
        std::memcpy(tracks[t].data(),
                    data + static_cast<std::size_t>(t) * nibblesPerTrack,
                    static_cast<std::size_t>(nibblesPerTrack));
        if (nibblesPerTrack < kNibblesPerTrack) {
            std::memset(tracks[t].data() + nibblesPerTrack,
                        // a track cut to one turn stays cut (cutToOneTurn)
                        std::all_of(tracks[t].begin() + kSectorTrackNibbles,
                                    tracks[t].begin() + nibblesPerTrack,
                                    [](uint8_t b) { return b == 0; }) ? 0x00 : 0xFF,
                        static_cast<std::size_t>(kNibblesPerTrack - nibblesPerTrack));
        }
    }
    // 13-sector detection for raw nibble streams: a 13-sector disk's
    // address fields use the D5 AA B5 prologue (vs D5 AA 96 for 16-sector).
    // Scan track 0 so the card serves the 341-0009 boot PROM for 13s .nib
    // dumps (e.g. dos32std.nib).
    sectorsPerTrack_ = kSectorsPerTrack;
    {
        const auto& b = tracks[0];
        for (int i = 0; i + 2 < kNibblesPerTrack; ++i) {
            if (b[i] != 0xD5 || b[i + 1] != 0xAA) continue;
            if (b[i + 2] == 0xB5) { sectorsPerTrack_ = kSectorsPerTrack13; break; }
            if (b[i + 2] == 0x96) break;   // 16-sector address mark seen first
        }
    }
    path        = imgPath;
    loaded      = true;
    nibFormat   = true;
    cnib2Format = (nibblesPerTrack == 6384);
    wozFormat   = false;
    twoImgFormat = false;
    twoImgHeaderRaw.clear();
    twoImgTrailerRaw.clear();
    fileWriteProtected = false;
    hostReadOnly_      = false;
    integrityWarning_.clear();
    wozCompatibleHardware_ = 0;
    wozRequiredRamK_ = 0;
    sectorOrder = SectorOrder::Dos33;     // not meaningful for .nib
    dirty.fill(false);
    anyDirty    = false;
    lastError.clear();
    invalidateAllBitStreams();
    return true;
}

bool DiskImage::loadSectorImageFromBuffer(const uint8_t* data, std::size_t len,
                                          SectorOrder order, uint8_t volume,
                                          const std::string& imgPath)
{
    if (len == static_cast<std::size_t>(kBytesPerImage13)) {
        // DOS 3.1/3.2/3.2.1 13-sector, 5-and-3 GCR. Always DOS order.
        sectorsPerTrack_ = kSectorsPerTrack13;
        for (int t = 0; t < kTracks; ++t) {
            nibblizeTrack13(t,
                data + t * kSectorsPerTrack13 * kSectorBytes, volume);
        }
    } else if (len == static_cast<std::size_t>(kBytesPerImage)) {
        sectorsPerTrack_ = kSectorsPerTrack;
        const int* skew = (order == SectorOrder::ProDOS)
                          ? kProDosLogicalForPhysical
                          : kDos33LogicalForPhysical;
        for (int t = 0; t < kTracks; ++t) {
            nibblizeTrack(t,
                data + t * kSectorsPerTrack * kSectorBytes,
                volume, skew);
        }
    } else {
        lastError = "loadSectorImageFromBuffer: expected " +
                    std::to_string(kBytesPerImage) + " or " +
                    std::to_string(kBytesPerImage13) + " bytes, got " +
                    std::to_string(len);
        loaded = false;
        return false;
    }
    path        = imgPath;
    loaded      = true;
    nibFormat   = false;
    cnib2Format = false;
    wozFormat   = false;
    twoImgFormat = false;
    twoImgHeaderRaw.clear();
    twoImgTrailerRaw.clear();
    fileWriteProtected = false;
    hostReadOnly_      = false;
    integrityWarning_.clear();
    wozCompatibleHardware_ = 0;
    wozRequiredRamK_ = 0;
    // Non-WOZ images always use the standard 4 µs bit cell — clear any
    // WOZ2 INFO value left by a previous image in this (reused) drive slot.
    optimalBitTiming = 32;
    sectorOrder = order;
    dirty.fill(false);
    anyDirty    = false;
    lastError.clear();
    invalidateAllBitStreams();
    return true;
}

bool DiskImage::loadFile(const std::string& imgPath)
{
    // A moved-from image owns no tracks; its old dirty flags cannot be flushed.
    if (tracks.empty()) eject();
    if (!saveDirty()) return false;
    // Decode separately, then publish the completed image.
    auto replacement = std::make_unique<DiskImage>();
    replacement->fluxBusHz_ = fluxBusHz_;   // the drive's clock outlives the medium
    replacement->writeBackEnabled = writeBackEnabled;
    if (!replacement->loadFileUnchecked(imgPath)) {
        lastError = replacement->lastError;
        return false;
    }
    *this = std::move(*replacement);
    mountHold_.hold(imgPath);
    lineage_ = pom2::nextMediaCaptureSeq();
    return true;
}

bool DiskImage::loadFileUnchecked(const std::string& imgPath)
{
    // Stat BEFORE the read: a writer that slips in between is then seen as
    // an external change at the first commit instead of being missed.
    pom2::MediaFileStamp stamp = pom2::stampMediaFile(imgPath, /*withHash=*/false);
    // Slurp the whole file once; detectFormat needs the magic bytes and
    // size, and each per-format loader takes a buffer slice.
    std::ifstream f(pom2::fsPath(imgPath), std::ios::binary);
    if (!f) {
        lastError = "Cannot open " + imgPath;
        loaded = false;
        return false;
    }
    f.seekg(0, std::ios::end);
    const std::streampos end = f.tellg();
    // A 5.25-inch image is at most about 1.1 MiB in canonical WOZ1 form.
    // Leave generous room for WOZ2 chunks and wrappers, but reject sparse
    // or hostile multi-gigabyte files before converting their size to a
    // vector allocation.
    if (end < 0 || static_cast<std::uintmax_t>(end) > pom2::wozlimits::kMaxFileBytes) {
        lastError = "Disk image is too large: " + imgPath;
        loaded = false;
        return false;
    }
    const auto size = static_cast<std::size_t>(end);
    f.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(size);
    if (size > 0) {
        f.read(reinterpret_cast<char*>(bytes.data()),
               static_cast<std::streamsize>(size));
        if (!f) {
            lastError = "Short read on " + imgPath;
            loaded = false;
            return false;
        }
    }

    // A new medium restarts the write framing (see writeFlux) — a nibble
    // half-assembled from the previous disk must not land on this one.
    writeFraming.fill(WriteFraming{});
    // Every failure below leaves `loaded == false`; the per-format loaders
    // set `path` only on success. Drop the old one here: the AI control
    // server publishes `path` and `loaded` as independent fields, so a stale
    // path reads as a mounted disk.
    path.clear();

    const DetectResult det = detectFormat(imgPath, bytes);
    if (det.kind == ImageKind::Unknown) {
        lastError = det.error.empty()
                    ? std::string("Unknown image format: ") + imgPath
                    : det.error;
        pom2::log().warn("Disk II", lastError);
        loaded = false;
        return false;
    }

    const uint8_t* payload = bytes.data() + det.payloadOff;
    const std::size_t payloadLen = det.payloadLen;

    bool ok = false;
    sectorsPerTrack_ = kSectorsPerTrack;   // 13s loader overrides; reset on re-mount
    switch (det.kind) {
        case ImageKind::Woz:
            // Decode the already detected payload; no second file open.
            ok = loadWozBytes(std::vector<uint8_t>(payload, payload + payloadLen), imgPath);
            break;
        case ImageKind::Nib232k:
            ok = loadNibFromBuffer(payload, payloadLen,
                                   kNibblesPerTrack, imgPath);
            if (ok) {
                pom2::log().info("Disk II",
                    "Loaded " + imgPath + " — " + det.diag);
            }
            break;
        case ImageKind::CNib2:
            ok = loadNibFromBuffer(payload, payloadLen,
                                   /*nibblesPerTrack=*/6384, imgPath);
            if (ok) {
                pom2::log().info("Disk II",
                    "Loaded " + imgPath + " — " + det.diag);
            }
            break;
        case ImageKind::Dsk143k:
        case ImageKind::ProDos143k:
        case ImageKind::TwoImgDos:
        case ImageKind::TwoImgProDos:
        case ImageKind::Dos32_13:
            ok = loadSectorImageFromBuffer(payload, payloadLen,
                                           det.order, det.volumeNumber,
                                           imgPath);
            if (ok) {
                pom2::log().info("Disk II",
                    "Loaded " + imgPath + " — " + det.diag);
            }
            break;
        case ImageKind::TwoImgNib: {
            const int npt = (payloadLen ==
                static_cast<std::size_t>(kTracks * kNibblesPerTrack))
                ? kNibblesPerTrack : 6384;
            ok = loadNibFromBuffer(payload, payloadLen, npt, imgPath);
            if (ok) {
                pom2::log().info("Disk II",
                    "Loaded " + imgPath + " — " + det.diag);
            }
            break;
        }
        case ImageKind::Unknown:
            break;  // already handled above; keeps the switch exhaustive
    }

    // Capture the 2IMG envelope bytes for the eventual write-back path.
    // Done after the per-format loader so failed loads don't leave stale
    // wrapper state behind — twoImgFormat stays false when ok == false.
    if (ok && det.twoImgWrap) {
        twoImgFormat = true;
        twoImgHeaderRaw.assign(bytes.begin(),
                               bytes.begin() +
                                   static_cast<std::ptrdiff_t>(det.twoImgHeaderEnd));
        twoImgTrailerRaw.assign(bytes.begin() +
                                    static_cast<std::ptrdiff_t>(det.twoImgTrailerStart),
                                bytes.end());
        // Honour the container lock decoded by twoImgWriteProtected (bit 31
        // plus the legacy fallback) on top of any in-payload protection.
        if (det.writeProtect) fileWriteProtected = true;
    } else {
        // Non-2IMG load (or failure): make sure stale wrapper state from a
        // previous 2IMG mount doesn't survive a re-insert.
        twoImgFormat = false;
        twoImgHeaderRaw.clear();
        twoImgTrailerRaw.clear();
    }

    if (stamp.known) stamp.hash = pom2::hashMediaBytes(bytes.data(), bytes.size());
    fileStamp_ = ok ? stamp : pom2::MediaFileStamp{};

    // Host-filesystem write protection, folded in last so no per-format
    // loader can clear it (they all reset `fileWriteProtected` on entry).
    hostReadOnly_ = ok && hostFileIsReadOnly(imgPath);
    if (hostReadOnly_ && !fileWriteProtected) {
        pom2::log().info("Disk II",
            "Image file is not writable on disk — mounting "
            "write-protected: " + imgPath);
    }

    return ok;
}

bool DiskImage::loadFile(const std::string& imgPath, SectorOrder order)
{
    if (tracks.empty()) eject(); // reset a moved-from image before the flush
    if (!saveDirty()) return false;
    auto replacement = std::make_unique<DiskImage>();
    replacement->fluxBusHz_ = fluxBusHz_;   // the drive's clock outlives the medium
    replacement->writeBackEnabled = writeBackEnabled;
    if (!replacement->loadFileUnchecked(imgPath, order)) {
        lastError = replacement->lastError;
        return false;
    }
    *this = std::move(*replacement);
    mountHold_.hold(imgPath);
    lineage_ = pom2::nextMediaCaptureSeq();
    return true;
}

bool DiskImage::loadFileUnchecked(const std::string& imgPath, SectorOrder order)
{
    // Manual sector-order override: straight to the sector-image loader,
    // whatever `detectFormat` would have concluded.
    pom2::MediaFileStamp stamp = pom2::stampMediaFile(imgPath, /*withHash=*/false);
    std::ifstream f(pom2::fsPath(imgPath), std::ios::binary);
    if (!f) {
        lastError = "Cannot open " + imgPath;
        loaded = false;
        return false;
    }
    f.seekg(0, std::ios::end);
    const auto size = static_cast<std::size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    if (size != static_cast<std::size_t>(kBytesPerImage)) {
        lastError = "Expected " + std::to_string(kBytesPerImage) +
                    "-byte 5.25\" image, got " + std::to_string(size);
        loaded = false;
        return false;
    }
    std::vector<uint8_t> buf(size);
    f.read(reinterpret_cast<char*>(buf.data()),
           static_cast<std::streamsize>(size));
    if (!f) {
        lastError = "Short read";
        loaded = false;
        return false;
    }
    // A new medium restarts the write framing, and a failed load must not
    // leave the previous disk's path behind — same reasons as the
    // auto-detecting overload above.
    writeFraming.fill(WriteFraming{});
    path.clear();
    const bool ok = loadSectorImageFromBuffer(buf.data(), buf.size(),
                                              order, /*volume=*/254, imgPath);
    sectorOrderForced_ = ok;
    if (stamp.known) stamp.hash = pom2::hashMediaBytes(buf.data(), buf.size());
    fileStamp_ = ok ? stamp : pom2::MediaFileStamp{};
    hostReadOnly_ = ok && hostFileIsReadOnly(imgPath);
    if (hostReadOnly_) {
        pom2::log().info("Disk II",
            "Image file is not writable on disk — mounting "
            "write-protected: " + imgPath);
    }
    if (ok) {
        pom2::log().info("Disk II", "Loaded " + imgPath +
                         " (35 tracks, 16 sectors, GCR-encoded, " +
                         (order == SectorOrder::ProDOS ? "ProDOS" : "DOS 3.3") +
                         " order — manual override)");
    }
    return ok;
}

// ── WOZ1 / WOZ2 loader ─────────────────────────────────────────────────────
//
// Started as a port of [D] MAME `lib/formats/woz_dsk.cpp` (since renamed
// `as_dsk.cpp`: woz_format::load, :308-397 @ mame0289); the reference is
// now [B] the WOZ 2.1 specification, which wins where they differ (a bad CRC
// mounts read-only, an INFO version above 3 loads). See docs/dev/storage-woz.md § Reference and layout.
//
// File layout (both versions):
//   12-byte header: magic "WOZ1\xFF\n\r\n" or "WOZ2\xFF\n\r\n"
//                  + 4-byte CRC32 of the rest of the file (LE; 0 = "not
//                    computed"); checked in the body.
//   chunks: 4-byte chunk_id + 4-byte LE length + payload, repeated.
//           Mandatory: INFO, TMAP, TRKS. Optional: META, WRIT, FLUX.
//
// INFO (>= 60 bytes):
//   [0]  info_version  (1 = WOZ1 style INFO, 2+ = WOZ2 fields)
//   [1]  disk_type     (1 = 5.25", 2 = 3.5") — POM2 only handles 5.25"
//   [2]  write_protected
//   [3]  synchronized
//   [4]  cleaned
//   [5..36]  creator (32 chars, space-padded)
//   v2+: disk_sides, boot_sector_format, optimal_bit_timing,
//        compatible_hardware (LE u16), required_ram (LE u16),
//        largest_track (LE u16, in 512-byte blocks)
//
// TMAP (160 bytes):
//   One byte per quarter-track 0..159. Value = TRK index (0..159) or
//   $FF when that quarter-track is unused. Multiple quarter-tracks
//   typically share a TRK: [B] WOZ 2.1 reference, TMAP example —
//   TMAP[0..1] = 0, TMAP[2] = $FF, TMAP[3..5] = 1, TMAP[6] = $FF.
//
// TRKS:
//   WOZ1: 160 fixed-size 6656-byte slots.
//     bytes 0..6645  bit data (MSB-first within each byte)
//     6646..6647     bytes_used    (LE u16)
//     6648..6649     bit_count     (LE u16)
//     6650..6651     splice_point  (LE u16, $FFFF = none)
//     6652           splice_nibble
//     6653           splice_bit_count
//   WOZ2: 160 × 8-byte TRK headers, then track bit data:
//     hdr  starting_block (LE u16, 0 = unused; offset = block × 512)
//          block_count    (LE u16)
//          bit_count      (LE u32)
bool DiskImage::loadWozBytes(std::vector<uint8_t> buf, const std::string& imgPath)
{
    if (buf.size() < 12 || buf.size() > pom2::wozlimits::kMaxFileBytes) {
        lastError = "WOZ payload truncated or too large";
        loaded = false; return false;
    }
    // The caller has already stripped any MacBinary envelope.
    const size_t wozSize = buf.size();

    const bool isWoz1 = std::memcmp(buf.data(), "WOZ1", 4) == 0;
    const bool isWoz2 = std::memcmp(buf.data(), "WOZ2", 4) == 0;
    if (!isWoz1 && !isWoz2) {
        lastError = "Not a WOZ file (missing WOZ1/WOZ2 magic)";
        loaded = false; return false;
    }
    if (buf[4] != 0xFF || buf[5] != 0x0A
        || buf[6] != 0x0D || buf[7] != 0x0A) {
        lastError = "WOZ header sentinel bytes wrong";
        loaded = false; return false;
    }
    // Bytes 8..11 = CRC32 of bytes [12..EOF).
    // [B] WOZ 2.1 reference, "Header" (applesaucefdc.com/woz/reference2/) —
    //     "a CRC of all remaining data in the file … is not necessary to
    //     process the file. If the CRC is 0x00000000, then no CRC has been
    //     calculated for the file and should be ignored" — so a mismatch MOUNTS,
    //     write-protected, with the reason on record: the readable tracks
    //     stay readable, nothing is written over the damage (a save would
    //     stamp a fresh CRC on it). [D] MAME as_dsk.cpp:324-327 @ mame0289
    //     rejects it: one flipped META byte makes every track unreachable.
    // [D] Casso WozLoader.cpp:581-596 @ 2d899adf — read-only on mismatch.
    std::string integrity;   // why this image is held read-only; empty = sound
    {
        const uint32_t expected =
            static_cast<uint32_t>(buf[ 8])        |
            (static_cast<uint32_t>(buf[ 9]) <<  8) |
            (static_cast<uint32_t>(buf[10]) << 16) |
            (static_cast<uint32_t>(buf[11]) << 24);
        if (expected != 0) {
            const uint32_t crc = wozCrc32(buf.data() + 12, wozSize - 12);
            if (crc != expected) {
                char msg[96];
                std::snprintf(msg, sizeof(msg),
                    "WOZ CRC32 mismatch (header=$%08X, computed=$%08X)",
                    expected, crc);
                integrity = msg;
            }
        }
    }

    // Walk chunks starting at offset 12.
    int      diskType = 1;
    fileWriteProtected = false;
    hostReadOnly_      = false;
    // Re-arm the 4 µs default before parsing INFO: this DiskImage object is
    // reused across disk swaps, so a WOZ1 (or truncated-INFO WOZ2) loaded
    // after a non-standard-timing WOZ2 must not inherit the old cell width.
    optimalBitTiming = 32;
    int      infoVersion = isWoz2 ? 2 : 1;
    bool     haveInfo = false;
    std::string_view bitTimingCreator;
    bool     haveTmap = false;
    std::array<uint8_t, 160> tmap{};
    tmap.fill(0xFF);
    size_t   trksOff   = 0;
    size_t   trksLen   = 0;
    // FLUX chunk (WOZ2 v2.1+, info_version >= 3): overrides TRKS for any
    // quarter-track whose `fluxFidx[qt]` is not 0xFF, keeping the sub-cell
    // timing tight protections need (Wings of Fury, Captain Goodnight, Ankh).
    uint16_t fluxBlock        = 0;   // INFO+46 (u16 LE, file-block units)
    uint16_t fluxLargestTrack = 0;   // INFO+48 (u16 LE, in blocks)
    uint8_t  bootFormat       = 0;       // INFO+38 boot_sector_format (below)

    auto readU16LE = [&](size_t o) -> uint32_t {
        return static_cast<uint32_t>(buf[o])
             | (static_cast<uint32_t>(buf[o + 1]) << 8);
    };
    auto readU32LE = [&](size_t o) -> uint32_t {
        return static_cast<uint32_t>(buf[o])
             | (static_cast<uint32_t>(buf[o + 1]) << 8)
             | (static_cast<uint32_t>(buf[o + 2]) << 16)
             | (static_cast<uint32_t>(buf[o + 3]) << 24);
    };

    size_t fluxChunkOff = 0;
    std::string cutChunk;   // why the chunk walk stopped early; empty = it did not
    size_t off = 12;
    while (off <= wozSize && wozSize - off >= 8) {
        const uint32_t len = readU32LE(off + 4);
        const size_t   dataOff = off + 8;
        if (static_cast<size_t>(len) > wozSize - dataOff) {
            // [B] WOZ 2.1 reference: INFO, TMAP and TRKS hold the disk, META
            // and WRIT are optional. Those three read whole, it mounts as a
            // bad CRC does, read-only; a FLUX map in use is asked for below.
            if (!haveInfo || !haveTmap || trksLen == 0) {
                lastError = "WOZ chunk length runs past EOF";
                loaded = false; return false;
            }
            std::string id(buf.begin() + static_cast<std::ptrdiff_t>(off),
                           buf.begin() + static_cast<std::ptrdiff_t>(off + 4));
            for (char& c : id) if (c < ' ' || c > '~') c = '?';
            cutChunk = "its " + id + " chunk runs past the end of the file";
            integrity += (integrity.empty() ? "" : "; ") + cutChunk;
            break;
        }
        if (std::memcmp(buf.data() + off, "INFO", 4) == 0) {
            if (len >= 5) {
                infoVersion        = buf[dataOff + 0];
                diskType           = buf[dataOff + 1];
                fileWriteProtected = buf[dataOff + 2] != 0;
            }
            // INFO version 2+ adds optimal_bit_timing at +39 (125 ns units;
            // 32 = 4 µs). WOZ1 and a truncated INFO keep 32; a value outside
            // [8, 64] (1-8 µs) is ignored, keeping 32.
            bitTimingCreator = {};
            if (isWoz2 && infoVersion == 2 && len >= 40) {
                bitTimingCreator = std::string_view(
                    reinterpret_cast<const char*>(buf.data() + dataOff + 5), 32);
                while (!bitTimingCreator.empty() && bitTimingCreator.back() == ' ')
                    bitTimingCreator.remove_suffix(1);
            }
            if (infoVersion >= 2 && len >= 40) {
                const uint8_t obt = buf[dataOff + 39];
                if (obt >= 8 && obt <= 64) {
                    optimalBitTiming = obt;
                }
            }
            // [B] WOZ 2.1 reference, INFO +40 "Compatible Hardware" and +42
            //     "Required RAM" (both uint16 LE, INFO version 2). Kept as
            //     the image states them; what to say about them is
            //     WozCompat.h's.
            if (infoVersion >= 2 && len >= 44) {
                wozCompatibleHardware_ = static_cast<uint16_t>(
                    buf[dataOff + 40] | (buf[dataOff + 41] << 8));
                wozRequiredRamK_ = static_cast<uint16_t>(
                    buf[dataOff + 42] | (buf[dataOff + 43] << 8));
            }
            // INFO+38 (v2) boot_sector_format. [B] WOZ 2 reference: 0 =
            // unknown, 1 = 16-sector boot sector, 2 = 13-sector, 3 = both.
            // 2 routes a DOS 3.2 .woz to the 13-sector boot PROM; 1 and 3
            // are as authoritative and keep the 16-sector one, unsniffed.
            if (infoVersion >= 2 && len >= 39) bootFormat = buf[dataOff + 38];
            // INFO version 3 (WOZ2 v2.1+) adds flux_block / largest_flux_track
            // at offsets +46 / +48 ([B] WOZ 2.1, INFO chunk). Older versions
            // report 0. [D] MAME `as_dsk.cpp:341-345` @ mame0289.
            // WOZ2 only: in a WOZ1 whose INFO claims version 3, TRK headers
            // would be read out of its track bits, and a save write into them.
            if (isWoz2 && infoVersion >= 3 && len >= 50) {
                fluxBlock        = static_cast<uint16_t>(readU16LE(dataOff + 46));
                fluxLargestTrack = static_cast<uint16_t>(readU16LE(dataOff + 48));
                if (fluxLargestTrack == 0) fluxBlock = 0;
            }
            haveInfo = true;
        } else if (std::memcmp(buf.data() + off, "TMAP", 4) == 0) {
            if (len >= 160) {
                std::memcpy(tmap.data(), buf.data() + dataOff, 160);
                haveTmap = true;
            }
        } else if (std::memcmp(buf.data() + off, "TRKS", 4) == 0) {
            trksOff = dataOff;
            trksLen = len;
        } else if (std::memcmp(buf.data() + off, "FLUX", 4) == 0 && len >= 160) {
            fluxChunkOff = off;          // INFO+46 says whether it is in use
        }
        // META / WRIT / unknown: ignored.
        off = dataOff + len;
    }

    if (!haveInfo || !haveTmap || trksLen == 0) {
        lastError = "WOZ file missing INFO/TMAP/TRKS";
        loaded = false; return false;
    }
    // [B] WOZ 2.1 reference § INFO Chunk — "use >= when checking the INFO
    //     Version field. The INFO chunk will always be upgraded in a safe way
    //     for older consumers": a version above 3 loads, its v3 fields read
    //     by the `>=` tests above. 0 is no version. [D] MAME as_dsk.cpp:337-339
    //     @ mame0289 rejects >3: do not follow.
    if (infoVersion < 1) {
        lastError = "WOZ info_version " + std::to_string(infoVersion)
                  + " is not a WOZ INFO version (they start at 1)";
        loaded = false; return false;
    }
    if (diskType != 1) {
        lastError = "WOZ disk_type " + std::to_string(diskType)
                  + " not supported (only 5.25\" / type 1)";
        loaded = false; return false;
    }

    // Reset state. Tracks[] is filled with sync $FF — the legacy gate
    // returns endless sync (won't boot, but won't crash) if someone
    // accidentally bypasses the LSS path on a WOZ image.
    for (auto& t : tracks) t.fill(0xFF);
    invalidateAllBitStreams();
    dirty.fill(false);
    anyDirty = false;
    wozQtByteOff.fill(0);
    wozQtByteLen.fill(0);
    wozQtBitCount.fill(0);
    wozQtDirty.fill(false);
    wozAllocFailed_.fill(false);
    for (auto& ticks : wozQtFluxTicks) ticks.clear();
    wozQtFluxPeriodTicks.fill(0);
    wozQtFluxHeaderOff.fill(0);

    // FLUX map: 160 bytes, one per quarter-track, indexing the same TRK
    // header table as TMAP; for a flux record the header's third field is a
    // count of delta bytes, not of bits.
    std::array<uint8_t, 160> fluxFidx{};
    fluxFidx.fill(0xFF);
    bool haveFlux = false;
    if (fluxBlock != 0) {
        size_t chunkOff = static_cast<size_t>(fluxBlock) * 512;
        // [B] WOZ 2.1 reference, FLUX: INFO's block is "a shortcut to locate the
        // 'FLUX' chunk"; the chunk the walk met is the map when it leads elsewhere.
        if (fluxChunkOff && chunkOff != fluxChunkOff) {
            chunkOff = fluxChunkOff;
            integrity += (integrity.empty() ? "" : "; ") + std::string("its FLUX map is not where INFO says");
        }
        // The 8-byte chunk header (4-byte ID "FLUX" + 4-byte size)
        // precedes the FIDX array. [D] MAME `as_dsk.cpp:382` @ mame0289 reads
        // `img[off_flux*512 + 8 + trkid]` without checking the chunk ID;
        // POM2 checks it, so a misplaced blob is not read as flux.
        if (chunkOff <= wozSize && wozSize - chunkOff >= 8 + 160
            && std::memcmp(buf.data() + chunkOff, "FLUX", 4) == 0) {
            std::memcpy(fluxFidx.data(), buf.data() + chunkOff + 8, 160);
            haveFlux = true;
            fluxChunkOff = chunkOff;
        }
    }
    // The map says which tracks are flux: without it they would mount empty.
    if (!cutChunk.empty() && fluxBlock != 0 && !haveFlux) {
        lastError = "WOZ is cut before the end of its FLUX map: " + cutChunk;
        loaded = false; return false;
    }
    if (fluxBlock != 0 && !haveFlux)
        integrity += (integrity.empty() ? "" : "; ") + std::string("it holds no FLUX map, though INFO names one");

    // Expanded tracks store one BYTE per bit plus an int per flux event.
    // Bound both each track and their aggregate before allocating: a compact
    // FLUX delta stream full of 0xFF can describe hundreds of millions of
    // synthetic cells even though the source file itself is below 16 MiB.
    using namespace pom2::wozlimits;
    size_t expandedBytes = 0;
    const size_t fluxPhases = haveFlux ? pom2::wozphase::find(buf) : 0;
    // WOZ2: what each TRK record in use lets a save write (woz2RecordOverlap).
    std::vector<WozRecordSpan> recordSpans;

    // Helper: parse one flux track into bitStream[qt] + fluxStream[qt].
    //
    // Flux delta encoding:
    // [B] WOZ 2.1 reference, TRKS (applesaucefdc.com/woz/reference2/,
    //     fetched 2026-11-01) — "Each byte represents a single flux
    //     transition and its value is the number of ticks since the
    //     previous flux transition"; 255 continues the delta; the streams
    //     "are properly looped so there is no time warp when wrapping".
    // [D] MAME as_dsk.cpp:81-102 @ mame0289 — load_flux_track pushes
    //     MG_F|0 ("There is always a pulse at index, and it's the last one
    //     in the stream"; MG_F is a flux orientation change, flopimg.h:474).
    //   - The TRK header at trks_off + fidx*8 has the same layout as
    //     bit-cell tracks: u16 starting_block, u16 block_count, u32
    //     track_size — but `track_size` here is the byte count of the
    //     delta stream, not a bit count.
    //   - Walk bytes; each byte is a tick count (1 tick = 125 ns).
    //   - A byte == 0xFF means "no flux this step" (continuation).
    //   - Otherwise emit one flux event at cumulative cpos ticks.
    //   - The LAST byte is a transition too: the one that closes the
    //     loop, at cumulative tick == period, i.e. angular position 0.
    //     It is stored at 0 (front of the sorted list). Dropped as a mere
    //     time marker, a "1" reads as a "0" at the seam: audit
    //     parite-flopimg-as_dsk-wozfdc-2026-11-01, constat 1.
    //
    // The 125 ns positions in wozQtFluxTicks[qt] are the surface, kept for
    // writes and for the save; fluxStream / bitStream are their projection
    // onto LSS cycles, made on first use (`projectFluxTrack`; DiskImage.h,
    // fluxBusHz_).
    auto loadFluxTrack = [&](int qt, uint8_t fidx) -> bool {
        if (fidx >= kWoz2TrkRecords) return false;   // see woz2Capacity
        const size_t hdrOff = trksOff + static_cast<size_t>(fidx) * 8;
        const size_t trksEnd = trksOff + trksLen;
        if (hdrOff > trksEnd || trksEnd - hdrOff < 8) return false;
        const uint32_t startBlock = readU16LE(hdrOff + 0);
        const uint32_t blockCount = readU16LE(hdrOff + 2);
        const uint32_t trackSize  = readU32LE(hdrOff + 4);
        if (startBlock == 0 || blockCount == 0 || trackSize == 0 ||
            trackSize > static_cast<size_t>(blockCount) * 512 ||
            trackSize > kMaxFluxTrackBytes) return false;
        const size_t dataOff = static_cast<size_t>(startBlock) * 512;
        const size_t capacity = woz2Capacity(trksOff, trksLen, wozSize, dataOff,
                                             size_t{blockCount} * 512, trackSize);
        if (capacity == 0) return false;   // past its region, or damage

        // First pass: sum total ticks to size the synthetic bitStream.
        uint64_t totalTicks = 0;
        for (uint32_t i = 0; i < trackSize; ++i)
            totalTicks += buf[dataOff + i];
        if (totalTicks == 0) return false;

        // Synthetic cells follow the image's nominal cell width
        // (`lssCyclesPerCell()`, honouring INFO+39 optimal_bit_timing)
        // so the bit-cell view stays aligned with bit-cell TRKS tracks
        // of the same image.
        if (totalTicks > static_cast<uint64_t>(INT32_MAX)) return false;
        const auto periodLss = fluxPeriodToLss(static_cast<int64_t>(totalTicks));
        const auto cellCount = fluxCellCount(periodLss, cellQuarters());
        if (cellCount == 0 || cellCount > kMaxTrackBits) return false;
        const size_t allocation = fluxTrackAllocation(cellCount, trackSize);
        if (allocation > kMaxExpandedBytes - expandedBytes) return false;
        expandedBytes += allocation;

        auto& ticks = wozQtFluxTicks[qt];
        ticks.clear();
        ticks.reserve(trackSize);         // upper bound

        uint64_t cpos = 0;                // cumulative ticks
        for (uint32_t i = 0; i < trackSize; ++i) {
            const uint8_t step = buf[dataOff + i];
            cpos += step;
            if (step != 0xFF && i != trackSize - 1)
                ticks.push_back(static_cast<int>(cpos));
        }
        // The closing transition (last byte, non-255) sits at position 0.
        if (buf[dataOff + trackSize - 1] != 0xFF &&
            (ticks.empty() || ticks.front() != 0))
            ticks.insert(ticks.begin(), 0);
        if (fluxPhases) {
            const uint32_t phase = readU32LE(fluxPhases + static_cast<size_t>(qt) * 4);
            if (phase > 0 && phase < totalTicks) {
                const int wrapAt = static_cast<int>(totalTicks - phase);
                const auto wrap = std::lower_bound(ticks.begin(), ticks.end(), wrapAt);
                for (auto it = ticks.begin(); it != wrap; ++it) *it += static_cast<int>(phase);
                for (auto it = wrap; it != ticks.end(); ++it) *it -= wrapAt;
                std::rotate(ticks.begin(), wrap, ticks.end());
            }
        }
        // Projected on first use, not here: the drive that takes this image
        // may run from another clock (setFluxClockHz), and projecting 160
        // quarter tracks twice would be done under the machine's lock.
        bitStream[qt].clear();
        fluxStream[qt].clear();
        bitStreamValid[qt]  = false;
        fluxStreamValid[qt] = false;
        // Record the TRUE revolution period — the tick-delta sum, the
        // same total MAME accumulates for a flux track ([D] `as_dsk.cpp:
        // 87-89` @ mame0289). `trackPeriod` must serve this rather than
        // `cellCount × cyc`: the ceil-rounded synthetic cell count
        // overshoots by up to `cyc-1` LSS cycles, and the flux timeline
        // would slip against the angular wrap every revolution.
        fluxQtPeriodLss[qt] = static_cast<int>(periodLss);
        wozQtFluxPeriodTicks[qt] = static_cast<int>(totalTicks);
        wozQtFluxHeaderOff[qt] = hdrOff;
        wozQtByteOff[qt] = dataOff;
        wozQtByteLen[qt] = capacity;      // not block_count × 512: woz2Capacity
        recordSpans.push_back({fidx, dataOff, dataOff + capacity, true});
        return true;
    };

    // Walk all 160 TMAP entries, every quarter-track, not tmap[t*4]: copy
    // protections (David-DOS, Locksmith) keep data at qt%4 != 0. [B] WOZ 2.1
    // reference § FLUX Chunk — a track with "valid entries in both the 'TMAP'
    // and 'FLUX' maps, the 'FLUX' one should be used". [D] MAME
    // as_dsk.cpp:381-390 @ mame0289 agrees.
    int populatedSlots = 0;
    int populatedWholeTracks = 0;
    int populatedFluxSlots = 0;
    // Quarter-tracks the index names but whose record cannot be read. Any one
    // holds the image read-only: a save would rewrite a file whose table is
    // already inconsistent.
    std::vector<int> damagedQts;
    for (int qt = 0; qt < kQuarterTracks; ++qt) {
        // FLUX path: highest precedence for v2.1+ images.
        if (haveFlux && fluxFidx[qt] != 0xFF) {
            if (loadFluxTrack(qt, fluxFidx[qt])) {
                ++populatedSlots;
                if ((qt & 3) == 0) ++populatedWholeTracks;
                ++populatedFluxSlots;
                continue;
            }
            // fall through to bit-cell stream if flux parse fails
            damagedQts.push_back(qt);
        }
        const uint8_t trkIdx = tmap[qt];
        if (trkIdx == 0xFF) continue;     // quarter-track absent

        size_t bitDataOff   = 0;
        size_t bitDataBytes = 0;
        size_t bitCount     = 0;
        if (isWoz1) {
            // WOZ1 fixed-slot layout. Each TRK is exactly 6656 bytes.
            const size_t slotOff = trksOff + static_cast<size_t>(trkIdx) * 6656;
            const size_t trksEnd = trksOff + trksLen;
            if (slotOff > trksEnd || trksEnd - slotOff < 6656) {
                damagedQts.push_back(qt);
                continue;
            }
            bitDataOff   = slotOff;
            bitDataBytes = 6646;
            bitCount     = readU16LE(slotOff + 6648);
        } else {
            // WOZ2: 8-byte TRK headers at the start of TRKS, data at
            // file-absolute block offsets. Only 160 of them (woz2Capacity).
            if (trkIdx >= kWoz2TrkRecords) { damagedQts.push_back(qt); continue; }
            const size_t hdrOff = trksOff + static_cast<size_t>(trkIdx) * 8;
            const size_t trksEnd = trksOff + trksLen;
            if (hdrOff > trksEnd || trksEnd - hdrOff < 8) {
                damagedQts.push_back(qt);
                continue;
            }
            const uint32_t startBlock = readU16LE(hdrOff + 0);
            const uint32_t blockCount = readU16LE(hdrOff + 2);
            const uint32_t bc         = readU32LE(hdrOff + 4);
            // An all-zero TRK is an EMPTY record, not a broken one: the
            // quarter-track is simply absent. A half-filled one is damage.
            if (startBlock == 0 && blockCount == 0 && bc == 0) continue;
            if (startBlock == 0 || blockCount == 0 || bc == 0) {
                damagedQts.push_back(qt);
                continue;
            }
            bitDataOff   = static_cast<size_t>(startBlock) * 512;
            bitDataBytes = static_cast<size_t>(blockCount) * 512;
            bitCount     = bc;
        }
        // kMaxTrackBits: real 5.25" tracks hold ~50k bits (WOZ1 slots cap at
        // 53,168); 1 Mi-bit stops a hostile TRKS header driving a huge
        // expansion (bitStream is one BYTE per bit). expandedBytes caps the
        // aggregate over bit-cell and FLUX slots (duplicate map entries).
        if (bitCount == 0) continue;      // WOZ1 slot never written: absent
        if (!isWoz1 && bitCount <= bitDataBytes * 8)   // as FLUX; 0 = damage below
            bitDataBytes = woz2Capacity(trksOff, trksLen, wozSize, bitDataOff,
                                        bitDataBytes, (bitCount + 7) / 8);
        if (bitCount > kMaxTrackBits
            || bitCount > bitDataBytes * 8
            || bitDataOff > wozSize || bitDataBytes > wozSize - bitDataOff) {
            // Skip the malformed track rather than aborting the load — the
            // rest of the disk is still worth reading — but remember it.
            damagedQts.push_back(qt);
            continue;
        }
        if (bitCount > kMaxExpandedBytes - expandedBytes) {
            lastError = "WOZ TRKS data implausibly large (hostile header?)";
            loaded = false; return false;
        }
        expandedBytes += bitCount;

        auto& bits = bitStream[qt];
        bits.resize(bitCount);
        for (size_t b = 0; b < bitCount; ++b) {
            const size_t byteIdx   = b / 8;
            const int    bitInByte = 7 - static_cast<int>(b % 8);
            bits[b] = static_cast<uint8_t>(
                (buf[bitDataOff + byteIdx] >> bitInByte) & 1);
        }
        bitStreamValid[qt] = true;
        // Where the write-back re-packs bitStream[qt] into `wozRaw`.
        wozQtByteOff[qt]  = bitDataOff;
        wozQtByteLen[qt]  = bitDataBytes;
        wozQtBitCount[qt] = bitCount;
        if (!isWoz1)   // the splice rewrites exactly the bits' bytes
            recordSpans.push_back({trkIdx, bitDataOff, bitDataOff + (bitCount + 7) / 8});
        ++populatedSlots;
        if ((qt & 3) == 0) ++populatedWholeTracks;
    }

    // A map with no entry at all is a blank disk, as AppleWin makes one: every
    // track gets its record at the first write (growWozForTrack). Entries that
    // lead nowhere are a damaged file.
    // One with half or quarter tracks only is what that disk becomes when its
    // first write lands off a whole track, so it loads.
    const bool blank = !haveFlux && fluxBlock == 0 && std::all_of(std::begin(tmap), std::end(tmap),
                                                [](uint8_t t) { return t == 0xFF; });
    if (populatedSlots == 0 && !blank) {
        lastError = "WOZ file has no usable tracks";
        loaded = false; return false;
    }
    {   // Check fast bit-cell timings against the captured revolution (WozBitTiming.h).
        std::vector<std::size_t> counts;
        std::vector<std::size_t> wholeTrackOffsets;
        for (int qt = 0; qt < kQuarterTracks; qt += 4) {
            if (!bitStreamValid[qt] || wozQtFluxPeriodTicks[qt] != 0) continue;
            counts.push_back(wozQtBitCount[qt]);
            wholeTrackOffsets.push_back(wozQtByteOff[qt]);
        }
        // An alias in TMAP is not an independent recording of a revolution.
        std::sort(wholeTrackOffsets.begin(), wholeTrackOffsets.end());
        if (std::adjacent_find(wholeTrackOffsets.begin(), wholeTrackOffsets.end()) != wholeTrackOffsets.end())
            bitTimingCreator = {};
        const uint8_t played = pom2::effectiveWozBitTiming(optimalBitTiming, counts, bitTimingCreator);
        if (played != optimalBitTiming) pom2::log().info("Disk II", "WOZ declares bit timing "
            + std::to_string(optimalBitTiming) + ", its tracks fill a revolution at " + std::to_string(played));
        optimalBitTiming = played;
    }

    // 13-sector routing. INFO+38 (v2) is authoritative; WOZ1 and v2
    // images with boot_sector_format 0 ("unknown") fall back to sniffing
    // track 0's bit stream for the 5-and-3 address prologue D5 AA B5 vs
    // the 6-and-2 D5 AA 96, bit by bit: a WOZ track need not start on a
    // nibble boundary. DiskIICard picks the boot PROM on is13Sector().
    // A FLUX track 0 has its cells projected on first use; this is it.
    const bool sniff = bootFormat == 0 || bootFormat > 3;   // unknown only
    if (sniff && wozQtFluxPeriodTicks[0] != 0 && !bitStreamValid[0])
        projectFluxTrack(0);
    if (bootFormat == 2) {
        sectorsPerTrack_ = kSectorsPerTrack13;
    } else if (sniff && bitStreamValid[0]) {
        static const uint8_t kPro13[24] = {1,1,0,1,0,1,0,1,   // D5
                                           1,0,1,0,1,0,1,0,   // AA
                                           1,0,1,1,0,1,0,1};  // B5
        static const uint8_t kPro16[24] = {1,1,0,1,0,1,0,1,   // D5
                                           1,0,1,0,1,0,1,0,   // AA
                                           1,0,0,1,0,1,1,0};  // 96
        const auto& bits = bitStream[0];
        bool found13 = false, found16 = false;
        for (size_t i = 0; i + 24 <= bits.size() && !(found13 || found16);
             ++i) {
            bool m13 = true, m16 = true;
            for (int k = 0; k < 24 && (m13 || m16); ++k) {
                if (bits[i + static_cast<size_t>(k)] != kPro13[k]) m13 = false;
                if (bits[i + static_cast<size_t>(k)] != kPro16[k]) m16 = false;
            }
            found13 = m13;
            found16 = m16;
        }
        if (found13 && !found16) sectorsPerTrack_ = kSectorsPerTrack13;
    }

    path        = imgPath;
    loaded      = true;
    nibFormat   = false;
    cnib2Format = false;
    wozFormat   = true;
    twoImgFormat = false;
    twoImgHeaderRaw.clear();
    twoImgTrailerRaw.clear();
    sectorOrder = SectorOrder::Dos33;     // not meaningful for .woz
    lastError.clear();
    // The whole file: a save splices the modified tracks into these bytes.
    wozRaw = std::move(buf);
    // WOZ2: track data over the TRK table or another record's is read, never
    // written (woz2RecordOverlap, DiskImageWozFlux.cpp).
    if (!isWoz1) {
        const std::string overlap = woz2RecordOverlap(
            std::move(recordSpans), trksOff, haveFlux ? fluxChunkOff : 0);
        if (!overlap.empty()) integrity += (integrity.empty() ? "" : "; ") + overlap;
    }
    // One record for separate tracks: a write to one would change the others. Read,
    // never written. One run of neighbours is a wide track and stays writable: [B] WOZ
    // 2.1 reference, "almost 2 standard tracks wide"; The Bilestoad covers five entries.
    // [E] A run of more than nine is no track. The last entry is left out: CiderPress II
    // 0.2.0-dev1 puts track 0 there too (three of its files), where no head goes.
    constexpr int kLast = kQuarterTracks - 1;
    for (int qt = 0; qt + 4 < kLast; ++qt) {
        const auto split = [&](const auto& recs) {
            if (recs[qt] == 0 || (qt > 0 && recs[qt - 1] == recs[qt])) return false;
            int end = qt + 1;
            while (end < kLast && recs[end] == recs[qt]) ++end;
            return end - qt > 9 ||
                   std::find(&recs[std::max(end, qt + 4)], &recs[kLast], recs[qt]) != &recs[kLast];
        };
        if (!split(wozQtByteOff) && !split(wozQtFluxHeaderOff)) continue;
        integrity += std::string(integrity.empty() ? "" : "; ") + "separate tracks share one record";
        break;
    }
    // A damaged image is read, never written (see integrityWarning()).
    if (!damagedQts.empty()) {
        std::sort(damagedQts.begin(), damagedQts.end());
        damagedQts.erase(std::unique(damagedQts.begin(), damagedQts.end()),
                         damagedQts.end());
        std::string list;
        for (std::size_t i = 0; i < damagedQts.size() && i < 8; ++i) {
            char one[32];   // GCC -Wformat-truncation sizes two full ints: 26
            std::snprintf(one, sizeof(one), "%s%d.%02d", i ? ", " : "",
                          damagedQts[i] / 4, (damagedQts[i] % 4) * 25);
            list += one;
        }
        if (damagedQts.size() > 8) list += ", ...";
        if (!integrity.empty()) integrity += "; ";
        integrity += std::to_string(damagedQts.size()) +
                     " track record(s) unreadable (track " + list + ")";
    }
    integrityWarning_ = integrity;
    if (!integrityWarning_.empty()) {
        fileWriteProtected = true;
        pom2::log().warn("Disk II", imgPath + " is damaged and was mounted "
                         "write-protected: " + integrityWarning_);
    }
    pom2::log().info("Disk II",
        std::string("Loaded ") + imgPath + " (.woz "
        + (isWoz2 ? "v2" : "v1")
        + ", info_v" + std::to_string(infoVersion)
        + ", " + std::to_string(populatedWholeTracks) + " tracks"
        + (populatedSlots > populatedWholeTracks
              ? " + " + std::to_string(populatedSlots - populatedWholeTracks)
                + " quarter-track slots"
              : "")
        + (populatedFluxSlots > 0
              ? " (" + std::to_string(populatedFluxSlots) + " FLUX)"
              : "")
        + (isFileWriteProtected() ? ", file-WP" : "")
        + ")");
    return true;
}

void DiskImage::eject()
{
    loaded = false;
    nibFormat = false;
    cnib2Format = false;
    wozFormat = false;
    twoImgFormat = false;
    twoImgHeaderRaw.clear();
    twoImgTrailerRaw.clear();
    fileWriteProtected = false;
    hostReadOnly_ = detachedSession_ = false;
    integrityWarning_.clear();
    wozCompatibleHardware_ = 0;
    wozRequiredRamK_ = 0;
    fileStamp_ = {};
    mountHold_.release();
    optimalBitTiming = 32;   // WOZ2 INFO value must not leak into the next image
    path.clear();
    // Half-framed nibble / destination slot from the ejected medium must not
    // continue into the next one (see writeFlux).
    writeFraming.fill(WriteFraming{});
    for (auto& t : tracks) t.fill(0xFF);
    dirty.fill(false);
    anyDirty = false;
    invalidateAllBitStreams();
    wozRaw.clear();
    wozQtByteOff.fill(0);
    wozQtByteLen.fill(0);
    wozQtBitCount.fill(0);
    wozQtDirty.fill(false);
    wozAllocFailed_.fill(false);
    for (auto& ticks : wozQtFluxTicks) ticks.clear();
    wozQtFluxPeriodTicks.fill(0);
    wozQtFluxHeaderOff.fill(0);
    autosave_.reset();
    lineage_ = 0;
}

void DiskImage::noteBetweenTracksWrite()
{
    if (betweenTracksWrites_++ == 0)
        pom2::log().warn("Disk II",
            "a write from between two tracks (a half track) is not stored: this image format "
            "holds whole tracks only. The tracks on either side are kept; a WOZ keeps half tracks.");
}

void DiskImage::writeNibbleAt(int track, int index, uint8_t value)
{
    if (!loaded || track < 0 || track >= kTracks) return;
    if (isFileWriteProtected()) return;   // physical WP inhibits the write current
    // A WOZ's surface is `bitStream[qt]` / `wozRaw`, NOT the nibble buffer —
    // writes to one go through writeFlux. A nibble write here would dirty a
    // buffer the WOZ save never reads, and `invalidateWholeTrack` would clear
    // `bitStream[track*4]`, which `expandTrackBits` does not rebuild for a
    // WOZ: the track would vanish for the session (woz_nibble_write).
    if (wozFormat) return;
    const int n = ((index % kNibblesPerTrack) + kNibblesPerTrack) % kNibblesPerTrack;
    if (tracks[track][n] != value) {
        tracks[track][n] = value;
        dirty[track]     = true;
        anyDirty         = true;
        autosave_.noteWrite();
        invalidateWholeTrack(track);
    }
}

void DiskImage::eraseSurface()
{
    if (!loaded) return;
    if (isFileWriteProtected()) return;   // the notch inhibits the erase current
    // A WOZ keeps its surface in `bitStream`/`wozRaw`; zeroing the nibble
    // buffers would dirty a store saveDirty's WOZ branch never reads and
    // leave the medium unchanged — the same trap writeNibbleAt documents.
    if (wozFormat) return;
    // The erased tracks are NOT marked dirty: an unformatted track has no
    // sector to decode, and one refused track refuses the whole save, so
    // every eject, swap and flush. Nothing is owed to the file for them (the
    // backing file New Blank makes is zeros already): DiskImage.h.
    for (int t = 0; t < kTracks; ++t) {
        tracks[t].fill(0x00);
        invalidateWholeTrack(t);
    }
    // Or the first format would resume a nibble slot of the medium that was
    // here before (see writeFlux).
    writeFraming.fill(WriteFraming{});
}

bool DiskImage::createBlankFile(const std::string& path, std::string& error)
{
    bool exists = false;
    return pom2::writeNewDisketteFile(path, std::vector<uint8_t>(kBytesPerImage), exists, error);
}

bool DiskImage::isSurfaceBlank() const
{
    if (!loaded) return false;
    if (wozFormat) return false;          // ask its TMAP, not this buffer
    for (int t = 0; t < kTracks; ++t)
        for (uint8_t n : tracks[t])
            if (n != 0x00) return false;
    return true;
}

// ── Media snapshot (rewind) ──────────────────────────────────────────────
void DiskImage::appendMediaSnapshot(std::vector<uint8_t>& out) const
{
    out.reserve(out.size() + kMediaSnapshotBytes);
    for (int t = 0; t < kTracks; ++t)
        out.insert(out.end(), tracks[t].begin(), tracks[t].end());
    for (int t = 0; t < kTracks; ++t)
        out.push_back(static_cast<uint8_t>(dirty[t] ? 1 : 0));
}

void DiskImage::loadMediaSnapshot(const uint8_t* data, std::size_t len)
{
    if (len < kMediaSnapshotBytes) return;
    // The FILE is not rolled back with the tracks: it holds the last capture,
    // which a snapshot loaded from disk may predate. A track is owed a write
    // if the snapshot says so, if it was already, or if restoring changes it
    // (a clean track matched the file). A rewind never spans a capture.
    std::array<bool, kTracks> owed{};
    std::size_t p = 0;
    for (int t = 0; t < kTracks; ++t) {
        owed[t] = dirty[t] ||
                  std::memcmp(tracks[t].data(), data + p, kNibblesPerTrack) != 0;
        std::memcpy(tracks[t].data(), data + p, kNibblesPerTrack);
        p += kNibblesPerTrack;
    }
    anyDirty = false;
    for (int t = 0; t < kTracks; ++t) {
        dirty[t] = (data[p++] != 0) || owed[t];
        // eraseSurface's rule: an all-$00 track is unformatted surface, which
        // owes the file nothing. Dirtied by a rewind to before an INIT, it
        // would have every later save refused. A rewind never spans a
        // capture, so the file still holds what it held before the format.
        if (dirty[t] &&
            std::all_of(tracks[t].begin(), tracks[t].end(),
                        [](uint8_t b) { return b == 0; }))
            dirty[t] = false;
        if (dirty[t]) anyDirty = true;
    }
    // The medium's content moved under the autosave: a commit captured
    // before this restore must not retire the restored dirty flags.
    autosave_.noteWrite();
    // Reads re-derive the bit/flux streams from the restored nibble buffers.
    invalidateAllBitStreams();
}

// ── LSS bit-cell stream expansion ────────────────────────────────────────
//
// Why a sync $FF takes 10 cells: DiskImage.h (LSS bit-cell stream).
void DiskImage::computeCellWidths(int track, uint8_t* widths) const
{
    std::fill_n(widths, kNibblesPerTrack, uint8_t{8});
    const auto& buf = tracks[track];
    if (nibFormat) { computeNibSyncWidths(buf.data(), widths, trackNibbles(track)); return; }
    computeSyncRunWidths(buf.data(), widths, trackNibbles(track));
}

const int* DiskImage::logicalForPhysical(SectorOrder order)
{
    return order == SectorOrder::ProDOS ? kProDosLogicalForPhysical
                                        : kDos33LogicalForPhysical;
}

void DiskImage::computeSyncRunWidths(const uint8_t* buf, uint8_t* widths, int count)
{
    std::fill_n(widths, kNibblesPerTrack, uint8_t{0});   // past `count`: no slot
    std::fill_n(widths, count, uint8_t{8});
    // Circular maximal-run scan: walk once from just past a non-$FF
    // anchor; every maximal $FF run is then seen contiguously (including
    // the one wrapping the index seam), and members of runs ≥ kSyncMinRun
    // get the 10-cell width.
    int anchor = -1;
    for (int i = 0; i < count; ++i) {
        if (buf[i] != 0xFF) { anchor = i; break; }
    }
    if (anchor < 0) {               // whole track is one giant sync run
        std::fill_n(widths, count, uint8_t{10});
        return;
    }
    int runLen = 0, runBegin = 0;
    for (int k = 1; k <= count; ++k) {
        const int idx = (anchor + k) % count;
        if (buf[idx] == 0xFF) {
            if (runLen == 0) runBegin = idx;
            ++runLen;
        } else {
            if (runLen >= kSyncMinRun) {
                for (int j = 0; j < runLen; ++j)
                    widths[(runBegin + j) % count] = 10;
            }
            runLen = 0;
        }
    }
    // The walk ends back on the non-$FF anchor, so the last run (if any)
    // was flushed by the loop's else branch.
}

void DiskImage::expandTrackBits(int qt) const
{
    if (qt < 0 || qt >= kQuarterTracks) return;
    const int slot = qtSlot(qt);
    // A FLUX quarter track's cells are a projection of its ticks.
    if (wozFormat && wozQtFluxPeriodTicks[slot] != 0) {
        projectFluxTrack(slot);
        return;
    }
    // A WOZ's cells come from `loadWozBytes`; nothing here can rebuild them.
    if (wozFormat) {
        bitStreamValid[slot] = true;
        return;
    }
    auto& bits = bitStream[slot];
    bits.clear();
    bits.reserve(static_cast<size_t>(kNibblesPerTrack) * 9);

    // Non-WOZ: source from the whole-track nibble buffer that contains
    // this quarter-track position.
    const int wholeTrack = slot / 4;
    if (wholeTrack < 0 || wholeTrack >= kTracks) {
        bitStreamValid[slot] = true;     // empty
        return;
    }
    const auto& buf = tracks[wholeTrack];

    // Sync gap or in-field $FF? A short run is no sync: a 4-and-4 checksum is
    // two $FF whenever `vol ^ track ^ sector == $FF`, and data fields hold
    // 2-3 byte runs by running-XOR coincidence. Padded, they put the LSS out
    // of phase mid-field (SHAMUS on `mario.dsk` fails to boot, cc65-Chess.po
    // is cut short). `nibblizeTrack` lays gaps of 5 or more, hence
    // kSyncMinRun. writeFlux re-packs against the SAME widths.
    uint8_t widths[kNibblesPerTrack];
    computeCellWidths(wholeTrack, widths);

    const int count = trackNibbles(wholeTrack);
    for (int i = 0; i < count; ++i) {
        const uint8_t b = buf[i];
        // 8 data cells, MSB-first.
        for (int bit = 7; bit >= 0; --bit) {
            bits.push_back(static_cast<uint8_t>((b >> bit) & 1));
        }
        // Sync padding: 2 trailing zero cells for $FF in a run.
        if (widths[i] == 10) {
            bits.push_back(0);
            bits.push_back(0);
        }
    }
    bitStreamValid[slot] = true;
}

int DiskImage::trackBitLength(int qt) const
{
    if (qt < 0 || qt >= kQuarterTracks) return 0;
    const int slot = qtSlot(qt);
    if (!bitStreamValid[slot]) expandTrackBits(qt);
    return static_cast<int>(bitStream[slot].size());
}

uint8_t DiskImage::bitAt(int qt, int bitIdx) const
{
    if (qt < 0 || qt >= kQuarterTracks) return 0;
    const int slot = qtSlot(qt);
    if (!bitStreamValid[slot]) expandTrackBits(qt);
    const auto& bits = bitStream[slot];
    if (bits.empty()) return 0;
    const int n = static_cast<int>(bits.size());
    return bits[((bitIdx % n) + n) % n];
}

// ── MAME flux event view ───────────────────────────────────────────────
//
// After MAME's `floppy_image_device::cache_fill`, in LSS cycles: each "1"
// cell is one point event at its centre, a "0" cell is the absence of one.
// Cell width (WOZ INFO+39): DiskImage.h (optimalBitTiming, cellQuarters) and
// docs/dev/storage-woz.md § WOZ2 `optimal_bit_timing`.
//
// ── The 500 ns is nominal, and a BIT track runs 2.2 % fast. KNOWN. ──────
//
// Bit-cell tracks only: a FLUX track records time, and its ticks are
// converted with the true LSS cycle (DiskImage.h, fluxBusHz_). A bit
// track records cells and a NOMINAL width; 8 LSS cycles per 4 µs cell
// is a convention, and it is the cell a Disk II writes ([C] DOS 3.3 RWTS:
// a nibble every 32 cycles).
//
// MAME clocks the LSS at `1021800*2` = 2 043 600 Hz ([D]
// `a2diskiing.cpp:91 @ mame0289`, `DISKII_FDC(config, m_wozfdc, 1021800*2)`;
// `wozfdc.cpp:331-339 @ mame0289` counts cycles at
// `clock()*2` then halves), so its LSS cycle is 489.3 ns and a nominal
// 4 µs cell is 8.17 LSS cycles, not 8. POM2 derives `lssCycle` as
// `cpuCycleTotal * 2` — 2 045 454 Hz, 488.9 ns — while laying the flux
// array out at a flat 8 cycles per 4 µs cell. Net: the platter turns
// ~2.2 % fast (a revolution is 195.6 ms rather than 200; a GCR byte
// arrives every 32 CPU cycles rather than 32.7).
//
// NOT changed, deliberately (2026-09-07 audit). `lssCyclesPerCell` returns an
// INTEGER: carrying 8.17 means re-basing the whole 5.25" timeline on a finer
// unit, shared by `expandTrackFlux`, `trackPeriod`, `getNextTransition`, the
// weak-gap threshold below, `writeFlux`'s `k*8 + 1 .. k*8 + 7` cell windows
// and every angular anchor: no constant swap. It would move the byte cadence
// that every pinned disk test, the DIX/OLDSKOOL raster probes and the
// write-splice geometry are calibrated against, so it belongs with a pass
// that can re-bless the corpus hashes.
int DiskImage::lssCyclesPerCell() const
{
    // Not always a multiple of 4 (Passport.py writes 29, Prisoner 2 needs
    // 33: WozBitTiming.h): the WOZ paths use cellQuarters(); this integer
    // serves the non-WOZ write framer. Clamped to >= 1 so a degenerate INFO
    // can't divide by zero downstream.
    const int cyc = optimalBitTiming / 4;
    return cyc >= 1 ? cyc : 8;
}

void DiskImage::expandTrackFlux(int qt) const
{
    if (qt < 0 || qt >= kQuarterTracks) return;
    const int slot = qtSlot(qt);
    // A FLUX quarter track is not derived from cells: its events are the
    // surface's own, projected from 125 ns ticks.
    if (wozFormat && wozQtFluxPeriodTicks[slot] != 0) {
        projectFluxTrack(slot);
        return;
    }
    auto& flux = fluxStream[slot];
    flux.clear();
    if (!bitStreamValid[slot]) expandTrackBits(qt);
    const auto& bits = bitStream[slot];
    flux.reserve(bits.size() / 2);            // ~half the cells are 1
    // Cell i is centred at (i + 1/2) cells, in quarter cycles then floored:
    // i*8 + 4 for the standard 32, and a fractional grid for 33 (Prisoner 2).
    const int64_t q = cellQuarters();
    for (int i = 0; i < static_cast<int>(bits.size()); ++i) {
        if (bits[i]) flux.push_back(static_cast<int>((i * q + q / 2) / 4));
    }
    fluxStreamValid[slot] = true;
}

int DiskImage::trackPeriod(int qt) const
{
    if (qt >= 0 && qt < kQuarterTracks) {
        // WOZ FLUX-chunk quarter-tracks carry their true (tick-sum)
        // period; the synthetic bit-cell product below would overshoot.
        const int fluxPeriod = fluxQtPeriodLss[qtSlot(qt)];
        if (fluxPeriod > 0) return fluxPeriod;
    }
    // Rounded, so a 33-quarter track's revolution is bits × 8.25 cycles
    // (exactly bits × 8 for the standard 32).
    return static_cast<int>((int64_t(trackBitLength(qt)) * cellQuarters() + 2) / 4);
}

const std::vector<int>& DiskImage::fluxEvents(int qt) const
{
    static const std::vector<int> empty;
    if (qt < 0 || qt >= kQuarterTracks) return empty;
    const int slot = qtSlot(qt);
    if (!fluxStreamValid[slot]) expandTrackFlux(qt);
    return fluxStream[slot];
}

// nextTransitionRaw, below, follows MAME `floppy_image_device::
// get_next_transition` / `find_position`. Its contract and `revolutionStart`:
// DiskImage.h (getNextTransition).
//
// NOT equivalent on its own: MAME's `m_rev_time` is one constant, POM2's
// `track_period` is per track. The caller makes up the difference by
// re-basing the anchor on every head step (`DiskIICard::carryAngleAcrossStep`).
namespace {

// ── Weak-bit noise ───────────────────────────────────────────────────────
//
// A read channel with no flux to follow emits spurious pulses. By grade
// (long form: docs/dev/storage-disk2-surface.md § Noise: blank tracks and weak bits):
// [B] WOZ 2.1 reference, "Freaking Out Like a MC3470": while a 4-bit window
//     of the track's bits is zero, output a random bit, "roughly 30%" of
//     them 1. The ONE primary statement of a density, POM2's (`kWeakOnes`).
// [B] MC3470 data sheet: fixed gain, no AGC — the "amplifier hunts" story
//     has no support in the chip.
// [D] MAME `floppy.cpp` @ mame0289: freakout time 16 µs (:297),
//     `cache_weakness_setup` (:1158-1173), then candidates at the middle of
//     fixed 4 µs intervals, drawn on bit 0 of a hash (:1180-1200), so at
//     50 %. AppleWin Disk.cpp:1440 @ d3c98bae and Casso @ 2d899adf use 30 %.
// [A] None found; no known protection counts the ones.
// [B] And its PLACEMENT: a 4-cell window, so a 4-zero run (20 µs) is weak
//     from its 3rd zero, 12 µs after the last transition. MAME's 16 µs walk
//     never lets Decimal and Percent Word Problems frame its runs
//     differently from turn to turn. On the cell grid, off the platter's
//     drift (measured the sturdiest: same section).
//
// The zone is a pulse TRAIN for its whole length, redrawn each revolution:
// that is what makes a weak-bit protection read differently on two passes.
//
// Times in LSS cycles, taken as 500 ns (lssCyclesPerCell). A normal GCR
// surface never gets here: the widest legal run is a sync $FF's two pad
// cells, 3 cells = 24 LSS cycles at the standard 4 µs cell.
constexpr int64_t kWeakGapLss  = 36;   // 4.5 cells: a 4-zero run (20 µs) is weak
/// The walk steps one 4 µs cell at a time (8 LSS cycles), as MAME's does
/// whatever the image's optimal_bit_timing; the first candidate is the 3rd
/// zero cell, the last the second-to-last one before the next transition (the
/// reference's 4-cell window).
constexpr int64_t kWeakCellLss  = 8;   // 4 µs
constexpr int64_t kWeakFirstLss = 24;  // 12 µs: the 3rd zero

/// 30 % of 2^32: a weak cell's pulse, against the hash's upper half.
/// Source in the block above.
constexpr uint64_t kWeakOnes = 0x4CCCCCCDull;

/// After MAME's `hash32(hash32(hash32(hash32(rev) ^ 0x4242) + cache_index)
/// + interval_index)`: each input fully avalanched (SplitMix64's finaliser,
/// Steele, Lea, Flood 2014) before the next is folded in, so the draws are
/// independent — 30.0 % ones, 11.8 % clean six-interval runs, as a 30 % coin
/// gives; SSI's RDOS check needs those (CHANGELOG 2026-11-24). Deterministic
/// in (revolution, zone, interval): a rewind, or a netplay peer, re-reads the
/// same surface.
inline uint64_t splitMix(uint64_t x)
{
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

inline uint64_t weakHash(int64_t revolution, int64_t zone, int64_t interval)
{
    uint64_t h = splitMix(static_cast<uint64_t>(revolution) ^ 0x4242ull);
    h = splitMix(h ^ static_cast<uint64_t>(zone));
    return splitMix(h ^ static_cast<uint64_t>(interval));
}

}  // namespace

// [B] WOZ 2.1 reference, "Freaking Out Like a MC3470": the random buffer of
//     the weak bits "should also be used for empty tracks", 30 % ones.
int64_t DiskImage::blankTrackPulse(int64_t fromLssCycle)
{
    constexpr int64_t kHalf = kWeakCellLss / 2;
    int64_t cell = fromLssCycle <= kHalf ? 0 : (fromLssCycle - kHalf + kWeakCellLss - 1) / kWeakCellLss;
    while ((weakHash(cell, -1, 0) >> 32) >= kWeakOnes) ++cell;
    return cell * kWeakCellLss + kHalf;
}

int64_t DiskImage::nextTransitionRaw(int qt, int64_t fromLssCycle, int64_t revolutionStart,
                                     int64_t& rev, int64_t& index, int64_t& angle) const
{   // getNextTransition (DiskImageWozFlux.cpp) adds a WOZ track's speed drift.
    if (index = -1; qt < 0 || qt >= kQuarterTracks) return kFluxNever;
    const auto& flux = fluxEvents(qt);
    if (flux.empty()) return kFluxNever;
    const int period = trackPeriod(qt);
    if (period <= 0) return kFluxNever;

    // An event at angular position P sits at `revolutionStart + N*period + P`,
    // as in MAME's `find_position`. Without an anchor the angle depends on
    // the absolute controller clock.
    const bool anchored = (revolutionStart >= 0);
    const int64_t origin = anchored ? revolutionStart : int64_t{0};
    const int64_t delta  = fromLssCycle - origin;
    // Floored, so the cell offset is always in [0, period).
    int64_t fullRevs = delta / period;
    int64_t cellOff  = delta - fullRevs * period;
    if (cellOff < 0) { cellOff += period; --fullRevs; }
    const int pos = static_cast<int>(cellOff);

    // ── lower_bound, resumed from the previous answer ────────────────────
    // `idx` must end up as the true std::lower_bound(flux, pos). The cursor
    // only changes HOW it is found: the hint is verified, never trusted
    // (DiskImage.h, lbHintQt_). Pinned by diskii_lss_smoke, disk_boot_smoke.
    const size_t n = flux.size();
    const int*   f = flux.data();
    size_t idx;
    size_t hint = (qt == lbHintQt_) ? lbHintIdx_ : 0;
    if (hint > n) hint = n;                       // array may have shrunk
    if ((hint == 0 || f[hint - 1] < pos) && (hint == n || f[hint] >= pos)) {
        idx = hint;                               // hit: 2 comparisons
    } else if (hint < n && f[hint] < pos) {
        // The usual miss: the head advanced past a handful of events. A
        // bounded walk; an unbounded one loses to the binary search on a
        // long seek.
        size_t j = hint;
        const size_t stop = (n - j) < 8 ? n : j + 8;
        while (j < stop && f[j] < pos) ++j;
        // f[j-1] < pos holds by construction, so j is the lower bound as
        // soon as it stops on an event at or past `pos`.
        idx = (j < n && f[j] >= pos)
                  ? j
                  : static_cast<size_t>(
                        std::lower_bound(flux.begin(), flux.end(), pos)
                        - flux.begin());
    } else {
        // Backwards jump (revolution wrap, track step, seek): full search.
        idx = static_cast<size_t>(
            std::lower_bound(flux.begin(), flux.end(), pos) - flux.begin());
    }
    lbHintQt_  = qt;
    lbHintIdx_ = idx;

    // Angular position of the transition we are about to report, and of the
    // one before it. Both may sit in the neighbouring revolution; expressing
    // them as `pos ± period` keeps the arithmetic in cell space so the
    // common (non-weak) case costs one subtract and one compare.
    const int64_t nextPos = (idx == n) ? (int64_t{flux.front()} + period)
                                       : int64_t{f[idx]};
    const int64_t prevPos = (idx == 0) ? (int64_t{f[n - 1]} - period)
                                       : int64_t{f[idx - 1]};

    // Weak zone (block above). A pulse train for as long as the zone lasts,
    // not one blip per revolution (and none when the caller asks after it has
    // passed: measured, 2 of every 4 revolutions on a one-event track): on a
    // long unformatted stretch with flux either side, the sequencer would
    // shift zeros, `lssData` bit 7 never come up and `LDA $C08C,X / BPL -3`
    // starve (`blankTrackPulse` only covers a track with NO flux at all).
    if (nextPos - prevPos >= kWeakGapLss) {
        const int64_t base      = origin + fullRevs * period;
        const int64_t weakStart = base + prevPos + kWeakFirstLss;
        const int64_t endTime   = base + nextPos - kWeakCellLss - kWeakCellLss / 2;
        // The revolution counter (MAME's `m_revolution_count`). Not
        // `fullRevs`: `DiskIICard::lssSync` re-bases the anchor every
        // revolution, which pins it at 0, and the zone would read the same on
        // every pass. `base` is this revolution's absolute start under BOTH
        // anchoring modes.
        const int64_t revIndex = base / period;
        // One candidate a cell, on the grid, 30 % of them drawn.
        int64_t interval = (fromLssCycle < weakStart)
                             ? int64_t{0}
                             : (fromLssCycle - weakStart) / kWeakCellLss;
        for (int64_t weakTime = weakStart + interval * kWeakCellLss; weakTime <= endTime;
             weakTime += kWeakCellLss, ++interval)
            if (weakTime > fromLssCycle && (weakHash(revIndex, prevPos, interval) >> 32) < kWeakOnes)
                return weakTime;
    }
    const int64_t base = origin + fullRevs * period;
    rev   = base / period + (idx == n ? 1 : 0);
    index = static_cast<int64_t>(idx == n ? 0 : idx);
    angle = (idx == n) ? int64_t{flux.front()} : nextPos;
    return base + nextPos;
}

// Splice a window of flux into a track of NIBBLES: the transitions become
// cells on the WRITE's own clock, framed into nibbles as the read sequencer
// frames them and laid down from the nibble under the head when the burst
// began. `writeFraming[track]` carries what a flush cuts in two.
// Long form: docs/dev/storage-disk2-surface.md § Write bursts, "Framing (non-WOZ)".
//
// [D] MAME `imagedev/floppy.cpp` write_flux :1209-1243, find_position
// :1067-1089 @ mame0289 — `revolutionStart` is the read side's anchor: reduce
// by the same one, or the write lands at an angle no read will report.
void DiskImage::writeFlux(int qt, int64_t startLssCycle, int64_t endLssCycle,
                          int count, const int64_t* transitions,
                          int64_t revolutionStart)
{
    if (!loaded || qt < 0 || qt >= kQuarterTracks) return;
    if (endLssCycle <= startLssCycle) return;
    // A PHYSICALLY protected medium inhibits the write current, so the surface
    // must not change even if software ignores the $C0nD sense. The write-back
    // TOGGLE does not stop a splice here; the save honours it.
    if (isFileWriteProtected()) return;
    if (wozFormat) {   // DiskImageWozFlux.cpp: a FLUX track, or a bit-cell one
        if (wozQtFluxPeriodTicks[qt] != 0)
            writeWozFlux(qt, startLssCycle, endLssCycle, count, transitions, revolutionStart);
        else
            writeWozBits(qt, startLssCycle, endLssCycle, count, transitions, revolutionStart);
        return;
    }
    // Non-WOZ: write-back lands on the whole track under the head.
    // Quarter-track sub-positions on standard .dsk/.do/.po share their
    // nibble buffer with the parent whole track (`qtSlot` alias).
    if (betweenTracks(qt)) { noteBetweenTracksWrite(); return; }   // replaces neither
    const int track = wholeTrackOf(qt);
    if (track < 0 || track >= kTracks) return;

    const int period = trackPeriod(qt);
    if (period <= 0) return;

    // Cell width in LSS cycles — same accessor as the read/WOZ paths so
    // the two stay consistent (non-WOZ images keep the 32-default → 8).
    const int cyc = lssCyclesPerCell();

    // The cell grid is the WRITE's own clock: one cell every `cyc` LSS cycles
    // since write mode came on, so a burst's transitions are exact multiples
    // of `cyc` apart. Quantised against the revolution anchor they would sit
    // at an arbitrary sub-cell phase and two could round into the SAME cell,
    // losing a bit. The anchor only says WHERE the burst starts, once, below.
    WriteFraming& fr = writeFraming[track];
    const bool continues = (fr.nextCycle == startLssCycle && fr.nibbleIdx >= 0);
    // A burst that re-arms within a few nibble-times of the last one is the
    // SAME pass of the head over the surface — DOS 3.3's format loop drops
    // Q7 for ~50 CPU cycles between a sector's address field and its data
    // field. Re-deriving the angle there walks a `computeCellWidths` map the
    // burst that just ended rewrote (data nibbles became 10-cell sync $FFs),
    // and the head would jump backwards by ~2 nibbles. Step the nibble cursor
    // by the nibble-times that elapsed instead.
    const bool resumes = !continues && fr.nibbleIdx >= 0
        && startLssCycle > fr.nextCycle
        && (startLssCycle - fr.nextCycle) <= 8 * 8 * cyc;   // <= 8 nibbles
    if (!continues) fr.origin = startLssCycle;
    // One endless burst (a guest held in write-load mode) would grow its cell
    // indices past the 2^24 a session load accepts, then past an int. Every
    // index is relative to the origin: moving it by whole cells changes
    // nothing.
    if (continues && (startLssCycle - fr.origin) / cyc > (int64_t{1} << 20)) {
        const int64_t shift = (startLssCycle - fr.origin) / cyc;
        fr.origin += shift * cyc;
        fr.nextCell -= static_cast<int>(shift);
        if (fr.heldValid) fr.heldCell -= static_cast<int>(shift);
    }

    const int64_t firstCell64 = (startLssCycle - fr.origin) / cyc;
    const int64_t lastCell64  = (endLssCycle - fr.origin + cyc - 1) / cyc;
    if (lastCell64 <= firstCell64) return;
    const int firstCell = static_cast<int>(firstCell64);
    const int lastCell  = static_cast<int>(lastCell64);

    // Angular position of the burst start, used only to pick the nibble the
    // head is over when a NEW burst begins (MAME `find_position`).
    const int64_t anchorOrigin = (revolutionStart >= 0) ? revolutionStart
                                                        : int64_t{0};
    const int64_t startMod =
        (((startLssCycle - anchorOrigin) % period) + period) % period;

    // One bit per cell of this window, off the write clock.
    std::vector<bool> newBits(static_cast<size_t>(lastCell - firstCell), false);
    for (int i = 0; i < count; ++i) {
        const int64_t cell = (transitions[i] - fr.origin) / cyc - firstCell64;
        if (cell >= 0 && cell < static_cast<int64_t>(newBits.size())) {
            newBits[static_cast<size_t>(cell)] = true;
        }
    }

    // FRAME the written cells as the read sequencer does: skip 0-cells until a
    // 1, then that 1 plus the next seven cells are the nibble (the two 0-cells
    // trailing a sync $FF are skipped, which is what makes them sync).
    // Do NOT align them to the nibble grid of the track that was there: DOS
    // lays its own sync run down (a 40-cycle write loop = a 10-cell $FF), so
    // the grids disagree from the first sync byte on, though rewriting a track
    // with its own contents hides it. The accumulator lives in `writeFraming`
    // because DiskIICard flushes every ~30 transitions, mid-nibble.
    // [D] MAME stores flux natively (`imagedev/floppy.cpp` write_flux
    // :1209-1243 @ mame0289) and needs no such step.
    auto& buf = tracks[track];
    const int slots = trackNibbles(track);

    // A window that doesn't continue the previous one starts a new burst:
    // re-anchor on the nibble the head is over — that lookup is ANGULAR, so
    // it uses the revolution-relative cell index, not the write-clock one.
    if (resumes) {
        const int64_t gapCells = (startLssCycle - fr.nextCycle) / cyc;
        fr.nibbleIdx = static_cast<int>(
            (fr.nibbleIdx + gapCells / 8) % slots);
        fr.acc = 0; fr.accBits = 0; fr.nextCell = firstCell; fr.heldValid = false;
    } else if (!continues) {
        const int angularCell = static_cast<int>(startMod / cyc);
        uint8_t cellWidth[kNibblesPerTrack];
        computeCellWidths(track, cellWidth);
        int cellStart = 0;
        int anchor    = 0;
        for (int n = 0; n < slots; ++n) {
            if (angularCell < cellStart + cellWidth[n]) {
                // Mid-nibble splice: the straddled nibble keeps its old value
                // (a real write splice leaves that stub) and the new stream
                // goes into the following slot; anchoring ON it would put the
                // whole write one slot early.
                anchor = (cellStart == angularCell) ? n : n + 1;
                break;
            }
            cellStart += cellWidth[n];
        }
        fr.nibbleIdx  = anchor % slots;
        fr.turnStart  = fr.nibbleIdx;
        fr.turnBegan  = startLssCycle;
        fr.acc        = 0;
        fr.accBits    = 0;
        fr.nextCell   = firstCell;
        fr.heldValid  = false;
    }

    // The held cell from the previous flush is this window's first cell —
    // merge the bit it carried, then frame it normally.
    if (fr.heldValid && fr.heldCell == firstCell && fr.heldBit && !newBits.empty())
        newBits[0] = true;
    fr.heldValid = false;

    // Frame only cells this burst hasn't consumed yet. Cells count on the
    // write's own clock from `origin`, so a continuing window starts at
    // `nextCell` (its first cell, or the one after when the last flush ended
    // on a cell boundary); a `nextCell` outside the window — a state restored
    // from elsewhere — re-syncs on the window's first cell.
    int from = firstCell;
    if (continues && fr.nextCell >= firstCell && fr.nextCell <= lastCell)
        from = fr.nextCell;
    int to = lastCell;                       // exclusive
    // Partial-cell test on the WRITE-CLOCK grid, as firstCell / lastCell. The
    // revolution anchor's phase agrees with it only by luck (latched at
    // motor-on, the origin at Q7-on): tested there, a COMPLETE cell would be
    // held back and lost at the next flush seam.
    if (((endLssCycle - fr.origin) % cyc) != 0 && to > from) {
        --to;
        fr.heldValid = true;
        fr.heldCell  = to;
        fr.heldBit   = newBits[static_cast<size_t>(to - firstCell)];
    }

    static const bool kTraceWf = std::getenv("POM2_TRACE_WRITEFLUX") != nullptr;
    const int anchorDbg = fr.nibbleIdx;
    bool changed = false;
    for (int c = from; c < to; ++c) {
        const bool bit = newBits[static_cast<size_t>(c - firstCell)];
        if (fr.accBits == 0) {
            if (!bit) continue;            // still in the sync gap
            fr.acc     = 1;                // leading 1 — ends up as bit 7
            fr.accBits = 1;
            continue;
        }
        fr.acc = static_cast<uint8_t>((fr.acc << 1) | (bit ? 1 : 0));
        if (++fr.accBits == 8) {
            if (buf[fr.nibbleIdx] != fr.acc) {
                buf[fr.nibbleIdx] = fr.acc;
                changed = true;
            }
            fr.nibbleIdx = (fr.nibbleIdx + 1) % slots;
            fr.acc       = 0;
            fr.accBits   = 0;
        }
    }
    if (nibFormat && slots == kNibblesPerTrack && fr.turnStart >= 0 &&
        endLssCycle - fr.turnBegan >= kTurnLssCycles) {
        fr.nibbleIdx = cutToOneTurn(track, fr.turnStart, fr.nibbleIdx);
        fr.turnStart = -1;
    }
    fr.nextCell  = to;
    fr.nextCycle = endLssCycle;
    // And at the END: ONE long window (Q7 held with no reversal for a minute)
    // also takes nextCell past what a session load accepts. Same shift.
    if (fr.nextCell > (1 << 20)) {
        const int shift = fr.nextCell;
        fr.origin += int64_t{shift} * cyc;
        fr.nextCell = 0;
        if (fr.heldValid) fr.heldCell -= shift;
    }
    if (kTraceWf) {
        std::fprintf(stderr,
            "[WF] t%02d %s per=%d rev=%lld mod=%lld start=%lld end=%lld n=%d "
            "cells[%d,%d) anchor=%d -> nib=%d accBits=%d\n",
            track, continues ? "cont" : (resumes ? "res " : "NEW "),
            period, static_cast<long long>(revolutionStart),
            static_cast<long long>(startMod),
            (long long)startLssCycle, (long long)endLssCycle, count,
            from, to, anchorDbg, fr.nibbleIdx, fr.accBits);
    }
    if (changed) {
        dirty[track]    = true;
        anyDirty        = true;
        autosave_.noteWrite();
        invalidateWholeTrack(track);
    }
}

void DiskImage::nibblizeTrack(int track, const uint8_t* sectors, uint8_t volume,
                              const int* logicalForPhysical)
{
    auto& buf = tracks[track];
    buf.fill(0x00);              // past the turn: no slot
    std::fill_n(buf.begin(), kSectorTrackNibbles, uint8_t{0xFF});   // the unwritten tail: sync
    uint8_t* dst = buf.data();

    for (int physical = 0; physical < kSectorsPerTrack; ++physical) {
        // Gap 3, before each sector. [B] Beneath Apple DOS pp. 3-10, 3-11: 14 to 24 sync bytes;
        // five are enough to lock.
        for (int i = 0; i < 14; ++i) *dst++ = 0xFF;

        writeAddressField(dst, volume, static_cast<uint8_t>(track),
                          static_cast<uint8_t>(physical));

        for (int i = 0; i < 5; ++i) *dst++ = 0xFF;

        const int logical = logicalForPhysical[physical];
        writeDataField(dst, sectors + logical * kSectorBytes);
    }
}

void DiskImage::writeAddressField(uint8_t*& dst, uint8_t volume,
                                  uint8_t track, uint8_t sector)
{
    *dst++ = 0xD5; *dst++ = 0xAA; *dst++ = 0x96;
    write4and4(dst, volume);
    write4and4(dst, track);
    write4and4(dst, sector);
    write4and4(dst, static_cast<uint8_t>(volume ^ track ^ sector));
    *dst++ = 0xDE; *dst++ = 0xAA; *dst++ = 0xEB;
}

// ── 13-sector (5-and-3) encoder — DOS 3.1/3.2/3.2.1 ──────────────────────
// Data encoding as [D] MAME src/lib/formats/ap2_dsk.cpp a2_13sect_format::load
// (:306-376 @ mame0289). The gaps are POM2's own: MAME lays 40 + 11 nine-bit
// sync bytes (:329-344), POM2 14 + 5 ten-cell $FF (kSectorTrackNibbles13).

void DiskImage::nibblizeTrack13(int track, const uint8_t* sectors, uint8_t volume)
{
    auto& buf = tracks[track];
    buf.fill(0x00);              // past the turn: no slot
    std::fill_n(buf.begin(), kSectorTrackNibbles13, uint8_t{0xFF});   // the unwritten tail: sync
    uint8_t* dst = buf.data();

    // Physical position i holds sector S = (i*10)%13: [C] DOS 3.2 INIT,
    // $BF61-$BF6E (DOS32STD.d13, SHA-256 c45bb52f, file offset $95F), adds 10
    // modulo 13 from sector 0. The address field AND the file data are both
    // indexed by S. ~450 nibbles/sector × 13 = ~5850, fits kNibblesPerTrack.
    for (int i = 0; i < kSectorsPerTrack13; ++i) {
        const int s = (i * 10) % kSectorsPerTrack13;
        for (int k = 0; k < 14; ++k) *dst++ = 0xFF;   // sync gap
        writeAddressField13(dst, volume, static_cast<uint8_t>(track),
                            static_cast<uint8_t>(s));
        for (int k = 0; k < 5; ++k) *dst++ = 0xFF;
        writeDataField13(dst, sectors + s * kSectorBytes);
    }
}

void DiskImage::writeAddressField13(uint8_t*& dst, uint8_t volume,
                                    uint8_t track, uint8_t sector)
{
    *dst++ = 0xD5; *dst++ = 0xAA; *dst++ = 0xB5;   // 13-sector addr prologue
    write4and4(dst, volume);
    write4and4(dst, track);
    write4and4(dst, sector);
    write4and4(dst, static_cast<uint8_t>(volume ^ track ^ sector));
    *dst++ = 0xDE; *dst++ = 0xAA; *dst++ = 0xEB;
}

void DiskImage::writeDataField13(uint8_t*& dst, const uint8_t* src)
{
    *dst++ = 0xD5; *dst++ = 0xAA; *dst++ = 0xAD;   // data prologue

    uint8_t pval = 0;
    auto wr = [&](uint8_t nval) {
        nval &= 0x1F;
        *dst++ = kTranslate5[(pval ^ nval) & 0x1F];   // running-XOR through translate5
        pval = nval;
    };
    // 5-and-3 stream ([D] MAME ap2_dsk.cpp:358-372 @ mame0289): 154 "low" then 256 "high".
    wr(static_cast<uint8_t>(src[255] & 7));
    for (int k = 2; k >= 0; --k)
        for (int j = 0; j < 51; ++j)
            wr(static_cast<uint8_t>(
                  ((src[j * 5 + k] & 7) << 2)
                | (((src[j * 5 + 3] >> (2 - k)) & 1) << 1)
                |  ((src[j * 5 + 4] >> (2 - k)) & 1)));
    for (int k = 0; k < 5; ++k)
        for (int j = 50; j >= 0; --j)
            wr(static_cast<uint8_t>(src[j * 5 + k] >> 3));
    wr(static_cast<uint8_t>(src[255] >> 3));
    *dst++ = kTranslate5[pval & 0x1F];             // checksum nibble

    *dst++ = 0xDE; *dst++ = 0xAA; *dst++ = 0xEB;   // data epilogue
}

// ── Decoder ─────────────────────────────────────────────────────────────

bool DiskImage::decodeNibbles(const TrackBuffer& buf, int expectedTrack,
                              uint8_t outSectors[kSectorsPerTrack][kSectorBytes],
                              uint32_t* decodedMask)
{
    bool decodedAny = false;
    if (decodedMask) *decodedMask = 0;

    // Wrap-around scan: walk 2× the track length so a sector that
    // straddles the buffer end can be matched. Index modulo'd into buf.
    const int count = surfaceNibbles(buf, false);
    auto at = [&](int i) -> uint8_t {
        return buf[static_cast<std::size_t>(((i % count) + count) % count)];
    };

    int curSector = -1;
    for (int i = 0; i < 2 * count; ++i) {
        // Address-field prologue: D5 AA 96.
        if (at(i) == 0xD5 && at(i + 1) == 0xAA && at(i + 2) == 0x96) {
            // 4-and-4 fields: vol, trk, sec, chk (8 nibbles).
            uint8_t addr[4];
            for (int k = 0; k < 4; ++k) {
                uint8_t pair[2] = { at(i + 3 + k * 2), at(i + 4 + k * 2) };
                addr[k] = decode4and4(pair);
            }
            // Route on the header only when it checks out (RWTS does; Beneath
            // Apple DOS: chk = vol ^ trk ^ sec) and names the physical track
            // being saved: ONE bad nibble in a sector number would otherwise
            // write the data field over another sector of the image. Skipped,
            // the sector stays out of the mask and the save refuses the track
            // (DiskImage_WriteBack.cpp, rule 2). The DE AA epilogue is
            // deliberately NOT checked: some .nib dumps carry non-standard
            // ones that decode fine.
            if (static_cast<uint8_t>(addr[0] ^ addr[1] ^ addr[2]) != addr[3] ||
                addr[1] != expectedTrack) {
                curSector = -1;
                i += 13;
                continue;
            }
            curSector = addr[2];
            // Skip past the address field (3 + 8 + 3 epilogue = 14).
            i += 13;
            continue;
        }
        // Data-field prologue: D5 AA AD.
        if (at(i) == 0xD5 && at(i + 1) == 0xAA && at(i + 2) == 0xAD &&
            curSector >= 0 && curSector < kSectorsPerTrack) {
            // 86 secondary nibbles + 256 primary nibbles + 1 checksum.
            const int dataStart = i + 3;
            uint8_t low2[86];
            uint8_t high6[256];
            uint8_t prev = 0;
            bool ok = true;
            // The encoder writes low2_enc[85..0] with low2_enc[85-i] =
            // src[i]'s packed low2: in stream order, nibble j is src[j]'s.
            for (int j = 0; j < 86; ++j) {
                const uint8_t disk = at(dataStart + j);
                const uint8_t v6   = kGcrInverse[disk];
                if (v6 == 0xFF) { ok = false; break; }
                const uint8_t cur  = static_cast<uint8_t>(prev ^ v6);
                low2[j] = cur;
                prev = cur;
            }
            if (ok) {
                for (int j = 0; j < 256; ++j) {
                    const uint8_t disk = at(dataStart + 86 + j);
                    const uint8_t v6   = kGcrInverse[disk];
                    if (v6 == 0xFF) { ok = false; break; }
                    const uint8_t cur  = static_cast<uint8_t>(prev ^ v6);
                    high6[j] = cur;
                    prev = cur;
                }
            }
            if (ok) {
                // Checksum nibble must XOR to 0 with the running prev.
                const uint8_t chk = kGcrInverse[at(dataStart + 86 + 256)];
                if (chk == 0xFF || (prev ^ chk) != 0) ok = false;
            }
            if (ok) {
                // Recombine: byte[i] = (high6[i] << 2) | low2 bits for slot i.
                for (int b = 0; b < 256; ++b) {
                    const int slot = b % 86;
                    const uint8_t low2pack = low2[slot];
                    uint8_t lo;
                    if (b < 86)        lo = rev2(static_cast<uint8_t>( low2pack       & 3));
                    else if (b < 172)  lo = rev2(static_cast<uint8_t>((low2pack >> 2) & 3));
                    else                lo = rev2(static_cast<uint8_t>((low2pack >> 4) & 3));
                    outSectors[curSector][b] = static_cast<uint8_t>((high6[b] << 2) | lo);
                }
                decodedAny = true;
                if (decodedMask) *decodedMask |= 1u << curSector;
            }
            // Past the data field (3 + 343 + 3 epilogue = 349) — a field that
            // decoded. One that did not is only a prologue: a stale one left
            // in a gap may have a whole sector within the next 349 nibbles.
            i += ok ? 348 : 2;
            curSector = -1;
            continue;
        }
    }
    return decodedAny;
}

bool DiskImage::decodeNibbles13(const TrackBuffer& buf, int expectedTrack,
                                uint8_t outSectors[kSectorsPerTrack13][kSectorBytes],
                                uint32_t* decodedMask, bool rdosMarks, bool blankAsZeros)
{
    bool decodedAny = false;
    if (decodedMask) *decodedMask = 0;
    const int count = surfaceNibbles(buf, true);
    auto at = [&](int i) -> uint8_t {
        return buf[static_cast<std::size_t>(((i % count) + count) % count)];
    };

    int curSector = -1;
    for (int i = 0; i < 2 * count; ++i) {
        // 13-sector address prologue: D5 AA B5.
        if (at(i + 1) == 0xAA && ((at(i) == 0xD5 && at(i + 2) == 0xB5) ||
            (rdosMarks && at(i) == 0xD4 && at(i + 2) == 0xB7))) {
            uint8_t addr[4];
            for (int k = 0; k < 4; ++k) {
                uint8_t pair[2] = { at(i + 3 + k * 2), at(i + 4 + k * 2) };
                addr[k] = decode4and4(pair);
            }
            // Same checksum and track gates as the 16-sector decoder
            // (writeAddressField13 writes volume ^ track ^ sector too): an
            // invalid header must not route data into the wrong file sector.
            if (static_cast<uint8_t>(addr[0] ^ addr[1] ^ addr[2]) != addr[3] ||
                addr[1] != expectedTrack) {
                curSector = -1;
                i += 13;
                continue;
            }
            curSector = addr[2];
            // A sector DOS 3.2 has formatted and never written carries no data
            // field at all: [C] DOS 3.2.1 $BF3C-$BF56 lays 2 x $AD bytes of $FF
            // there, and reading it is an I/O ERROR until a program writes it.
            // Nothing is lost when a sector image stores it as zeros, and a
            // .d13 formatted by INIT can be saved. A
            // damaged field is never taken for one: its nibbles are not $FF.
            int blank = 0;
            while (blankAsZeros && blank < 340 && at(i + 14 + blank) == 0xFF) ++blank;
            if (blank == 340 && curSector < kSectorsPerTrack13) {
                std::memset(outSectors[curSector], 0, kSectorBytes);
                decodedAny = true;
                if (decodedMask) *decodedMask |= 1u << curSector;
            }
            i += 13;                       // 3 + 8 + 3 epilogue - 1
            continue;
        }
        // Data prologue: D5 AA AD.
        if (at(i) == 0xD5 && at(i + 1) == 0xAA && at(i + 2) == 0xAD &&
            curSector >= 0 && curSector < kSectorsPerTrack13) {
            const int d = i + 3;
            // 411 nibbles = 410 data (154 low + 256 high) + 1 checksum.
            // Running-XOR inverse of writeDataField13's `wr`: nv[n] = nval.
            uint8_t nv[410];
            uint8_t prev = 0;
            bool ok = true;
            for (int n = 0; n < 410; ++n) {
                const uint8_t v = kUntranslate5[at(d + n)];
                if (v == 0xFF) { ok = false; break; }
                const uint8_t cur = static_cast<uint8_t>(prev ^ v);
                nv[n] = cur;
                prev  = cur;
            }
            if (ok) {
                const uint8_t chk = kUntranslate5[at(d + 410)];
                if (chk == 0xFF || chk != prev) ok = false;   // checksum
            }
            if (ok) {
                // Inverse of writeDataField13. Stream layout:
                //   nv[0]                        = src[255] & 7
                //   nv[1 + (2-k)*51 + j], k=2..0 = low triple for (k,j)
                //   nv[154 + k*51 + (50-j)] k0..4= src[j*5+k] >> 3
                //   nv[409]                      = src[255] >> 3
                uint8_t* out = outSectors[curSector];
                auto tri = [&](int k, int j) { return nv[1 + (2 - k) * 51 + j]; };
                auto hi  = [&](int k, int j) { return nv[154 + k * 51 + (50 - j)]; };
                for (int j = 0; j <= 50; ++j) {
                    for (int k = 0; k < 3; ++k)
                        out[j*5+k] = static_cast<uint8_t>(
                            (hi(k, j) << 3) | ((tri(k, j) >> 2) & 7));
                    const uint8_t t0 = tri(0, j), t1 = tri(1, j), t2 = tri(2, j);
                    out[j*5+3] = static_cast<uint8_t>((hi(3, j) << 3) |
                        ((((t0 >> 1) & 1) << 2) | (((t1 >> 1) & 1) << 1) | ((t2 >> 1) & 1)));
                    out[j*5+4] = static_cast<uint8_t>((hi(4, j) << 3) |
                        (((t0 & 1) << 2) | ((t1 & 1) << 1) | (t2 & 1)));
                }
                out[255] = static_cast<uint8_t>((nv[409] << 3) | (nv[0] & 7));
                decodedAny = true;
                if (decodedMask) *decodedMask |= 1u << curSector;
            }
            // Past prologue + data + epilogue if it decoded, else past the
            // prologue only (as decodeNibbles).
            i += ok ? 3 + 411 + 3 - 1 : 2;
            curSector = -1;
            continue;
        }
    }
    return decodedAny;
}

// The file work of a write-back — `commitWriteBack`, the atomic replace, the
// sector decode and its refusal, the WOZ fallback — is DiskImage_WriteBack.cpp.

namespace {

/// The WOZ counterpart of `reportUndecodable`: dirty quarter-tracks whose bit
/// stream has no slot to go back into. Failing keeps the guest's writes in
/// memory for a retry.
bool reportUnsplicableWoz(const std::vector<int>& qts, std::string& lastError)
{
    std::string list;
    for (std::size_t i = 0; i < qts.size(); ++i) {
        if (i) list += ", ";
        list += std::to_string(qts[i] / 4);
        switch (qts[i] % 4) {
            case 1: list += ".25"; break;
            case 2: list += ".5";  break;
            case 3: list += ".75"; break;
            default: break;
        }
    }
    lastError = "track " + list + " was modified but has no writable slot in "
                "this WOZ's TRKS table, so its bit cells cannot be written "
                "back. Nothing was saved and the changes are kept in memory; "
                "retry (a quit keeps the disk as the guest left it in a `.guest-` copy beside the image).";
    pom2::log().warn("Disk II", "Save refused — " + lastError);
    return false;
}

}  // namespace

bool DiskImage::saveDirty()
{
    if (detachedSession_ || !loaded || !anyDirty || !writeBackEnabled || fileWriteProtected) {
        return true;   // nothing to save, save disabled, or header WP — no error
    }
    // Composed from the two-phase pair so there is ONE copy of the write
    // logic (same shape as `Disk35Image::saveDirty`). The phases are simply
    // not separated in time here.
    PendingWriteBack pending;
    if (!takeWriteBack(pending)) return false;
    if (!pending.valid) return true;
    std::string error, divertedTo;
    if (!commitWriteBack(std::move(pending), error, &divertedTo)) {
        lastError = error;
        return false;
    }
    autosave_.noteDiversion(divertedTo);
    dirty.fill(false);
    wozQtDirty.fill(false);
    anyDirty = false;
    return true;
}

bool DiskImage::takeWriteBack(PendingWriteBack& out)
{
    out = PendingWriteBack{};
    if (detachedSession_ || !loaded || !anyDirty || !writeBackEnabled || fileWriteProtected)
        return true;

    // .woz: splice each dirty quarter-track's bit cells back into wozRaw
    // at the offset captured at load time; the whole file is the payload.
    if (wozFormat) {
        if (wozRaw.size() < 12) {
            lastError = "WOZ raw buffer missing (load did not populate)";
            return false;
        }
        // A dirty quarter-track with no usable slot in `wozRaw` — no TRKS
        // entry captured at load, an empty bit stream, or a slot that runs
        // past the buffer — cannot be spliced back. Refuse the WHOLE save:
        // skipping it would clear the dirty flag and drop the guest's writes
        // silently. Same rule as `reportUndecodable` for the sector formats.
        // Checked BEFORE any splice, so a refusal leaves `wozRaw` untouched.
        std::vector<int> unsplicable;
        for (int qt = 0; qt < kQuarterTracks; ++qt) {
            if (!wozQtDirty[qt] || wozQtFluxPeriodTicks[qt] != 0) continue;
            const size_t bitCnt = wozQtBitCount[qt];
            if (wozQtByteLen[qt] == 0 || bitCnt == 0 ||
                bitStream[qt].size() < bitCnt ||
                wozQtByteOff[qt] + (bitCnt + 7) / 8 > wozRaw.size()) {
                unsplicable.push_back(qt);
            }
        }
        if (!unsplicable.empty())
            return reportUnsplicableWoz(unsplicable, lastError);

        if (!applyWozFluxWriteBack()) return false;

        int dirtyQts = 0;
        for (int qt = 0; qt < kQuarterTracks; ++qt) {
            if (!wozQtDirty[qt]) continue;
            if (wozQtFluxPeriodTicks[qt] != 0) { ++dirtyQts; continue; }
            const size_t byteOff = wozQtByteOff[qt];
            const size_t bitCnt  = wozQtBitCount[qt];
            const auto&  bits    = bitStream[qt];
            // MSB-first, as loadWozBytes unpacks. The bits past bitCount and
            // the rest of the slot keep their original value (Applesauce
            // zero-pads them), so a track rewritten as it was stays
            // byte-identical.
            for (size_t b = 0; b < bitCnt; ++b) {
                const size_t byteIdx   = b / 8;
                const int    bitInByte = 7 - static_cast<int>(b % 8);
                uint8_t&     dst       = wozRaw[byteOff + byteIdx];
                const uint8_t mask     = static_cast<uint8_t>(1u << bitInByte);
                if (bits[b]) dst |=  mask;
                else         dst &= static_cast<uint8_t>(~mask);
            }
            ++dirtyQts;
        }
        // The header CRC no longer describes these bytes. It is zeroed here
        // ("not computed") and recomputed at commit time, off the lock, over
        // the payload that reaches the file (`wozCrc`).
        wozRaw[ 8] = 0; wozRaw[ 9] = 0; wozRaw[10] = 0; wozRaw[11] = 0;
        out.kind    = PendingWriteBack::Kind::Whole;
        out.payload = wozRaw;
        out.wozCrc  = true;
        out.summary = "Saved " + std::to_string(dirtyQts) +
                      " modified quarter-track(s) to " + path + " (.woz)";
    } else if (nibFormat) {
        // .nib: the raw nibble buffers verbatim. Of a CNib2 track only the
        // first 6384 nibbles go back: 6384..6655 (~4 % of the track) have
        // nowhere to go. $FF there is the load pad, or sync, and loses
        // nothing; anything else is a loss, and refuses the save.
        if (cnib2Format) {
            std::vector<int> lossy;
            for (int t = 0; t < kTracks; ++t) {
                if (!dirty[t]) continue;
                for (std::size_t k = 6384; k < static_cast<std::size_t>(kNibblesPerTrack); ++k) {
                    // $00: a track cut to one turn, shorter than 6384
                    if (tracks[t][k] != 0xFF && tracks[t][k] != 0x00) { lossy.push_back(t); break; }
                }
            }
            if (!lossy.empty()) {
                std::string list;
                for (std::size_t i = 0; i < lossy.size(); ++i) {
                    if (i) list += ", ";
                    list += std::to_string(lossy[i]);
                }
                lastError = "track " + list + " carries data past nibble 6384, "
                            "which this image's CNib2 6384-per-track layout has "
                            "nowhere to store. Nothing was saved and the changes "
                            "are kept in memory; convert the image to a full "
                            "6656-per-track .nib or to WOZ to keep writing to it.";
                pom2::log().warn("Disk II", "Save refused — " + lastError);
                return false;
            }
        }
        const std::size_t bytesPerTrack =
            cnib2Format ? static_cast<std::size_t>(6384)
                        : static_cast<std::size_t>(kNibblesPerTrack);
        out.kind = PendingWriteBack::Kind::Whole;
        out.payload.reserve(bytesPerTrack * kTracks);
        for (int t = 0; t < kTracks; ++t)
            out.payload.insert(out.payload.end(), tracks[t].begin(),
                               tracks[t].begin() + static_cast<std::ptrdiff_t>(bytesPerTrack));
        out.summary = std::string("Saved (.nib") +
                      (cnib2Format ? " CNib2 6384/track" : "") +
                      (twoImgFormat ? ", 2IMG-wrapped" : "") + "): " + path;
    } else {
        // Sector formats: the dirty tracks' nibbles, decoded at commit time.
        out.kind  = is13Sector() ? PendingWriteBack::Kind::Sectors13
                                 : PendingWriteBack::Kind::Sectors16;
        out.order = sectorOrder;
        for (int t = 0; t < kTracks; ++t) {
            if (!dirty[t]) continue;
            out.trackNumbers.push_back(t);
            out.trackNibbles.push_back(tracks[t]);
        }
        out.surface.assign(tracks.begin(), tracks.end());
        out.summary = " modified track(s) to " + path +
                      (is13Sector() ? std::string(" (13-sector)")
                       : twoImgFormat ? std::string(" (2IMG envelope preserved)")
                                      : std::string());
    }
    // Wrapper envelope (2IMG / MacBinary) captured at load: re-emitted around
    // the payload so the file stays what it was.
    if (twoImgFormat) {
        out.header  = twoImgHeaderRaw;
        out.trailer = twoImgTrailerRaw;
        if (!out.payload.empty()) refitMacBinaryEnvelope(out.header, out.trailer, out.payload.size());
    }
    out.valid = true;
    out.seq   = pom2::nextMediaCaptureSeq();
    if (lineage_ == 0) lineage_ = pom2::nextMediaCaptureSeq();
    out.lineage = lineage_;
    out.path  = path;
    out.mounted = fileStamp_;
    out.holder  = autosave_.holdToken();
    // The point of no return for the rewind ring. Nibble writes do not bump
    // the media epoch (the ring captures them), but this payload is bound for
    // the FILE, and a rewind across it would leave a file of two timelines (a
    // ProDOS volume cross-links that way). Bumped at capture, so no scrub can
    // reach back past it meanwhile.
    pom2::noteMediaWrite();
    return true;
}

pom2::MediumPersistence DiskImage::persistence() const
{
    pom2::MediumPersistence p;
    p.loaded  = loaded;
    p.pending = loaded && anyDirty;
    p.path    = path;
    autosave_.describe(p, loaded, anyDirty,
                       writeBackEnabled && !fileWriteProtected && !detachedSession_);
    if (detachedSession_) p.state = "session";
    return p;
}

// ────────────────────────────────────────────────────────────────────────

void DiskImage::writeDataField(uint8_t*& dst, const uint8_t* src)
{
    *dst++ = 0xD5; *dst++ = 0xAA; *dst++ = 0xAD;

    // Split the 256 input bytes into the 6-and-2 buffers. high6 holds
    // the top 6 bits in normal order; low2[i] packs the low 2 bits of
    // src[i], src[i+86], src[i+172] into one nibble (bit-pair-swapped).
    uint8_t high6[256];
    uint8_t low2[86];
    for (int i = 0; i < 256; ++i) high6[i] = static_cast<uint8_t>(src[i] >> 2);
    // Index reversal: the boot PROM fills $0300+X downwards (disk nibble 0 →
    // $0300+85), so its combine pass takes byte[i]'s low-2 bits from
    // low2[85 - i mod 86], NOT low2[i mod 86].
    for (int i = 0; i < 86; ++i) {
        uint8_t v = rev2(src[i] & 3);
        if (i + 86  < 256) v |= static_cast<uint8_t>(rev2(src[i + 86]  & 3) << 2);
        if (i + 172 < 256) v |= static_cast<uint8_t>(rev2(src[i + 172] & 3) << 4);
        low2[85 - i] = v;
    }

    // Stream out: low2 in REVERSE order (85→0), then high6 normally
    // (0→255), running an XOR checksum the whole way. Each nibble is
    // translated through kGcrTable on its way to the disk surface.
    uint8_t prev = 0;
    for (int j = 85; j >= 0; --j) {
        uint8_t cur = low2[j];
        *dst++ = kGcrTable[(prev ^ cur) & 0x3F];
        prev = cur;
    }
    for (int i = 0; i < 256; ++i) {
        uint8_t cur = high6[i];
        *dst++ = kGcrTable[(prev ^ cur) & 0x3F];
        prev = cur;
    }
    *dst++ = kGcrTable[prev & 0x3F];   // final XOR checksum nibble

    *dst++ = 0xDE; *dst++ = 0xAA; *dst++ = 0xEB;
}

// Read a 2IMG envelope's payload length (header bytes 28-31, little-endian),
// if the magic is there and the declared window fits the file; else nullopt,
// and the caller falls back to size heuristics. Mirrors the header parse in
// Block512Backing::loadImage.
static std::optional<uint64_t> read2mgPayloadLength(const std::string& path)
{
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) return std::nullopt;
    unsigned char hdr[32] = {0};
    f.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
    if (f.gcount() != static_cast<std::streamsize>(sizeof(hdr)))
        return std::nullopt;
    if (std::memcmp(hdr, "2IMG", 4) != 0) return std::nullopt;
    const auto rd32 = [&hdr](int o) -> uint64_t {
        return static_cast<uint64_t>(hdr[o])
             | (static_cast<uint64_t>(hdr[o + 1]) <<  8)
             | (static_cast<uint64_t>(hdr[o + 2]) << 16)
             | (static_cast<uint64_t>(hdr[o + 3]) << 24);
    };
    const uint64_t off = rd32(24);
    const uint64_t len = pom2::twoImgDataLength(hdr);
    std::error_code ec;
    const uint64_t total =
        static_cast<uint64_t>(std::filesystem::file_size(pom2::fsPath(path), ec));
    if (ec) return std::nullopt;
    // A declared window that runs past the end of the file is a malformed
    // envelope — let the size heuristics have it rather than trusting it.
    // Data may start at 52: the loaders take the 52-byte header some tools
    // write (Disk35Image, Block512Backing, loadFile above).
    if (off < 52 || len == 0 || off > total || off + len > total)
        return std::nullopt;
    return len;
}

DiskSlotClass classifyDiskForSlot(const std::string& path)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_regular_file(pom2::fsPath(path), ec)) return DiskSlotClass::Unknown;
    const std::uintmax_t szRaw = fs::file_size(pom2::fsPath(path), ec);
    if (ec) return DiskSlotClass::Unknown;
    const uint64_t sz = static_cast<uint64_t>(szRaw);

    std::string ext = pom2::utf8(pom2::fsPath(path).extension());
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    // A WOZ says which drive it came off: `INFO.disk_type` is 1 for 5.25" and
    // 2 for 3.5". Its file size is a property of the DUMP and says nothing.
    if (ext == ".moof") return DiskSlotClass::Sony35;
    if (ext == ".woz") {
        std::ifstream f(pom2::fsPath(path), std::ios::binary);
        char hdr[12] = {};
        if (f && f.read(hdr, sizeof(hdr)) &&
            hdr[0] == 'W' && hdr[1] == 'O' && hdr[2] == 'Z')
        {
            // Walk the chunks for INFO; its second byte is the disk type.
            char id[8];
            while (f.read(id, 8)) {
                const uint32_t len =
                    static_cast<uint8_t>(id[4])
                  | (static_cast<uint32_t>(static_cast<uint8_t>(id[5])) << 8)
                  | (static_cast<uint32_t>(static_cast<uint8_t>(id[6])) << 16)
                  | (static_cast<uint32_t>(static_cast<uint8_t>(id[7])) << 24);
                if (!std::memcmp(id, "INFO", 4)) {
                    char info[2] = {};
                    if (f.read(info, 2) && info[1] == 2)
                        return DiskSlotClass::Sony35;
                    break;
                }
                if (len > (1u << 30)) break;
                f.seekg(static_cast<std::streamoff>(len), std::ios::cur);
                if (!f) break;
            }
        }
        return DiskSlotClass::Floppy525;
    }

    // ── 2IMG: classify from the HEADER, never from the file size ────────
    // The envelope carries an arbitrary data offset and an optional comment /
    // creator trailer (ordinary CiderPress output has one), so `sz` says
    // nothing reliable about the payload, which is what the loaders key off.
    // A ProDOS volume of any other size (between 143 KB and 800 KB too) goes
    // to the HDV card: the 5.25" loader rejects it.
    const bool twoImg = ext == ".2mg" || ext == ".2img";
    if (twoImg) {
        if (const auto payload = read2mgPayloadLength(path)) {
            const uint64_t len = *payload;
            if (len == 143360 || len == 232960 || len == 223440)
                return DiskSlotClass::Floppy525;   // ProDOS/DOS floppy, or NIB
            if (len == 819200 || len == 409600 || len == 1474560)
                return DiskSlotClass::Sony35;
            if (len >= 512 && (len % 512) == 0)
                return DiskSlotClass::Hdv;
            return DiskSlotClass::Unknown;
        }
        // Unreadable or not actually a 2IMG — fall through to the
        // size heuristics below so behaviour degrades rather than breaks.
    }

    // 5.25" Disk II. A `.dsk` of a 3.5" size is not one: `Disk35Image`
    // accepts a bare 800K payload under .po, .dsk AND .image (it even
    // special-cases .dsk for write protection). An 800K `.po` falls through
    // to the Sony35 bucket below.
    if (ext == ".dsk" || ext == ".do" || ext == ".nib" || ext == ".nb2"
        || ext == ".d13") {
        if (ext == ".dsk" && (sz == 819200 || sz == 409600 || sz == 1474560))
            return DiskSlotClass::Sony35;
        return DiskSlotClass::Floppy525;
    }
    // (+ a 2IMG header, or a MacBinary wrapper, which loadFile unwraps)
    if (ext == ".po" && sz >= 143360 && sz < 143360 + 4096)
        return DiskSlotClass::Floppy525;
    if (twoImg && sz < 409600)
        return DiskSlotClass::Floppy525;

    // Sony 3.5": 400K / 800K / 1.44 MB payloads (± 2IMG header slack).
    if ((ext == ".po" || twoImg || ext == ".image") &&
        (sz == 819200 || sz == 819200 + 64 ||
         (sz > 819200 && sz < 819200 + 4096) ||
         sz == 409600 || sz == 409600 + 64 ||
         (sz > 409600 && sz < 409600 + 4096) ||
         sz == 1474560 || sz == 1474560 + 64 ||
         (sz > 1474560 && sz < 1474560 + 4096)))
        return DiskSlotClass::Sony35;

    // ProDOS hard disk. A `.hdv` is UNAMBIGUOUSLY a hard-disk volume (AppleWin
    // lineage) — never a Sony 3.5" floppy — so it lands here at ANY valid
    // 512-aligned size, including exactly 800K (1600 blocks, e.g.
    // AppleWorks_AW.hdv). A `.2mg` IS ambiguous, so it only reaches the HDV
    // bucket when LARGER than 800K — a ≤800K .2mg was already claimed by the
    // Sony35 rule above.
    if (ext == ".hdv" && sz >= 512 &&
        ((sz % 512 == 0) || (sz > 64 && (sz - 64) % 512 == 0)))
        return DiskSlotClass::Hdv;
    if (twoImg && sz > 819200 &&
        ((sz % 512 == 0) || ((sz - 64) % 512 == 0)))
        return DiskSlotClass::Hdv;
    // A bare block image past the 3.5" sizes (1.44 MB went to Sony35 above):
    // `pom2_disk new X.po --prodos --blocks N` writes one, and libretro routes it so
    // (disk_playlist.cpp). Up to ProDOS's 65536 blocks.
    if ((ext == ".po" || ext == ".image") && sz > 819200 && sz % 512 == 0 &&
        sz <= 65536ull * 512)
        return DiskSlotClass::Hdv;

    return DiskSlotClass::Unknown;
}

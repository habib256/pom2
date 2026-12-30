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

// Sony35Gcr — see the header. Moved here verbatim from `Sony35Drive.cpp`
// (2026-08-18) so the WOZ loader in `Disk35Image` reads flux with the same
// tables and the same checksum walk the drive does, rather than a second
// transcription of MAME's decoder.

#include "Sony35Gcr.h"

#include <cstring>

namespace pom2 {
namespace sony35 {
namespace {

// The GCR tables. The write side is in Sony35Drive.cpp (`kGcr6fw`).
//
// `kGcr6bw[]` is its inverse ([B] Apple 699-0452-A 800K ERS (1986) App. B, sheet 42).
// Indexed by an 8-bit disk byte; returns the 6-bit value, or 0 for
// invalid encodings.
constexpr uint8_t kGcr6bw[0x100] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x02, 0x03, 0x00, 0x04, 0x05, 0x06,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x08, 0x00, 0x00, 0x00, 0x09, 0x0a, 0x0b, 0x0c, 0x0d,
    0x00, 0x00, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x00, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1b, 0x00, 0x1c, 0x1d, 0x1e,
    0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x20, 0x21, 0x00, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x29, 0x2a, 0x2b, 0x00, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32,
    0x00, 0x00, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x00, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
};

// 4 disk bytes → 3 raw bytes. [B] ERS sheet 42, step 8. [D] MAME flopimg.cpp:522-532 @ mame0289.
inline void gcr6Decode(uint8_t e0, uint8_t e1, uint8_t e2, uint8_t e3,
                       uint8_t& va, uint8_t& vb, uint8_t& vc)
{
    e0 = kGcr6bw[e0];
    e1 = kGcr6bw[e1];
    e2 = kGcr6bw[e2];
    e3 = kGcr6bw[e3];
    va = static_cast<uint8_t>(((e0 << 2) & 0xc0) | e1);
    vb = static_cast<uint8_t>(((e0 << 4) & 0xc0) | e2);
    vc = static_cast<uint8_t>(((e0 << 6) & 0xc0) | e3);
}

}  // namespace

GcrFormat formatFor(uint32_t blockCount, const uint8_t* block0, const uint8_t* block2, int declaredFormatByte)
{
    const bool mac = block2 && ((block2[0] == 0x42 && block2[1] == 0x44) ||    // HFS "BD"
                                (block2[0] == 0xD2 && block2[1] == 0xD7));     // MFS
    if (blockCount == 2880) {
        const bool fat = block0 && block0[510] == 0x55 && block0[511] == 0xAA &&
                         block0[11] == 0x00 && block0[12] == 0x02;          // 512 bytes a sector
        return {fat || mac ? 1 : 2, 0x00};
    }
    if (blockCount == 800) return {2, 0x02};
    if (declaredFormatByte == 0x24) return {4, 0x24};
    return mac ? GcrFormat{2, 0x22} : GcrFormat{4, 0x24};
}

namespace {
// Logical sector held by each physical slot (-1 = none), as the formatters
// build it (Sony35Gcr.h).
int slotTable(int n, int interleave, int (&owner)[18])
{
    for (int& o : owner) o = -1;
    if (n <= 0 || n > 18 || interleave <= 0) return 0;
    int x = 0;
    for (int l = 0; l < n; ++l) {
        while (owner[x] >= 0) x = (x + 1) % n;
        owner[x] = l;
        x = (x + interleave) % n;
    }
    return n;
}
}  // namespace

int sectorInSlot(int slot, int n, int interleave)
{
    int owner[18];
    return slot >= 0 && slot < slotTable(n, interleave, owner) ? owner[slot] : -1;
}

int slotOfSector(int sector, int n, int interleave)
{
    int owner[18];
    const int count = slotTable(n, interleave, owner);
    for (int p = 0; p < count; ++p)
        if (owner[p] == sector) return p;
    return -1;
}

int blockIndexFor(int track, int head, int sector)
{
    int idx = 0;
    for (int t = 0; t < track; ++t) idx += 2 * sectorsForTrack(t);
    idx += head * sectorsForTrack(track);
    return idx + sector;
}

// [D] MAME flopimg.cpp generate_nibbles_from_bitstream @ mame0289:
//   1. Align: walk the whole stream, jumping 8 cells from each 1-bit; where
//      that lands after the wrap is the byte boundary.
//   2. Read 8 cells (with wrap), emit a byte, skip the zero cells after it.
//   3. Terminate when `pos < 8` after the skip — meaning we've
//      wrapped past cell 0, so the byte we just emitted closes the
//      revolution.
std::vector<uint8_t> nibblesFromCells(const std::vector<uint8_t>& cells)
{
    std::vector<uint8_t> out;
    const int n = static_cast<int>(cells.size());
    if (n < 8) return out;

    // ─── Initial alignment ([D] MAME flopimg.cpp:1533-1551 @ mame0289) ─────
    int pos = 0;
    while (pos < n) {
        while (pos < n && !cells[pos]) ++pos;
        if (pos == n) {
            pos = 0;
            while (pos < n && !cells[pos]) ++pos;
            if (pos == n) return out;                  // unformatted track
            goto found;
        }
        pos += 8;
    }
    while (pos >= n) pos -= n;
    while (pos < n && !cells[pos]) ++pos;
    if (pos == n) return out;   // alignment wrap landed in an all-zero tail;
                                // without this, the found: reader dereferences
                                // cells[n] (1-byte heap over-read). Mirrors the
                                // guard on the goto-found path above.
 found:

    out.reserve(static_cast<size_t>(n) / 8 + 8);
    for (;;) {
        uint8_t v = 0;
        for (int i = 0; i < 8; ++i) {
            if (cells[pos]) v |= static_cast<uint8_t>(0x80 >> i);
            ++pos;
            if (pos == n) pos = 0;
        }
        out.push_back(v);
        if (pos < 8) return out;                       // wrapped past cell 0
        while (pos < n && !cells[pos]) ++pos;
        if (pos == n) return out;
    }
}

std::vector<uint8_t> cellsFromPackedBits(const uint8_t* data, std::size_t len,
                                         uint32_t bitCount)
{
    std::vector<uint8_t> cells;
    if (!data || !len || !bitCount) return cells;
    const uint32_t n = (bitCount < len * 8u) ? bitCount
                                             : static_cast<uint32_t>(len * 8u);
    cells.resize(n);
    for (uint32_t i = 0; i < n; ++i)
        cells[i] = static_cast<uint8_t>((data[i >> 3] >> (7 - (i & 7))) & 1);
    return cells;
}

int decodeSectors(const std::vector<uint8_t>& nib, int expectTrack,
                  const SectorSink& sink)
{
    if (nib.size() < 300 || !sink) return 0;

    // Find every D5AA96 address-prologue position ([D] MAME flopimg.cpp:2136-2141 @ mame0289).
    std::vector<int> hpos;
    uint32_t hstate = (static_cast<uint32_t>(nib[nib.size() - 2]) << 8) |
                      nib[nib.size() - 1];
    for (int p = 0; p < static_cast<int>(nib.size()); ++p) {
        hstate = ((hstate << 8) | nib[p]) & 0xFFFFFF;
        if (hstate == 0xD5AA96) {
            hpos.push_back(p == static_cast<int>(nib.size()) - 1 ? 0 : p + 1);
        }
    }

    int written = 0;
    const int nibSz = static_cast<int>(nib.size());
    auto wrap = [nibSz](int p) { return p % nibSz; };

    for (int startPos : hpos) {
        int pos = startPos;
        uint8_t h[7];
        for (int i = 0; i < 7; ++i) {
            h[i] = nib[wrap(pos)];
            pos = wrap(pos + 1);
        }

        // Address field: [B] ERS sheet 40. [D] MAME flopimg.cpp:2153-2163 @ mame0289.
        const uint8_t v2 = kGcr6bw[h[2]];
        const uint8_t v3 = kGcr6bw[h[3]];
        const uint8_t tr = static_cast<uint8_t>(
            kGcr6bw[h[0]] | ((v2 & 1) ? 0x40 : 0x00));
        const uint8_t se  = kGcr6bw[h[1]];
        const uint8_t c1  = (tr ^ se ^ v2 ^ v3) & 0x3f;
        const uint8_t chk = kGcr6bw[h[4]];
        const int head = (v2 & 0x20) ? 1 : 0;
        if (chk != c1 || tr >= 80 || se >= sectorsForTrack(tr) ||
            h[5] != 0xDE || h[6] != 0xAA) continue;
        if (expectTrack >= 0 && static_cast<int>(tr) != expectTrack) continue;

        // Scan ahead for the D5AAAD data prologue ([D] MAME flopimg.cpp:2168-2185 @ mame0289).
        uint32_t st = (static_cast<uint32_t>(nib[wrap(pos)]) << 8);
        pos = wrap(pos + 1);
        st |= nib[wrap(pos)];
        pos = wrap(pos + 1);
        bool foundData = false;
        for (int guard = 0; guard < nibSz; ++guard) {
            st = ((st << 8) | nib[wrap(pos)]) & 0xFFFFFF;
            pos = wrap(pos + 1);
            if (st == 0xD5AA96) break;             // ran into next sector
            if (st == 0xD5AAAD) { foundData = true; break; }
        }
        if (!foundData) continue;

        // Skip the sector number again: [B] ERS sheets 40-41. [D] MAME flopimg.cpp:2186 @ mame0289.
        pos = wrap(pos + 1);

        // 175 groups of 4-in/3-out: [B] ERS sheets 41-42. [D] MAME flopimg.cpp:2191-2223 @ mame0289.
        uint8_t sdata[524];
        std::memset(sdata, 0, sizeof(sdata));
        uint8_t ca = 0, cb = 0, cc = 0;
        // No early-out here on purpose: `gcr6Decode` maps every one of the
        // 256 possible nibbles through `kGcr6bw`, so there is no "invalid
        // byte" for it to report — a corrupt group decodes to garbage and is
        // caught below by the running checksum plus the DE AA epilogue.
        // (This loop used to carry a `decodeOk` flag that nothing ever
        // cleared, which read as if bad GCR were rejected here. It wasn't.)
        for (int i = 0; i < 175; ++i) {
            uint8_t e0 = nib[wrap(pos)]; pos = wrap(pos + 1);
            uint8_t e1 = nib[wrap(pos)]; pos = wrap(pos + 1);
            uint8_t e2 = nib[wrap(pos)]; pos = wrap(pos + 1);
            uint8_t e3 = (i < 174) ? nib[wrap(pos)] : 0x96;
            if (i < 174) pos = wrap(pos + 1);
            uint8_t va, vb, vc;
            gcr6Decode(e0, e1, e2, e3, va, vb, vc);
            cc = static_cast<uint8_t>((cc << 1) | (cc >> 7));
            va = static_cast<uint8_t>(va ^ cc);
            const uint16_t suma = static_cast<uint16_t>(ca + va + (cc & 1));
            ca = static_cast<uint8_t>(suma);
            vb = static_cast<uint8_t>(vb ^ ca);
            const uint16_t sumb = static_cast<uint16_t>(cb + vb + (suma >> 8));
            cb = static_cast<uint8_t>(sumb);
            vc = static_cast<uint8_t>(vc ^ cb);
            sdata[3 * i + 0] = va;
            sdata[3 * i + 1] = vb;
            if (i != 174) {
                cc = static_cast<uint8_t>(cc + vc + (sumb >> 8));
                sdata[3 * i + 2] = vc;
            }
        }
        // Data-field checksum + DE AA epilogue ([D] MAME flopimg.cpp:2224-2233 @ mame0289).
        uint8_t epi[6];
        for (int i = 0; i < 6; ++i) {
            epi[i] = nib[wrap(pos)];
            pos = wrap(pos + 1);
        }
        uint8_t va, vb, vc;
        gcr6Decode(epi[0], epi[1], epi[2], epi[3], va, vb, vc);
        if (va != ca || vb != cb || vc != cc ||
            epi[4] != 0xDE || epi[5] != 0xAA) {
            continue;
        }

        // sdata[0..11] are tag bytes (zero in .po files), sdata[12..523]
        // is the 512-byte ProDOS block payload.
        sink(tr, head, se, sdata + 12);
        ++written;
    }
    return written;
}

std::vector<SectorSpan> locateSectors(const std::vector<uint8_t>& cells)
{
    std::vector<SectorSpan> out;
    const std::size_t n = cells.size();
    if (n < 1024) return out;
    // The disk bytes and the cell each begins at, one turn and a little more
    // than a sector: a field may cross cell 0.
    constexpr std::size_t kOver = 8192;
    std::vector<uint8_t> nib;
    std::vector<std::size_t> at;
    nib.reserve((n + kOver) / 8);
    at.reserve((n + kOver) / 8);
    unsigned reg = 0;
    for (std::size_t i = 0; i < n + kOver; ++i) {
        reg = ((reg << 1) | (cells[i % n] ? 1u : 0u)) & 0xFFu;
        if (!(reg & 0x80u)) continue;
        nib.push_back(static_cast<uint8_t>(reg));
        at.push_back(i >= 7 ? i - 7 : 0);
        reg = 0;
    }
    constexpr std::size_t kDataNibbles = 3 + 1 + 699 + 4 + 2;
    for (std::size_t p = 0; p + 8 < nib.size() && at[p] < n; ++p) {
        if (nib[p] != 0xD5 || nib[p + 1] != 0xAA || nib[p + 2] != 0x96) continue;
        const uint8_t v2 = kGcr6bw[nib[p + 5]], v3 = kGcr6bw[nib[p + 6]], se = kGcr6bw[nib[p + 4]];
        const uint8_t tr = static_cast<uint8_t>(kGcr6bw[nib[p + 3]] | ((v2 & 1) ? 0x40 : 0));
        if (kGcr6bw[nib[p + 7]] != ((tr ^ se ^ v2 ^ v3) & 0x3f) || tr >= 80 || se >= sectorsForTrack(tr)) continue;
        SectorSpan span{tr, (v2 & 0x20) ? 1 : 0, se, at[p], 0, 0};
        // The data field follows within a short gap ("5-10 bytes sync").
        for (std::size_t q = p + 8; q + 2 < nib.size() && q < p + 80; ++q) {
            if (nib[q] != 0xD5 || nib[q + 1] != 0xAA) continue;
            if (nib[q + 2] == 0x96) break;
            if (nib[q + 2] != 0xAD) continue;
            span.data = at[q];
            span.end = q + kDataNibbles < at.size() ? at[q + kDataNibbles] : at[q] + kDataNibbles * 8;
            break;
        }
        out.push_back(span);
    }
    return out;
}

}  // namespace sony35
}  // namespace pom2

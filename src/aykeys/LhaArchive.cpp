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

// LhaArchive — see the header for the format, its sources and what is
// refused. "ar002" below = [B] Okumura's ar002, "lhasa" = [D] lhasa v0.6.0.

#include "aykeys/LhaArchive.h"

#include <algorithm>
#include <cstring>

namespace aykeys::lha {

namespace {

// -lh5- constants (ar002 ar.h / huf.c with DICBIT 13).
constexpr int kNC   = 510;   // literals 0-255, then lengths 3..256
constexpr int kNT   = 19;    // temp-table symbols (CODE_BIT 16 + 3)
constexpr int kNP   = 14;    // position symbols (DICBIT + 1)
constexpr int kTBit = 5;
constexpr int kCBit = 9;
constexpr int kPBit = 4;
constexpr int kMaxCodeLen = 16;

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
           static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}

/// MSB-first bit reader over [d, d+n). A read past the end returns 0 and
/// sets `overrun`; the caller checks it after every symbol.
class BitReader {
public:
    BitReader(const uint8_t* d, std::size_t n) : d_(d), n_(n) {}
    unsigned bit()
    {
        if (byte_ >= n_) { overrun = true; return 0; }
        const unsigned b = (d_[byte_] >> (7 - shift_)) & 1u;
        if (++shift_ == 8) { shift_ = 0; ++byte_; }
        return b;
    }
    unsigned bits(int count)
    {
        unsigned v = 0;
        for (int i = 0; i < count; ++i) v = v << 1 | bit();
        return v;
    }
    bool overrun = false;

private:
    const uint8_t* d_;
    std::size_t    n_;
    std::size_t    byte_ = 0;
    int            shift_ = 0;
};

/// A canonical Huffman code over up to kNC symbols: codes are assigned
/// shortest first, then by symbol number, MSB first — the order ar002's
/// make_table builds its table in. Decoded one bit at a time.
class Huffman {
public:
    /// Every input decodes to `sym` on zero bits (a table count of 0).
    void setSingle(int sym) { single_ = true; singleSym_ = static_cast<uint16_t>(sym); }

    /// From code lengths 0-16 (0 = unused). False unless they make a
    /// complete prefix code (Kraft sum exactly 1).
    bool build(const uint8_t* len, int n)
    {
        single_ = false;
        uint16_t count[kMaxCodeLen + 1] = {};
        for (int i = 0; i < n; ++i) {
            if (len[i] > kMaxCodeLen) return false;
            ++count[len[i]];
        }
        long left = 1;
        for (int l = 1; l <= kMaxCodeLen; ++l) {
            left = left * 2 - count[l];
            if (left < 0) return false;                  // over-subscribed
        }
        if (left != 0) return false;                     // incomplete (or empty)
        uint16_t offs[kMaxCodeLen + 2] = {};
        for (int l = 1; l <= kMaxCodeLen; ++l) offs[l + 1] = static_cast<uint16_t>(offs[l] + count[l]);
        for (int i = 0; i < n; ++i)
            if (len[i]) symbol_[offs[len[i]]++] = static_cast<uint16_t>(i);
        for (int l = 0; l <= kMaxCodeLen; ++l) count_[l] = count[l];
        return true;
    }

    /// The next symbol, or -1 (cannot happen on a complete code, kept as a
    /// guard). Reads at most 16 bits.
    int decode(BitReader& br) const
    {
        if (single_) return singleSym_;
        int code = 0, first = 0, index = 0;
        for (int l = 1; l <= kMaxCodeLen; ++l) {
            code |= static_cast<int>(br.bit());
            const int c = count_[l];
            if (code < first + c) return symbol_[index + code - first];
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return -1;
    }

private:
    bool     single_ = true;
    uint16_t singleSym_ = 0;
    uint16_t count_[kMaxCodeLen + 1] = {};
    uint16_t symbol_[kNC] = {};
};

/// ar002 read_pt_len: the temp table (nn = 19, 5-bit count, skip after the
/// third length) or the position table (nn = 14, 4-bit count, no skip).
bool readPtTable(BitReader& br, int nn, int nbit, int special, Huffman& h, std::string& error)
{
    const int n = static_cast<int>(br.bits(nbit));
    if (n == 0) {
        const int c = static_cast<int>(br.bits(nbit));
        if (c >= nn) { error = "corrupt -lh5- stream: single-code table names symbol " + std::to_string(c); return false; }
        h.setSingle(c);
        if (br.overrun) { error = "truncated -lh5- stream"; return false; }
        return true;
    }
    if (n > nn) { error = "corrupt -lh5- stream: a table declares " + std::to_string(n) + " codes"; return false; }
    uint8_t len[kNT] = {};
    int i = 0;
    while (i < n) {
        int c = static_cast<int>(br.bits(3));
        if (c == 7)
            while (br.bit())            // unary: 7 + the number of 1s (0 past the end)
                if (++c > kMaxCodeLen) { error = "corrupt -lh5- stream: code length past 16"; return false; }
        len[i++] = static_cast<uint8_t>(c);
        if (i == special) {
            const int z = static_cast<int>(br.bits(2));
            if (i + z > nn) { error = "corrupt -lh5- stream: zero run past the table"; return false; }
            for (int k = 0; k < z; ++k) len[i++] = 0;
        }
        if (br.overrun) { error = "truncated -lh5- stream"; return false; }
    }
    if (!h.build(len, nn)) { error = "corrupt -lh5- stream: a table is not a prefix code"; return false; }
    return true;
}

/// ar002 read_c_len: the literal / length table, its lengths coded by the
/// temp table.
bool readCTable(BitReader& br, const Huffman& temp, Huffman& h, std::string& error)
{
    const int n = static_cast<int>(br.bits(kCBit));
    if (n == 0) {
        const int c = static_cast<int>(br.bits(kCBit));
        if (c >= kNC) { error = "corrupt -lh5- stream: single-code table names symbol " + std::to_string(c); return false; }
        h.setSingle(c);
        if (br.overrun) { error = "truncated -lh5- stream"; return false; }
        return true;
    }
    if (n > kNC) { error = "corrupt -lh5- stream: the code table declares " + std::to_string(n) + " codes"; return false; }
    uint8_t len[kNC] = {};
    int i = 0;
    while (i < n) {
        const int c = temp.decode(br);
        if (c < 0 || c >= kNT) { error = "corrupt -lh5- stream: bad code-length symbol"; return false; }
        if (c <= 2) {
            int run = c == 0 ? 1 : c == 1 ? static_cast<int>(br.bits(4)) + 3 : static_cast<int>(br.bits(kCBit)) + 20;
            // A run past the declared count stops there (lhasa clamps the
            // same way; ar002 would write past its array).
            if (run > n - i) run = n - i;
            for (int k = 0; k < run; ++k) len[i++] = 0;
        } else {
            len[i++] = static_cast<uint8_t>(c - 2);
        }
        if (br.overrun) { error = "truncated -lh5- stream"; return false; }
    }
    if (!h.build(len, kNC)) { error = "corrupt -lh5- stream: the code table is not a prefix code"; return false; }
    return true;
}

bool isMethod(const uint8_t* p, const char* m) { return std::memcmp(p, m, 5) == 0; }

}  // namespace

uint16_t crc16(const uint8_t* data, std::size_t size, uint16_t crc)
{
    for (std::size_t i = 0; i < size; ++i) {
        crc = static_cast<uint16_t>(crc ^ data[i]);
        for (int b = 0; b < 8; ++b) crc = static_cast<uint16_t>((crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1);
    }
    return crc;
}

bool decodeLh5(const uint8_t* packed, std::size_t packedSize, std::size_t originalSize,
               std::vector<uint8_t>& out, std::string& error)
{
    out.assign(originalSize, 0);
    BitReader br(packed, packedSize);
    Huffman temp, codes, positions;
    unsigned blockLeft = 0;
    std::size_t pos = 0;
    while (pos < originalSize) {
        // A count of 0 is followed by another block header (lhasa); each
        // header reads at least 16 bits, so a run of them ends with the input.
        while (blockLeft == 0) {
            blockLeft = br.bits(16);
            if (!readPtTable(br, kNT, kTBit, 3, temp, error)) return false;
            if (!readCTable(br, temp, codes, error)) return false;
            if (!readPtTable(br, kNP, kPBit, -1, positions, error)) return false;
            if (br.overrun) { error = "truncated -lh5- stream"; return false; }
        }
        --blockLeft;
        const int c = codes.decode(br);
        if (c < 0) { error = "corrupt -lh5- stream: bad code"; return false; }
        if (c < 256) {
            out[pos++] = static_cast<uint8_t>(c);
        } else {
            const std::size_t length = static_cast<std::size_t>(c - 253);     // 3..256
            const int j = positions.decode(br);
            if (j < 0) { error = "corrupt -lh5- stream: bad position code"; return false; }
            const std::size_t distance = (j == 0 ? 0u : (1u << (j - 1)) + br.bits(j - 1)) + 1u;
            // Byte by byte: a match may overlap the bytes it is writing.
            for (std::size_t k = 0; k < length && pos < originalSize; ++k, ++pos)
                out[pos] = distance <= pos ? out[pos - distance] : uint8_t{0x20};   // see the header
        }
        if (br.overrun) {
            error = "truncated -lh5- stream: " + std::to_string(pos) + " of " +
                    std::to_string(originalSize) + " bytes decoded";
            return false;
        }
    }
    return true;
}

bool looksLikeArchive(const uint8_t* d, std::size_t n)
{
    // "-l??-": the -lh?- methods and LArc's -lz?- ones, so an archive this
    // file cannot unpack is still named, not called "not a tune".
    return d && n >= 7 && d[2] == '-' && d[3] == 'l' && d[6] == '-';
}

bool readHeader(const uint8_t* d, std::size_t n, Member& m, std::string& error)
{
    m = Member{};
    if (!d || n < 22) { error = "truncated LHA header"; return false; }
    m.level  = d[20];
    m.method.assign(reinterpret_cast<const char*>(d + 2), 5);
    m.packedSize   = le32(d + 7);
    m.originalSize = le32(d + 11);
    if (m.level == 0 || m.level == 1) {
        const std::size_t h = d[0];
        const std::size_t minLen = m.level == 0 ? 22 : 25;
        if (h < minLen) { error = "corrupt LHA header: its size is too small"; return false; }
        if (n < h + 2) { error = "truncated LHA header"; return false; }
        unsigned sum = 0;
        for (std::size_t i = 2; i < h + 2; ++i) sum += d[i];
        if ((sum & 0xFF) != d[1]) { error = "LHA header checksum does not match: the file is damaged"; return false; }
        const std::size_t nameLen = d[21];
        if (minLen + nameLen > h) { error = "corrupt LHA header: the name runs past it"; return false; }
        m.name.assign(reinterpret_cast<const char*>(d + 22), nameLen);
        m.crc = le16(d + 22 + nameLen);
        std::size_t pos = h + 2;
        if (m.level == 1) {
            // The base header's last two bytes size the first extended
            // header; each one ends with the size of the next. The packed
            // size counts them all (lhasa read_l1_extended_headers).
            std::size_t next = le16(d + h);
            while (next != 0) {
                if (next < 3) { error = "corrupt LHA extended header"; return false; }
                if (pos + next > n) { error = "truncated LHA extended header"; return false; }
                if (m.packedSize < next) { error = "corrupt LHA header: extended headers exceed the packed size"; return false; }
                m.packedSize -= static_cast<uint32_t>(next);
                const std::size_t following = le16(d + pos + next - 2);
                pos += next;
                next = following;
            }
        }
        m.dataOffset = pos;
        return true;
    }
    if (m.level == 2) {
        const std::size_t h = le16(d);
        if (h < 26) { error = "corrupt LHA header: its size is too small"; return false; }
        if (n < h) { error = "truncated LHA header"; return false; }
        m.crc = le16(d + 21);
        // Walk the extended headers to check they stay inside the stated
        // size (their contents — the name among them — are not needed).
        std::size_t off = 24;
        for (;;) {
            if (off + 2 > h) { error = "corrupt LHA header: extended headers run past it"; return false; }
            const std::size_t len = le16(d + off);
            if (len == 0) break;
            if (len < 3 || off + len + 2 > h) { error = "corrupt LHA extended header"; return false; }
            off += len;
        }
        m.dataOffset = h;
        return true;
    }
    error = "LHA header level " + std::to_string(m.level) + " is not supported (0, 1 and 2 are)";
    return false;
}

bool unpack(const uint8_t* d, std::size_t n, std::vector<uint8_t>& out, Member& m, std::string& error,
            std::size_t maxOriginal)
{
    out.clear();
    if (!looksLikeArchive(d, n)) { error = "not an LHA archive"; return false; }
    if (!readHeader(d, n, m, error)) return false;
    const uint8_t* method = d + 2;
    const bool lh5 = isMethod(method, "-lh5-"), lh0 = isMethod(method, "-lh0-");
    if (!lh5 && !lh0) {
        std::string shown;
        for (char ch : m.method) shown.push_back(ch >= 0x20 && ch < 0x7F ? ch : '?');
        error = "LHA method " + shown + " is not supported (only -lh5- and -lh0-)";
        return false;
    }
    if (m.originalSize > maxOriginal) {
        error = "LHA member unpacks to " + std::to_string(m.originalSize) + " bytes, past the " +
                std::to_string(maxOriginal) + "-byte cap for a tune";
        return false;
    }
    if (m.dataOffset > n || m.packedSize > n - m.dataOffset) {
        error = "truncated LHA data: the header says " + std::to_string(m.packedSize) + " bytes, the file holds " +
                std::to_string(n - std::min<std::size_t>(n, m.dataOffset));
        return false;
    }
    // One member only: what follows is the end mark (a 0 byte), nothing, or
    // padding — not another header.
    const std::size_t after = m.dataOffset + m.packedSize;
    if (after < n && d[after] != 0 && looksLikeArchive(d + after, n - after)) {
        error = "this LHA archive holds several files: unpack it, then load the tune inside";
        return false;
    }
    const uint8_t* data = d + m.dataOffset;
    if (lh0) {
        if (m.packedSize != m.originalSize) { error = "corrupt LHA header: a stored member's two sizes differ"; return false; }
        out.assign(data, data + m.packedSize);
    } else if (!decodeLh5(data, m.packedSize, m.originalSize, out, error)) {
        out.clear();
        return false;
    }
    if (crc16(out.data(), out.size()) != m.crc) {
        out.clear();
        error = "LHA CRC-16 does not match: the unpacked data is damaged";
        return false;
    }
    return true;
}

}  // namespace aykeys::lha

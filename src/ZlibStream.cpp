// POM2 — GPL-3.0-or-later
#include "ZlibStream.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace pom2::zlibstream {
namespace {

// [B] RFC 1951 § 3.2.5: the length and distance codes.
constexpr uint16_t kLenBase[29]  = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                     35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
constexpr uint8_t  kLenExtra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                     3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
constexpr uint16_t kDistBase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                     257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                     8193, 12289, 16385, 24577 };
constexpr uint8_t  kDistExtra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                      7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
// [B] RFC 1951 § 3.2.7: the order the code-length code lengths are sent in.
constexpr uint8_t kClOrder[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
constexpr int kMaxBits = 15;

// ── The encoder's pinned parameters (part of the output: see the header) ──
constexpr std::size_t kWindow = 32768;            // DEFLATE's own maximum distance
constexpr std::size_t kMinMatch = 3, kMaxMatch = 258;
constexpr uint32_t kHashSize = 1u << 15;
constexpr int kMaxChain = 64;                     // candidates looked at per position
constexpr std::size_t kLazyBelow = 32;            // a shorter match waits one byte for a longer
constexpr std::size_t kBlockSymbols = 1u << 15;   // symbols per DEFLATE block

class BitWriter
{
public:
    explicit BitWriter(std::vector<uint8_t>& out) : out_(out) {}
    void put(uint32_t bits, int count)
    {
        acc_ |= uint64_t(bits) << used_;
        used_ += count;
        while (used_ >= 8) {
            out_.push_back(uint8_t(acc_));
            acc_ >>= 8;
            used_ -= 8;
        }
    }
    void align()
    {
        if (used_ > 0) out_.push_back(uint8_t(acc_));
        acc_ = 0;
        used_ = 0;
    }
    std::vector<uint8_t>& bytes() { return out_; }

private:
    std::vector<uint8_t>& out_;
    uint64_t acc_ = 0;
    int used_ = 0;
};

struct Symbol {
    uint16_t value;   // a literal byte, or a match length (3-258)
    uint16_t dist;    // 0 = literal
};

int lengthCode(unsigned len)
{
    int c = 28;
    while (kLenBase[c] > len) --c;
    return c;
}
int distCode(unsigned dist)
{
    int c = 29;
    while (kDistBase[c] > dist) --c;
    return c;
}

// Depths of a Huffman tree over the non-zero frequencies: the two-queue
// build over leaves sorted by (frequency, symbol) — a leaf wins a tie with
// an internal node — so the tree is the same everywhere.
std::vector<uint8_t> huffmanDepths(const std::vector<uint32_t>& freq)
{
    std::vector<uint8_t> lengths(freq.size(), 0);
    std::vector<std::pair<uint32_t, uint32_t>> leaves;   // (frequency, symbol)
    for (uint32_t s = 0; s < freq.size(); ++s)
        if (freq[s]) leaves.emplace_back(freq[s], s);
    std::sort(leaves.begin(), leaves.end());
    const std::size_t count = leaves.size();
    if (count == 0) return lengths;
    if (count == 1) { lengths[leaves[0].second] = 1; return lengths; }
    std::vector<uint64_t> weight;
    std::vector<std::size_t> parent(2 * count - 1, 0);
    weight.reserve(2 * count - 1);
    for (const auto& leaf : leaves) weight.push_back(leaf.first);
    std::size_t nextLeaf = 0, nextNode = count;
    auto take = [&]() {
        if (nextLeaf < count && (nextNode >= weight.size() || weight[nextLeaf] <= weight[nextNode]))
            return nextLeaf++;
        return nextNode++;
    };
    for (std::size_t k = 0; k + 1 < count; ++k) {
        const std::size_t a = take(), b = take();
        parent[a] = parent[b] = weight.size();
        weight.push_back(weight[a] + weight[b]);
    }
    // A parent is always created after its children: walk down from the root.
    std::vector<uint32_t> depth(weight.size(), 0);
    for (std::size_t x = weight.size() - 1; x-- > 0;) depth[x] = depth[parent[x]] + 1;
    for (std::size_t j = 0; j < count; ++j)
        lengths[leaves[j].second] = uint8_t(std::min<uint32_t>(depth[j], 255));
    return lengths;
}

// Code lengths of at most `limit` bits for `freq`, with at least two codes,
// so every code built here is complete (zlib refuses an incomplete code-length
// code). A tree too deep is rebuilt on flattened frequencies until it fits.
std::vector<uint8_t> codeLengths(std::vector<uint32_t> freq, int limit)
{
    int used = 0;
    for (uint32_t f : freq) used += f != 0;
    for (std::size_t s = 0; s < freq.size() && used < 2; ++s)
        if (!freq[s]) { freq[s] = 1; ++used; }
    for (;;) {
        std::vector<uint8_t> lengths = huffmanDepths(freq);
        if (*std::max_element(lengths.begin(), lengths.end()) <= limit) return lengths;
        for (uint32_t& f : freq)
            if (f) f = (f + 1) / 2;
    }
}

// Canonical codes (RFC 1951 § 3.2.2), bit-reversed for the LSB-first stream.
std::vector<uint16_t> canonicalCodes(const std::vector<uint8_t>& lengths)
{
    std::array<uint32_t, kMaxBits + 1> count{}, next{};
    for (uint8_t len : lengths) if (len) ++count[len];
    uint32_t code = 0;
    for (int bits = 1; bits <= kMaxBits; ++bits) {
        code = (code + count[std::size_t(bits - 1)]) << 1;
        next[std::size_t(bits)] = code;
    }
    std::vector<uint16_t> codes(lengths.size(), 0);
    for (std::size_t s = 0; s < lengths.size(); ++s) {
        const int len = lengths[s];
        if (!len) continue;
        uint32_t c = next[std::size_t(len)]++, reversed = 0;
        for (int b = 0; b < len; ++b) { reversed = (reversed << 1) | (c & 1); c >>= 1; }
        codes[s] = uint16_t(reversed);
    }
    return codes;
}

struct ClSymbol { uint8_t symbol, extra; };

// The literal/length and distance lengths as code-length symbols, with the
// run codes 16 (repeat the previous 3-6 times), 17 (3-10 zeros) and 18
// (11-138 zeros) — RFC 1951 § 3.2.7.
std::vector<ClSymbol> runLengths(const std::vector<uint8_t>& lengths)
{
    std::vector<ClSymbol> out;
    std::size_t i = 0;
    while (i < lengths.size()) {
        const uint8_t cur = lengths[i];
        std::size_t run = 1;
        while (i + run < lengths.size() && lengths[i + run] == cur) ++run;
        i += run;
        if (cur == 0) {
            while (run >= 11) {
                const std::size_t r = std::min<std::size_t>(run, 138);
                out.push_back({18, uint8_t(r - 11)});
                run -= r;
            }
            if (run >= 3) { out.push_back({17, uint8_t(run - 3)}); run = 0; }
            while (run--) out.push_back({0, 0});
        } else {
            out.push_back({cur, 0});
            --run;
            while (run >= 3) {
                const std::size_t r = std::min<std::size_t>(run, 6);
                out.push_back({16, uint8_t(r - 3)});
                run -= r;
            }
            while (run--) out.push_back({cur, 0});
        }
    }
    return out;
}

void storedBlocks(BitWriter& w, const uint8_t* raw, std::size_t size, bool final)
{
    std::size_t done = 0;
    do {
        const std::size_t chunk = std::min<std::size_t>(size - done, 65535);
        const bool last = done + chunk == size;
        w.put(final && last ? 1 : 0, 1);
        w.put(0, 2);
        w.align();
        auto& out = w.bytes();
        out.push_back(uint8_t(chunk)); out.push_back(uint8_t(chunk >> 8));
        out.push_back(uint8_t(~chunk)); out.push_back(uint8_t(~chunk >> 8));
        out.insert(out.end(), raw + done, raw + done + chunk);
        done += chunk;
    } while (done < size);
}

// One block: dynamic Huffman, unless storing its bytes is smaller.
void flushBlock(BitWriter& w, const std::vector<Symbol>& syms, const uint8_t* raw,
                std::size_t rawSize, bool final)
{
    std::vector<uint32_t> litFreq(286, 0), distFreq(30, 0);
    for (const auto& s : syms) {
        if (!s.dist) { ++litFreq[s.value]; continue; }
        ++litFreq[std::size_t(257 + lengthCode(s.value))];
        ++distFreq[std::size_t(distCode(s.dist))];
    }
    litFreq[256] = 1;
    const auto litLen = codeLengths(litFreq, kMaxBits);
    const auto distLen = codeLengths(distFreq, kMaxBits);
    std::size_t hlit = 286, hdist = 30;
    while (hlit > 257 && !litLen[hlit - 1]) --hlit;
    while (hdist > 1 && !distLen[hdist - 1]) --hdist;
    std::vector<uint8_t> all(litLen.begin(), litLen.begin() + std::ptrdiff_t(hlit));
    all.insert(all.end(), distLen.begin(), distLen.begin() + std::ptrdiff_t(hdist));
    const auto rle = runLengths(all);
    std::vector<uint32_t> clFreq(19, 0);
    for (const auto& c : rle) ++clFreq[c.symbol];
    const auto clLen = codeLengths(clFreq, 7);
    std::size_t hclen = 19;
    while (hclen > 4 && !clLen[kClOrder[hclen - 1]]) --hclen;

    static constexpr uint8_t kRunExtra[19] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 3, 7 };
    uint64_t dynamicBits = 3 + 14 + 3 * hclen;
    for (const auto& c : rle) dynamicBits += clLen[c.symbol] + kRunExtra[c.symbol];
    for (std::size_t s = 0; s < 286; ++s) {
        if (!litFreq[s]) continue;
        uint64_t bits = litLen[s];
        if (s > 256) bits += kLenExtra[s - 257];
        dynamicBits += bits * litFreq[s];
    }
    for (std::size_t d = 0; d < 30; ++d)
        if (distFreq[d]) dynamicBits += uint64_t(distLen[d] + kDistExtra[d]) * distFreq[d];
    const uint64_t chunks = std::max<uint64_t>(1, (rawSize + 65534) / 65535);
    const uint64_t storedBits = chunks * (3 + 7 + 32) + 8 * uint64_t(rawSize);
    if (storedBits <= dynamicBits) { storedBlocks(w, raw, rawSize, final); return; }

    const auto litCode = canonicalCodes(litLen);
    const auto distCodes = canonicalCodes(distLen);
    const auto clCode = canonicalCodes(clLen);
    w.put(final ? 1 : 0, 1);
    w.put(2, 2);
    w.put(uint32_t(hlit - 257), 5);
    w.put(uint32_t(hdist - 1), 5);
    w.put(uint32_t(hclen - 4), 4);
    for (std::size_t i = 0; i < hclen; ++i) w.put(clLen[kClOrder[i]], 3);
    for (const auto& c : rle) {
        w.put(clCode[c.symbol], clLen[c.symbol]);
        if (kRunExtra[c.symbol]) w.put(c.extra, kRunExtra[c.symbol]);
    }
    for (const auto& s : syms) {
        if (!s.dist) { w.put(litCode[s.value], litLen[s.value]); continue; }
        const int lc = lengthCode(s.value);
        w.put(litCode[std::size_t(257 + lc)], litLen[std::size_t(257 + lc)]);
        if (kLenExtra[lc]) w.put(uint32_t(s.value - kLenBase[lc]), kLenExtra[lc]);
        const int dc = distCode(s.dist);
        w.put(distCodes[std::size_t(dc)], distLen[std::size_t(dc)]);
        if (kDistExtra[dc]) w.put(uint32_t(s.dist - kDistBase[dc]), kDistExtra[dc]);
    }
    w.put(litCode[256], litLen[256]);
}

// ── Inflate, after puff.c (Mark Adler, zlib contrib) ──────────────────────
struct Huffman {
    std::array<uint16_t, kMaxBits + 1> count{};
    std::vector<uint16_t> symbol;
};

// > 0 incomplete, < 0 over-subscribed, 0 complete (or no codes at all).
int construct(Huffman& h, const uint16_t* length, int n)
{
    h.count.fill(0);
    h.symbol.assign(std::size_t(n), 0);
    for (int s = 0; s < n; ++s) ++h.count[length[s]];
    if (h.count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len <= kMaxBits; ++len) {
        left <<= 1;
        left -= h.count[std::size_t(len)];
        if (left < 0) return left;
    }
    std::array<uint16_t, kMaxBits + 1> offs{};
    for (int len = 1; len < kMaxBits; ++len)
        offs[std::size_t(len + 1)] = uint16_t(offs[std::size_t(len)] + h.count[std::size_t(len)]);
    for (int s = 0; s < n; ++s)
        if (length[s]) h.symbol[offs[length[s]]++] = uint16_t(s);
    return left;
}

class Inflater
{
public:
    Inflater(const uint8_t* in, std::size_t size, uint8_t* out, std::size_t cap, std::size_t window)
        : in_(in), size_(size), out_(out), cap_(cap), window_(window) {}

    bool run(std::string& error)
    {
        int last = 0;
        do {
            last = bits(1);
            const int type = bits(2);
            if (failed()) break;
            if (type == 0) stored();
            else if (type == 1) fixed();
            else if (type == 2) dynamic();
            else fail("invalid block type");
        } while (!last && !failed());
        if (failed()) { error = error_; return false; }
        return true;
    }
    std::size_t consumed() const { return pos_; }
    std::size_t produced() const { return outPos_; }

private:
    bool failed() const { return !error_.empty(); }
    void fail(const char* why) { if (error_.empty()) error_ = why; }

    int bits(int need)
    {
        uint64_t val = bitbuf_;
        while (bitcnt_ < need) {
            if (pos_ >= size_) { fail("the compressed data ends early"); return 0; }
            val |= uint64_t(in_[pos_++]) << bitcnt_;
            bitcnt_ += 8;
        }
        bitbuf_ = val >> need;
        bitcnt_ -= need;
        return int(val & ((uint64_t(1) << need) - 1));
    }

    int decode(const Huffman& h)
    {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            code |= bits(1);
            if (failed()) return -1;
            const int count = h.count[std::size_t(len)];
            if (code - count < first) return h.symbol[std::size_t(index + (code - first))];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        fail("an invalid Huffman code");
        return -1;
    }

    void put(uint8_t byte)
    {
        if (outPos_ >= cap_) { fail("the data inflates past its stated size"); return; }
        out_[outPos_++] = byte;
    }

    void stored()
    {
        bitbuf_ = 0;
        bitcnt_ = 0;
        if (size_ - pos_ < 4) { fail("the compressed data ends early"); return; }
        const unsigned len = unsigned(in_[pos_]) | unsigned(in_[pos_ + 1]) << 8;
        const unsigned nlen = unsigned(in_[pos_ + 2]) | unsigned(in_[pos_ + 3]) << 8;
        pos_ += 4;
        if (len != (~nlen & 0xFFFFu)) { fail("a stored block's length check fails"); return; }
        if (size_ - pos_ < len) { fail("the compressed data ends early"); return; }
        if (cap_ - outPos_ < len) { fail("the data inflates past its stated size"); return; }
        if (len) std::memcpy(out_ + outPos_, in_ + pos_, len);   // out_ may be null at size 0
        pos_ += len;
        outPos_ += len;
    }

    void codes(const Huffman& lencode, const Huffman& distcode)
    {
        for (;;) {
            int symbol = decode(lencode);
            if (failed()) return;
            if (symbol < 256) { put(uint8_t(symbol)); if (failed()) return; continue; }
            if (symbol == 256) return;
            symbol -= 257;
            if (symbol >= 29) { fail("an invalid length code"); return; }
            const std::size_t len = std::size_t(kLenBase[symbol]) + std::size_t(bits(kLenExtra[symbol]));
            const int dsym = decode(distcode);
            if (failed()) return;
            if (dsym >= 30) { fail("an invalid distance code"); return; }
            const std::size_t dist = std::size_t(kDistBase[dsym]) + std::size_t(bits(kDistExtra[dsym]));
            if (failed()) return;
            // [B] RFC 1950 § 2.2: CINFO is the window the compressor used. Stricter
            // than puff (zlib v1.3.1 contrib/puff/puff.c checks only the output
            // start) and than zlib itself, which checks it only when built with
            // INFLATE_STRICT (inflate.c @ v1.3.1, state->dmax).
            if (dist > window_) { fail("a distance exceeds the declared zlib window"); return; }
            if (dist > outPos_) { fail("a distance before the start of the data"); return; }
            if (cap_ - outPos_ < len) { fail("the data inflates past its stated size"); return; }
            for (std::size_t k = 0; k < len; ++k, ++outPos_) out_[outPos_] = out_[outPos_ - dist];
        }
    }

    void fixed()
    {
        static const auto tables = [] {
            std::array<uint16_t, 288 + 30> lengths{};
            for (int s = 0; s < 144; ++s) lengths[std::size_t(s)] = 8;
            for (int s = 144; s < 256; ++s) lengths[std::size_t(s)] = 9;
            for (int s = 256; s < 280; ++s) lengths[std::size_t(s)] = 7;
            for (int s = 280; s < 288; ++s) lengths[std::size_t(s)] = 8;
            for (int s = 0; s < 30; ++s) lengths[std::size_t(288 + s)] = 5;
            std::pair<Huffman, Huffman> t;
            (void)construct(t.first, lengths.data(), 288);
            (void)construct(t.second, lengths.data() + 288, 30);
            return t;
        }();
        codes(tables.first, tables.second);
    }

    void dynamic()
    {
        const int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
        if (failed()) return;
        if (nlen > 286 || ndist > 30) { fail("bad code counts"); return; }
        std::array<uint16_t, 286 + 30> lengths{};
        for (int i = 0; i < ncode; ++i) lengths[kClOrder[i]] = uint16_t(bits(3));
        if (failed()) return;
        Huffman lencode, distcode;
        if (construct(lencode, lengths.data(), 19) != 0) { fail("an incomplete code-length code"); return; }
        int index = 0;
        while (index < nlen + ndist) {
            int symbol = decode(lencode);
            if (failed()) return;
            if (symbol < 16) { lengths[std::size_t(index++)] = uint16_t(symbol); continue; }
            uint16_t len = 0;
            if (symbol == 16) {
                if (index == 0) { fail("a repeat with no first length"); return; }
                len = lengths[std::size_t(index - 1)];
                symbol = 3 + bits(2);
            } else if (symbol == 17) {
                symbol = 3 + bits(3);
            } else {
                symbol = 11 + bits(7);
            }
            if (failed()) return;
            if (index + symbol > nlen + ndist) { fail("too many code lengths"); return; }
            while (symbol--) lengths[std::size_t(index++)] = len;
        }
        if (lengths[256] == 0) { fail("no end-of-block code"); return; }
        int err = construct(lencode, lengths.data(), nlen);
        if (err && (err < 0 || nlen != lencode.count[0] + lencode.count[1])) {
            fail("an incomplete literal/length code"); return;
        }
        err = construct(distcode, lengths.data() + nlen, ndist);
        if (err && (err < 0 || ndist != distcode.count[0] + distcode.count[1])) {
            fail("an incomplete distance code"); return;
        }
        codes(lencode, distcode);
    }

    const uint8_t* in_;
    std::size_t size_, pos_ = 0;
    uint64_t bitbuf_ = 0;
    int bitcnt_ = 0;
    uint8_t* out_;
    std::size_t cap_, outPos_ = 0;
    const std::size_t window_;
    std::string error_;
};

}  // namespace

uint32_t adler32(const uint8_t* data, std::size_t size, uint32_t start)
{
    uint32_t a = start & 0xFFFF, b = start >> 16;
    while (size) {
        // [B] RFC 1950 § 8.2 (text, rfc-editor.org): "The modulo on unsigned long
        // accumulators can be delayed for 5552 bytes" (§ 9's sample code takes it
        // on every byte).
        const std::size_t chunk = std::min<std::size_t>(size, 5552);
        for (std::size_t i = 0; i < chunk; ++i) { a += data[i]; b += a; }
        a %= 65521; b %= 65521;
        data += chunk; size -= chunk;
    }
    return (b << 16) | a;
}

bool compress(const uint8_t* data, std::size_t size, std::vector<uint8_t>& result)
{
    if (size > (std::size_t(1) << 30)) return false;
    std::vector<uint8_t> out;
    out.reserve(size / 4 + 64);
    out.push_back(0x78);   // CM 8 (deflate), CINFO 7 (32 KiB window)
    out.push_back(0x9C);   // FLEVEL 2, no dictionary, FCHECK: 0x789C % 31 == 0
    BitWriter w(out);

    std::vector<int32_t> head(kHashSize, -1), prev(kWindow, -1);
    auto hashAt = [&](std::size_t i) {
        return ((uint32_t(data[i]) << 10) ^ (uint32_t(data[i + 1]) << 5) ^ data[i + 2]) & (kHashSize - 1);
    };
    std::size_t inserted = 0;   // positions below this are in the chains
    auto insertUpTo = [&](std::size_t end) {
        for (; inserted < end; ++inserted) {
            if (inserted + 2 >= size) continue;
            const uint32_t h = hashAt(inserted);
            prev[inserted & (kWindow - 1)] = head[h];
            head[h] = int32_t(inserted);
        }
    };
    // The longest earlier match for position i (inserted below i only). A
    // chain entry within the window was written when its position went in,
    // and no later position has reused its slot yet, so chains only go back.
    auto longest = [&](std::size_t i, std::size_t& bestDist) -> std::size_t {
        bestDist = 0;
        if (i + kMinMatch > size) return 0;
        const std::size_t maxLen = std::min(kMaxMatch, size - i);
        std::size_t best = 0;
        int32_t cand = head[hashAt(i)];
        for (int chain = kMaxChain; cand >= 0 && chain > 0; --chain) {
            const std::size_t c = std::size_t(cand), dist = i - c;
            if (dist == 0 || dist > kWindow) break;
            if (data[c + best] == data[i + best]) {
                std::size_t len = 0;
                while (len < maxLen && data[c + len] == data[i + len]) ++len;
                if (len > best) {
                    best = len;
                    bestDist = dist;
                    if (len >= maxLen) break;
                }
            }
            cand = prev[c & (kWindow - 1)];
        }
        return best >= kMinMatch ? best : 0;
    };

    std::vector<Symbol> syms;
    syms.reserve(kBlockSymbols);
    std::size_t blockStart = 0, i = 0;
    while (i < size) {
        insertUpTo(i);
        std::size_t dist = 0;
        const std::size_t len = longest(i, dist);
        bool literal = len == 0;
        if (len && len < kLazyBelow && i + 1 < size) {
            insertUpTo(i + 1);
            std::size_t dist2 = 0;
            if (longest(i + 1, dist2) > len) literal = true;
        }
        if (literal) {
            syms.push_back({data[i], 0});
            ++i;
        } else {
            syms.push_back({uint16_t(len), uint16_t(dist)});
            i += len;
        }
        if (syms.size() >= kBlockSymbols) {
            flushBlock(w, syms, data + blockStart, i - blockStart, false);
            syms.clear();
            blockStart = i;
        }
    }
    flushBlock(w, syms, data + blockStart, size - blockStart, true);
    w.align();
    const uint32_t adler = adler32(data, size);
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(adler >> shift));
    result = std::move(out);
    return true;
}

bool decompress(const uint8_t* stream, std::size_t size, std::size_t expectedSize,
                std::vector<uint8_t>& out, std::string& error)
{
    out.clear();
    if (size < 2 + 2 + 4) { error = "the compressed data is too short"; return false; }
    const unsigned cmf = stream[0], flg = stream[1];
    if ((cmf & 0x0F) != 8 || (cmf >> 4) > 7 || ((cmf << 8) | flg) % 31 != 0) {
        error = "not a zlib stream"; return false;
    }
    if (flg & 0x20) { error = "a zlib stream with a preset dictionary"; return false; }
    std::vector<uint8_t> buffer(expectedSize);
    // [B] RFC 1950 §2.2: CINFO is log2(window size) minus eight.
    const std::size_t window = std::size_t{256} << (cmf >> 4);
    Inflater inflater(stream + 2, size - 2, buffer.data(), buffer.size(), window);
    if (!inflater.run(error)) return false;
    const std::size_t trailer = 2 + inflater.consumed();
    if (size - trailer < 4) { error = "the compressed data ends early"; return false; }
    if (size - trailer > 4) { error = "bytes after the compressed data"; return false; }
    if (inflater.produced() != expectedSize) { error = "the data inflates short of its stated size"; return false; }
    const uint32_t stated = uint32_t(stream[trailer]) << 24 | uint32_t(stream[trailer + 1]) << 16 |
                            uint32_t(stream[trailer + 2]) << 8 | uint32_t(stream[trailer + 3]);
    if (stated != adler32(buffer.data(), buffer.size())) { error = "the inflated data fails its Adler-32"; return false; }
    out = std::move(buffer);
    return true;
}

}  // namespace pom2::zlibstream

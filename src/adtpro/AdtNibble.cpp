// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/AdtNibble.h"

#include <algorithm>
#include <array>

namespace pom2::adt {
namespace {

enum class Area { Gap, Field, Bitslip };

struct Entry {
    Area type = Area::Gap;
    std::size_t start = 0;
    std::size_t length = 0;
};

// [D] NibbleBufferEntry.cGapSequence @ ADTPro 3580637b: the ways a run of
// 10-bit self-sync $FF reads before the shift register is in step.
const std::vector<std::vector<uint8_t>>& gapSequences()
{
    static const std::vector<std::vector<uint8_t>> kSeq = {
        {0xFF, 0xFF, 0xFF, 0xFF},
        {0xFE, 0xFF, 0xFF, 0xFF, 0xFF},
        {0xFC, 0xFF, 0xFF, 0xFF, 0xFF},
        {0xF9, 0xFE, 0xFF, 0xFF, 0xFF},
        {0xF3, 0xFC, 0xFF, 0xFF, 0xFF},
        {0xE7, 0xF9, 0xFE, 0xFF, 0xFF},
        {0xCF, 0xF3, 0xFC, 0xFF, 0xFF},
        {0x9F, 0xE7, 0xF9, 0xFE, 0xFF},
    };
    return kSeq;
}

// [C] Apple DOS 3.3 system master (SHA-256 8380daae30c1...), image
// offset $429: the 64 consecutive RWTS write-translation bytes match
// $96..$FF below. [D] ADTPro 3580637b adds the final nine values for
// track analysis; those are outside the 6-and-2 data alphabet.
bool validDiskByte(uint8_t b)
{
    static const std::array<bool, 256> kValid = [] {
        std::array<bool, 256> v{};
        for (uint8_t valid : {0x96, 0x97, 0x9A, 0x9B, 0x9D, 0x9E, 0x9F, 0xA6, 0xA7, 0xAB, 0xAC,
                          0xAD, 0xAE, 0xAF, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB9, 0xBA,
                          0xBB, 0xBC, 0xBD, 0xBE, 0xBF, 0xCB, 0xCD, 0xCE, 0xCF, 0xD3, 0xD6,
                          0xD7, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF, 0xE5, 0xE6, 0xE7,
                          0xE9, 0xEA, 0xEB, 0xEC, 0xED, 0xEE, 0xEF, 0xF2, 0xF3, 0xF4, 0xF5,
                          0xF6, 0xF7, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF,
                          0x95, 0xA5, 0xA9, 0xAA, 0xCA, 0xCC, 0xD2, 0xD4, 0xD5})
            v[valid] = true;
        return v;
    }();
    return kValid[b];
}

constexpr std::size_t kBitslipLength = 4;   // [D] NibbleBufferMap.BITSLIP_LENGTH

std::vector<Entry> buildMap(const std::vector<uint8_t>& buf)
{
    enum class Mode { Field, TentativeGap, Gap };
    std::vector<Entry> map;
    Mode mode = Mode::Field;
    std::size_t areaStart = 0, tentativeStart = 0, observed = 0;
    std::size_t seq = 0;
    const auto& seqs = gapSequences();
    for (std::size_t i = 0; i < buf.size(); ++i) {
        switch (mode) {
        case Mode::Field:
            for (std::size_t s = 0; s < seqs.size(); ++s)
                if (buf[i] == seqs[s][0]) {
                    seq = s;
                    mode = Mode::TentativeGap;
                    tentativeStart = i;
                    observed = 1;
                    break;
                }
            break;
        case Mode::TentativeGap:
            if (buf[i] == seqs[seq][observed]) {
                if (++observed == seqs[seq].size()) {
                    // A gap: the field before it, less the bytes the end of a
                    // write destroyed (the bit slip), then the bit slip.
                    const std::size_t gapStart = i + 1 - observed;
                    std::size_t bitslipStart = areaStart;
                    if (gapStart > areaStart + kBitslipLength) {
                        const std::size_t len = gapStart - kBitslipLength - areaStart;
                        map.push_back({Area::Field, areaStart, len});
                        bitslipStart = areaStart + len;
                    }
                    if (gapStart > bitslipStart)
                        map.push_back({Area::Bitslip, bitslipStart, gapStart - bitslipStart});
                    mode = Mode::Gap;
                    areaStart = gapStart;
                }
            } else {
                // Not a gap after all: rescan from the byte after its start.
                i = tentativeStart;
                mode = Mode::Field;
                observed = 0;
            }
            break;
        case Mode::Gap:
            if (buf[i] != 0xFF) {
                if (i > areaStart) map.push_back({Area::Gap, areaStart, i - areaStart});
                mode = Mode::Field;
                areaStart = i;
            }
            break;
        }
    }
    return map;
}

double fieldLikelihood(const std::vector<uint8_t>& buf, const Entry& a, const Entry& b)
{
    const std::size_t shortest = std::min(a.length, b.length);
    const std::size_t longest  = std::max(a.length, b.length);
    if (longest == 0) return 1.0;
    double sum = 0.0;
    for (std::size_t i = 0; i < shortest; ++i) {
        const uint8_t x = buf[a.start + i], y = buf[b.start + i];
        if (x == y) sum += 1.0;
        else if (!validDiskByte(x) || !validDiskByte(y)) sum += 0.5;   // a misread, maybe
    }
    sum += static_cast<double>(longest - shortest) * 0.5;
    return sum / static_cast<double>(longest);
}

double assessRepeat(const std::vector<uint8_t>& buf, const std::vector<Entry>& map, std::size_t candidate)
{
    double sum = 0.0, weight = 0.0;
    for (std::size_t i = 0; i < candidate && i + candidate < map.size(); ++i) {
        const Entry& first = map[i];
        const Entry& second = map[i + candidate];
        double likelihood = 0.0, w = 1.0;
        if (first.type == second.type) {
            switch (first.type) {
            case Area::Gap:
                likelihood = second.length == 0 ? 0.0
                           : static_cast<double>(first.length) / static_cast<double>(second.length);
                if (likelihood > 1.0) likelihood = 1.0 / likelihood;
                w = 0.2;
                break;
            case Area::Field:
                likelihood = fieldLikelihood(buf, first, second);
                w = 1.0;
                break;
            case Area::Bitslip:
                likelihood = 1.0;
                w = 0.0;
                break;
            }
        }
        sum += w * likelihood;
        weight += w;
    }
    return weight > 0.0 ? sum / weight : 0.5;
}

} // namespace

NibbleTrack analyzeNibbleCapture(const std::vector<uint8_t>& capture)
{
    NibbleTrack out;
    const std::vector<Entry> map = buildMap(capture);
    // The track repeats where a field starts at least a shortest track in,
    // and no later than a whole .nib track: the best-matching such start.
    std::size_t first = 0;
    while (first < map.size() &&
           !(map[first].type == Area::Field && map[first].start >= kNibbleMinTrack))
        ++first;
    double best = 0.0;
    std::size_t bestIndex = 0;
    for (std::size_t c = first; c > 0 && c < map.size();) {
        const double match = assessRepeat(capture, map, c);
        if (match > best) { best = match; bestIndex = c; }
        std::size_t next = 0;
        for (std::size_t i = c + 1; i < map.size(); ++i) {
            if (map[i].start > kNibbleTrackBytes) break;
            if (map[i].type == Area::Field) { next = i; break; }
        }
        c = next;
    }
    if (best <= 0.0) return out;
    const std::size_t length = map[bestIndex].start;
    if (length < kNibbleMinTrack || length > kNibbleTrackBytes) return out;
    out.accuracy = best;
    out.foundLength = length;
    // One revolution, padded to 6 656 bytes with sync $FF inserted at the
    // start of its longest gap (where a real track has room to spare).
    std::size_t gapAt = 0, gapLen = 0;
    for (const Entry& e : map)
        if (e.type == Area::Gap && e.start + e.length <= length && e.length > gapLen) {
            gapLen = e.length;
            gapAt = e.start;
        }
    const std::size_t pad = kNibbleTrackBytes - length;
    std::copy_n(capture.begin(), gapAt, out.track.begin());
    std::fill_n(out.track.begin() + static_cast<std::ptrdiff_t>(gapAt), pad, uint8_t{0xFF});
    std::copy(capture.begin() + static_cast<std::ptrdiff_t>(gapAt),
              capture.begin() + static_cast<std::ptrdiff_t>(length),
              out.track.begin() + static_cast<std::ptrdiff_t>(gapAt + pad));
    return out;
}

} // namespace pom2::adt

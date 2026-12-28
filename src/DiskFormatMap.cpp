// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DiskFormatMap.h"
#include "SectorFields.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace pom2::surface {
namespace {

constexpr int kCell = 8;              // LSS cycles in a 4 µs bit cell
constexpr int kAddressNibbles = 14;   // D5 AA 96, 8 × 4-and-4, DE AA xx
constexpr int kReadWindow = 31;       // READ's reads to find D5 (see .h)
// From the address field's AA to READ's first read (see .h), LSS cycles:
// two per CPU cycle.
constexpr int kReadDelay16 = 2 * 96;  // DOS 3.3
constexpr int kReadDelay13 = 2 * 91;  // DOS 3.2
// How long a finished byte stays readable: 8 CPU cycles, 16 when two zero
// cells follow it (a sync byte) — see .h.
constexpr int kHold = 2 * 8;
constexpr int kHoldSync = 2 * 16;
// How late after the AA's last cell RDADR's polling loop can read it: one
// turn of its LDA $C08C,X / BPL (7 CPU cycles) — see .h.
constexpr int kPollSpread = 2 * 7;
// RW18 (see .h): the address field, then FF FF, the ID byte, the data, its
// checksum nibble and D4.
constexpr int kRw18Address = 6;
constexpr int kRw18Lead = 3;
constexpr int kRw18Data = 1024;
constexpr int kRw18Sectors = 6;
constexpr int kStrayGap = 3;          // stray bytes still counted as gap
// A sync byte read out of step. After a splice the shift register frames up
// to four 10-cell sync bytes wrong (9F E7 F9 FE), seven 9-cell ones, before
// it locks: $FF with one zero in it, or two side by side.
constexpr int kSlippedRun = 7;        // those seven, and no longer a run
constexpr bool slippedSync(uint8_t v)
{
    const unsigned z = static_cast<uint8_t>(~v);
    return z && ((z & (z - 1)) == 0 || z / (z & (0u - z)) == 3);
}

struct Nibble {
    uint8_t value = 0;
    bool invalid = false;   // a run of three or more zero cells inside
    int start = 0, end = 0; // LSS cycles: previous byte's last cell .. this one's
};

// The bit cells of three revolutions through the Disk II's shift register.
// Three so that the middle one is framed and its fields that start or end
// across the index are whole.
std::vector<Nibble> shiftBytes(const std::vector<int>& events, int period)
{
    std::vector<Nibble> out;
    if (events.empty() || period <= 0) return out;
    out.reserve(events.size() * 3 / 4);
    uint8_t reg = 0;
    bool invalid = false;
    int last = events.back() - period;   // the transition before the first
    int byteStart = last;
    const auto complete = [&](int at) {
        out.push_back({reg, invalid, byteStart, at});
        reg = 0;
        invalid = false;
        byteStart = at;
    };
    for (int rev = 0; rev < 3; ++rev) {
        for (const int e : events) {
            const int t = e + rev * period;
            const int cells = std::max(1, static_cast<int>(std::lround(double(t - last) / kCell)));
            const int zeros = cells - 1;
            if (zeros >= 3) invalid = true;
            // An empty register waits for a byte's first 1 and stays empty
            // through zeros: the loop stops there, so a long gap costs nothing.
            for (int z = 1; z <= zeros && reg; ++z) {
                reg = static_cast<uint8_t>(reg << 1);
                if (reg & 0x80) complete(last + z * (t - last) / cells);
            }
            reg = static_cast<uint8_t>((reg << 1) | 1);
            if (reg & 0x80) complete(t);
            last = t;
        }
    }
    return out;
}

// The byte READ's first read returns when it reads at `at`: the one still
// held at that moment, else the next one to finish.
std::size_t firstRead(const std::vector<Nibble>& n, std::size_t aa, int at)
{
    std::size_t j = aa + 1;
    while (j < n.size() && n[j].end <= at) ++j;
    if (j - 1 > aa && j < n.size()) {
        // Two zero cells before the next byte's first 1: a sync byte's hold.
        const bool sync = n[j].end - n[j].start >= 10 * kCell - kCell / 2;
        if (at - n[j - 1].end <= (sync ? kHoldSync : kHold)) return j - 1;
    }
    return j;
}

struct Label {
    Format kind = Format::NonStandard;
    FormatWhy why = FormatWhy::Unknown;
    int8_t sector = -1;
    uint8_t track = 0xFF;
    bool sector13 = false;
    FieldPart part = FieldPart::None;
    bool rw18 = false;
    bool claimed = false;
};

void claim(std::vector<Label>& labels, std::size_t from, std::size_t count, const Label& l)
{
    for (std::size_t k = from; k < std::min(labels.size(), from + count); ++k) {
        labels[k] = l;
        labels[k].claimed = true;
    }
}

// A field that does not have DOS's layout (no DE AA where RWTS looks for it)
// is not taken whole: it ends at the next D5 AA, so the marks of a format
// with shorter fields are still found. Returns how many bytes it took.
std::size_t claimUpToMark(std::vector<Label>& labels, const std::vector<Nibble>& n,
                          std::size_t from, std::size_t count, const Label& l)
{
    std::size_t k = 3;
    while (k < count && from + k + 1 < n.size() &&
           !(n[from + k].value == 0xD5 && n[from + k + 1].value == 0xAA))
        ++k;
    claim(labels, from, k, l);
    return k;
}

// An RW18 sector whose D5 9D is at `i`: labels it and returns how many bytes
// it took, 0 if those bytes are not one. The two marks alone turn up in other
// formats, so the whole address field has to hold.
std::size_t readRw18(std::vector<Label>& labels, const std::vector<Nibble>& n,
                     std::size_t i, int physicalTrack)
{
    const auto& six = gcr::kSixInverse;
    const auto v = [&](std::size_t k) { return k < n.size() ? n[k].value : uint8_t(0); };
    const uint8_t track = six[v(i + 2)], sector = six[v(i + 3)], check = six[v(i + 4)];
    if (track == 0xFF || sector == 0xFF || check == 0xFF || (track ^ sector ^ check) != 0 ||
        sector >= kRw18Sectors || v(i + 5) != 0xAA)
        return 0;
    Label l;
    l.why = track == physicalTrack ? FormatWhy::Rw18 : FormatWhy::WrongTrack;
    l.track = track;
    l.sector = static_cast<int8_t>(sector);
    l.part = FieldPart::Address;
    l.rw18 = true;
    claim(labels, i, kRw18Address, l);

    // The data field, if its D4 is where it should be.
    const std::size_t data = i + kRw18Address + kRw18Lead;
    if (v(data - 3) != 0xFF || v(data - 2) != 0xFF || v(data + kRw18Data + 1) != 0xD4)
        return kRw18Address;
    bool nibbles = true;
    uint8_t sum = 0;
    for (std::size_t k = 0; k <= kRw18Data; ++k) {
        const uint8_t x = six[v(data + k)];
        nibbles = nibbles && x != 0xFF;
        sum = static_cast<uint8_t>(sum ^ x);
    }
    l.part = FieldPart::Data;
    if (!nibbles) { l.kind = Format::Damaged; l.why = FormatWhy::BadNibble; }
    else if (sum) { l.kind = Format::Damaged; l.why = FormatWhy::Checksum; }
    constexpr std::size_t length = kRw18Lead + kRw18Data + 2;
    claim(labels, i + kRw18Address, length, l);
    return kRw18Address + length;
}

// The sectors DOS 3.3 and 3.2 do not see: DOS's own behind other marks, and
// the 10-sector 4-and-4 ones (SectorFields.h). The first two revolutions one
// after the other, so both ends of the middle one are named. A field RWTS does
// read keeps its label.
void nameOtherSectors(std::vector<Label>& labels, const std::vector<Nibble>& n, int physicalTrack, int period)
{
    std::vector<uint8_t> values;
    values.reserve(n.size());
    for (const auto& b : n) values.push_back(b.value);
    std::size_t from = 0;
    for (int rev = 1; rev <= 2; ++rev) {
        std::size_t to = from;
        while (to < n.size() && n[to].start < rev * period) ++to;
        for (const auto& f : gcr::findSectors(values, from, to, physicalTrack)) {
            if (f.dos) continue;
            Label l;
            const bool four = f.encoding == gcr::Encoding::FourAndFour;
            l.why = four ? FormatWhy::FourAndFour : FormatWhy::AlteredMarks;
            l.sector = static_cast<int8_t>(f.sector);
            l.track = static_cast<uint8_t>(physicalTrack);
            l.sector13 = f.encoding == gcr::Encoding::FiveAndThree;
            const auto name = [&](std::size_t mark, std::size_t count, FieldPart part) {
                l.part = part;
                for (std::size_t k = mark; k < std::min(labels.size(), mark + count); ++k)
                    if (!labels[k].claimed || !isStandard(labels[k].kind)) claim(labels, k, 1, l);
            };
            name(f.address - 3, kAddressNibbles, FieldPart::Address);
            // Nibbles Away II has no checksum pair.
            const std::size_t nibbles = gcr::dataNibbles(f.encoding) -
                                        (f.addressMark == gcr::kNibblesAwayAddress ? 2 : 0);
            name(f.data - 3, 3 + nibbles + 3, FieldPart::Data);
        }
        from = to;
    }
}

std::vector<Label> readFields(const std::vector<Nibble>& n, int physicalTrack, int period)
{
    const std::size_t size = n.size();
    std::vector<Label> labels(size);
    const auto v = [&](std::size_t i) { return i < size ? n[i].value : uint8_t(0); };
    // The last standard address field: its AA's index, its sector, its format.
    std::size_t addrEnd = 0;
    bool addrOk = false, addr13 = false;
    int8_t addrSector = -1;
    for (std::size_t i = 0; i + 2 < size;) {
        if (v(i) == 0xD5 && v(i + 1) == 0x9D) {
            if (const std::size_t took = readRw18(labels, n, i, physicalTrack)) { addrOk = false; i += took; continue; }
        }
        if (v(i) != 0xD5 || v(i + 1) != 0xAA) { ++i; continue; }
        const uint8_t mark = v(i + 2);
        if (mark == 0x96 || mark == 0xB5) {
            const bool is13 = mark == 0xB5;
            Label l;
            l.sector13 = is13;
            bool pairs = true;
            uint8_t f[4];
            for (int k = 0; k < 4; ++k) {
                const uint8_t a = v(i + 3 + 2 * k), b = v(i + 4 + 2 * k);
                pairs = pairs && gcr::clocked(a) && gcr::clocked(b);
                f[k] = gcr::decode44(a, b);
            }
            l.track = f[1];
            l.sector = static_cast<int8_t>(f[2]);
            const bool epilogue = v(i + 11) == 0xDE && v(i + 12) == 0xAA;
            // No DE AA: not DOS's field at all, whatever its bytes; with it,
            // wrong bytes inside are damage.
            if (!epilogue) { l.kind = Format::NonStandard; l.why = FormatWhy::Epilogue; }
            else if (!pairs) { l.kind = Format::Damaged; l.why = FormatWhy::BadNibble; }
            else if (static_cast<uint8_t>(f[0] ^ f[1] ^ f[2]) != f[3]) { l.kind = Format::Damaged; l.why = FormatWhy::Checksum; }
            else if (f[1] != physicalTrack) { l.kind = Format::NonStandard; l.why = FormatWhy::WrongTrack; }
            else if (f[2] >= (is13 ? 13 : 16)) { l.kind = Format::NonStandard; l.why = FormatWhy::BadSector; }
            else { l.kind = Format::Address; l.why = FormatWhy::None; }
            if (!epilogue) l.sector = -1;
            const std::size_t took = epilogue ? (claim(labels, i, kAddressNibbles, l), std::size_t(kAddressNibbles))
                                              : claimUpToMark(labels, n, i, kAddressNibbles, l);
            addrOk = l.kind == Format::Address;
            addrEnd = i + 12;
            addr13 = is13;
            addrSector = l.sector;
            i += took;
            continue;
        }
        if (mark == 0xAD) {
            // READ's 31 reads, from the earliest first read to the latest
            // one: RWTS retries, so a phase that reads the field is enough.
            bool led = false;
            if (addrOk) {
                const int at = n[addrEnd].end + (addr13 ? kReadDelay13 : kReadDelay16);
                const std::size_t early = firstRead(n, addrEnd, at);
                const std::size_t late = firstRead(n, addrEnd, at + kPollSpread);
                led = i >= early && i < late + kReadWindow;
            }
            const bool is13 = led ? addr13 : false;
            const int count = is13 ? 410 : 342;
            const auto& table = is13 ? gcr::kFiveInverse : gcr::kSixInverse;
            Label l;
            l.sector13 = is13;
            l.sector = led ? addrSector : -1;
            bool nibbles = true;
            uint8_t prev = 0;
            for (int k = 0; k < count && nibbles; ++k) {
                const uint8_t x = table[v(i + 3 + k)];
                if (x == 0xFF) nibbles = false;
                else prev = static_cast<uint8_t>(prev ^ x);
            }
            const uint8_t sum = table[v(i + 3 + count)];
            const std::size_t tail = i + 3 + count + 1;
            const bool epilogue = v(tail) == 0xDE && v(tail + 1) == 0xAA;
            if (!epilogue) { l.kind = Format::NonStandard; l.why = FormatWhy::Epilogue; }
            else if (!nibbles || sum == 0xFF) { l.kind = Format::Damaged; l.why = FormatWhy::BadNibble; }
            else if (prev != sum) { l.kind = Format::Damaged; l.why = FormatWhy::Checksum; }
            else if (!led) { l.kind = Format::NonStandard; l.why = FormatWhy::Orphan; }
            else { l.kind = Format::Data; l.why = FormatWhy::None; }
            const std::size_t length = 3 + count + 1 + 3;
            const std::size_t took = epilogue ? (claim(labels, i, length, l), length)
                                              : claimUpToMark(labels, n, i, length, l);
            addrOk = false;
            i += took;
            continue;
        }
        ++i;
    }

    nameOtherSectors(labels, n, physicalTrack, period);

    // What is left: sync bytes, a write's few stray bytes, or something else.
    for (std::size_t i = 0; i < size;) {
        if (labels[i].claimed) { ++i; continue; }
        if (n[i].value == 0xFF && !n[i].invalid) {
            labels[i].kind = Format::Sync;
            labels[i].why = FormatWhy::None;
            ++i;
            continue;
        }
        std::size_t j = i;
        int stray = 0, slipped = 0;
        while (j < size && !labels[j].claimed && (n[j].value != 0xFF || n[j].invalid)) {
            if (n[j].invalid || !slippedSync(n[j].value)) ++stray;
            else ++slipped;
            ++j;
        }
        for (std::size_t k = i; k < j; ++k) {
            if (stray <= kStrayGap && slipped <= kSlippedRun) { labels[k].kind = Format::Gap; labels[k].why = FormatWhy::None; }
            else if (n[k].invalid) { labels[k].kind = Format::Invalid; labels[k].why = FormatWhy::None; }
        }
        i = j;
    }
    return labels;
}

}  // namespace

bool isStandard(Format f)
{
    return f == Format::Sync || f == Format::Address || f == Format::Data || f == Format::Gap;
}

std::vector<FormatSlice> classifyTrack(const std::vector<int>& events, int period,
                                       int physicalTrack, int bins)
{
    std::vector<FormatSlice> slices(static_cast<std::size_t>(std::max(0, bins)));
    if (bins <= 0 || period <= 0 || events.empty()) return slices;
    const auto bytes = shiftBytes(events, period);
    const auto labels = readFields(bytes, physicalTrack, period);

    // Each slice takes the kind that covers most of its cells in the middle
    // revolution; its tooltip details come from the longest such byte.
    constexpr int kKinds = static_cast<int>(Format::Invalid) + 1;
    std::vector<std::array<int, kKinds>> weight(slices.size());
    std::vector<std::array<int, kKinds>> best(slices.size());
    std::vector<std::array<int, kKinds>> bestAt(slices.size());
    for (auto& w : weight) w.fill(0);
    for (auto& b : best) b.fill(0);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const int mid = (bytes[i].start + bytes[i].end) / 2;
        if (mid < period || mid >= 2 * period) continue;
        const auto slice = static_cast<std::size_t>(int64_t(mid - period) * bins / period);
        const int k = static_cast<int>(labels[i].kind);
        const int w = std::max(1, bytes[i].end - bytes[i].start);
        weight[slice][k] += w;
        if (w > best[slice][k]) { best[slice][k] = w; bestAt[slice][k] = static_cast<int>(i); }
    }
    // The transitions of each slice: one with none has no flux whatever
    // the byte around it says.
    std::vector<unsigned> flux(slices.size(), 0);
    for (const int e : events)
        if (e >= 0 && e < period) ++flux[static_cast<std::size_t>(int64_t(e) * bins / period)];
    for (std::size_t s = 0; s < slices.size(); ++s) {
        if (!flux[s]) continue;
        int pick = -1;
        for (int k = 1; k < kKinds; ++k)
            if (weight[s][k] && (pick < 0 || weight[s][k] > weight[s][pick])) pick = k;
        if (pick < 0) continue;
        const auto& l = labels[static_cast<std::size_t>(bestAt[s][pick])];
        slices[s] = {l.kind, l.why, l.sector, l.track, l.sector13, l.part, l.rw18};
    }
    return slices;
}

const char* formatWhyLabel(FormatWhy why)
{
    switch (why) {
    case FormatWhy::Checksum:   return "checksum fails";
    case FormatWhy::BadNibble:  return "bytes outside its encoding";
    case FormatWhy::Epilogue:   return "no DE AA after it";
    case FormatWhy::WrongTrack: return "names another track";
    case FormatWhy::BadSector:  return "sector number out of range";
    case FormatWhy::Orphan:     return "no address field leads to it";
    case FormatWhy::Unknown:    return "not a DOS 3.3 field";
    case FormatWhy::Rw18:       return "Broderbund's format, not DOS 3.3";
    case FormatWhy::AlteredMarks: return "a DOS sector behind other marks";
    case FormatWhy::FourAndFour:  return "4-and-4 data, 10 sectors a track, not DOS 3.3";
    case FormatWhy::None:       break;
    }
    return "";
}

const char* formatLabel(const FormatSlice& slice)
{
    if (slice.rw18 && slice.part == FieldPart::Data)
        return slice.kind == Format::Damaged ? "damaged RW18 data field" : "RW18 data field";
    if (slice.part == FieldPart::Address) return slice.rw18 ? "RW18 address field" : "address field";
    if (slice.part == FieldPart::Data) return "data field";
    switch (slice.kind) {
    case Format::NoFlux:      return "no flux";
    case Format::Sync:        return "sync";
    case Format::Address:     return "address field";
    case Format::Data:        return "data field";
    case Format::Gap:         return "gap";
    case Format::NonStandard: return "non-standard";
    case Format::Damaged:     return "damaged field";
    case Format::Invalid:     return "bits no Disk II writes";
    }
    return "";
}

namespace {
std::array<uint8_t, 3> scale(const std::array<std::array<int, 3>, 6>& stops, unsigned count)
{
    const unsigned scaled = std::min(count, 50u);
    const unsigned band = std::min(scaled / 10, 4u);
    const int part = static_cast<int>(scaled - band * 10);
    std::array<uint8_t, 3> rgb{};
    for (std::size_t c = 0; c < rgb.size(); ++c)
        rgb[c] = static_cast<uint8_t>((stops[band][c] * (10 - part) + stops[band + 1][c] * part) / 10);
    return rgb;
}
}  // namespace

std::array<uint8_t, 3> nonStandardColor(unsigned count)
{
    constexpr std::array<std::array<int, 3>, 6> stops{{
        {40, 18, 6}, {104, 44, 10}, {170, 78, 14},
        {222, 124, 26}, {246, 170, 62}, {255, 214, 140}
    }};
    return scale(stops, count);
}

std::array<uint8_t, 3> damagedColor(unsigned count)
{
    constexpr std::array<std::array<int, 3>, 6> stops{{
        {38, 4, 12}, {96, 10, 26}, {158, 20, 38},
        {206, 40, 50}, {236, 86, 84}, {255, 150, 140}
    }};
    return scale(stops, count);
}

}  // namespace pom2::surface

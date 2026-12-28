// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// SectorFields — the sectors of a 5.25" track, found in its disk bytes by what
// they hold and not only by DOS's marks. For readers that never write: Disk
// Commander's catalog of a WOZ or nibble image (DiskImage_Catalog.cpp) and the
// Disk Inspector's "Formats" picture (DiskFormatMap.cpp). The drive does not
// use it: there the guest's own code reads the bytes.
//
// Many protected disks keep DOS's sectors and change only the bytes that
// announce them. What does not change is checked here:
//   - an address field is four 4-and-4 pairs, volume, track, sector and their
//     XOR, and names the track it is on;
//   - a data field is 343 6-and-2 nibbles, 411 5-and-3 ones or 514 4-and-4
//     ones, whose XOR is 0 (4-and-4: the XOR of the 256 bytes is the 257th).
//   [C] Those shapes: DOS 3.3 and 3.2 RWTS, read off the System Masters
//       (DiskFormatMap.h). The changed marks: measured on the woz-a-day images
//       (4am), D5 AA 96 -> AA D5 AD, D4 AA 96, AB BF D5..., D5 AA B5 -> BB AA B5.
// A 6-bit XOR is 0 by chance once in 64, so a pair of marks that is not known
// counts only when it announces at least half the sectors of the track.
//
// Two 10-sector layouts with 4-and-4 data are known by their marks:
//   [C] SSG (Strategic Studies Group: Reach for the Stars, Carriers at War...),
//       measured on the same images, 347 to 349 sectors of 350 a disk: D5 AA B5,
//       the address pairs, D5 AA AD, 512 nibbles, the checksum pair.
//   [C] Nibbles Away II, same source: D7 AA 97, the address pairs, D7 AA AD, 512
//       nibbles, DE. No checksum.
//   [F] What Nibbles Away II checks instead of one. Settled by: disassembling
//       its reader.

#ifndef POM2_SECTOR_FIELDS_H
#define POM2_SECTOR_FIELDS_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <tuple>
#include <vector>

namespace pom2::gcr {

enum class Encoding : uint8_t { SixAndTwo, FiveAndThree, FourAndFour };
using Mark = std::array<uint8_t, 3>;
/// Disk byte -> value, 0xFF for a byte that is not in the table.
using Inverse = std::array<uint8_t, 256>;

// [C] DOS 3.3 RWTS's write-translate table, $BA29 (System Master 680-0210-A,
// T0 S4 offset $29).
inline constexpr std::array<uint8_t, 64> kSixAndTwo = {
    0x96, 0x97, 0x9A, 0x9B, 0x9D, 0x9E, 0x9F, 0xA6, 0xA7, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF, 0xB2, 0xB3,
    0xB4, 0xB5, 0xB6, 0xB7, 0xB9, 0xBA, 0xBB, 0xBC, 0xBD, 0xBE, 0xBF, 0xCB, 0xCD, 0xCE, 0xCF, 0xD3,
    0xD6, 0xD7, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF, 0xE5, 0xE6, 0xE7, 0xE9, 0xEA, 0xEB, 0xEC,
    0xED, 0xEE, 0xEF, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF,
};
// [C] The 13-sector boot PROM's table (DiskImage.cpp's kTranslate5).
inline constexpr std::array<uint8_t, 32> kFiveAndThree = {
    0xAB, 0xAD, 0xAE, 0xAF, 0xB5, 0xB6, 0xB7, 0xBA, 0xBB, 0xBD, 0xBE, 0xBF, 0xD6, 0xD7, 0xDA, 0xDB,
    0xDD, 0xDE, 0xDF, 0xEA, 0xEB, 0xED, 0xEE, 0xEF, 0xF5, 0xF6, 0xF7, 0xFA, 0xFB, 0xFD, 0xFE, 0xFF,
};

template <std::size_t N>
constexpr Inverse invert(const std::array<uint8_t, N>& table)
{
    Inverse inverse{};
    for (std::size_t i = 0; i < inverse.size(); ++i) inverse[i] = 0xFF;
    for (std::size_t i = 0; i < N; ++i) inverse[table[i]] = static_cast<uint8_t>(i);
    return inverse;
}
inline constexpr Inverse kSixInverse = invert(kSixAndTwo);
inline constexpr Inverse kFiveInverse = invert(kFiveAndThree);

/// Both bytes of a 4-and-4 pair carry the clock bits $AA.
constexpr bool clocked(uint8_t b) { return (b & 0xAA) == 0xAA; }
constexpr uint8_t decode44(uint8_t a, uint8_t b)
{
    return static_cast<uint8_t>(((a << 1) & 0xAA) | (b & 0x55));
}

constexpr std::size_t kAddressPairs = 8;      // bytes of the four pairs
constexpr std::size_t dataNibbles(Encoding e) // checksum included
{
    return e == Encoding::SixAndTwo ? 343 : e == Encoding::FiveAndThree ? 411 : 514;
}
constexpr unsigned sectorsPerTrack(Encoding e)
{
    return e == Encoding::SixAndTwo ? 16 : e == Encoding::FiveAndThree ? 13 : 10;
}

struct SectorField {
    Encoding encoding = Encoding::SixAndTwo;
    uint8_t sector = 0;
    std::size_t address = 0;   // the first byte of the address pairs, after the mark
    std::size_t data = 0;      // the first data nibble, after the mark
    Mark addressMark{}, dataMark{};
    bool known = false;        // marks of DOS, RDOS, SSG or Nibbles Away II
    bool dos = false;          // DOS 3.3's or DOS 3.2's
};

inline constexpr Mark kDosData = {0xD5, 0xAA, 0xAD};
inline constexpr Mark kAddress16 = {0xD5, 0xAA, 0x96};
inline constexpr Mark kAddress13 = {0xD5, 0xAA, 0xB5};
// [C] SSI's RDOS, 13 sectors (DiskImage.cpp decodeNibbles13).
inline constexpr Mark kAddressRdos = {0xD4, 0xAA, 0xB7};
inline constexpr Mark kNibblesAwayAddress = {0xD7, 0xAA, 0x97};
inline constexpr Mark kNibblesAwayData = {0xD7, 0xAA, 0xAD};

/// The sectors whose address mark starts in [from, to) of `n` (a whole number
/// of revolutions, so a field may run past `to`), each sector of an encoding
/// once. `six` is the disk's 6-and-2 table when it has its own.
inline std::vector<SectorField> findSectors(const std::vector<uint8_t>& n, std::size_t from, std::size_t to,
                                            int track, const Inverse& six = kSixInverse)
{
    // The data field follows its address field within this many bytes.
    constexpr std::size_t kReach = 60;
    const std::size_t size = n.size();
    // run[i]: how many bytes from i on are in the table; sum[i]: XOR before i.
    struct Scan { std::vector<uint16_t> run; std::vector<uint8_t> sum; };
    const auto scan = [&](const Inverse& table) {
        Scan s{std::vector<uint16_t>(size + 1), std::vector<uint8_t>(size + 1)};
        for (std::size_t i = 0; i < size; ++i)
            s.sum[i + 1] = static_cast<uint8_t>(s.sum[i] ^ (table[n[i]] == 0xFF ? 0 : table[n[i]]));
        for (std::size_t i = size; i-- > 0;)
            s.run[i] = table[n[i]] == 0xFF ? uint16_t(0) : uint16_t(std::min(s.run[i + 1] + 1, 0xFFFF));
        return s;
    };
    const Scan sixes = scan(six), fives = scan(kFiveInverse);
    std::vector<uint16_t> clock(size + 1);
    for (std::size_t i = size; i-- > 0;)
        clock[i] = clocked(n[i]) ? uint16_t(std::min(clock[i + 1] + 1, 0xFFFF)) : uint16_t(0);
    const auto whole = [](const Scan& s, std::size_t at, std::size_t count) {
        return s.run[at] >= count && s.sum[at] == s.sum[at + count];
    };
    const auto checked44 = [&](std::size_t at) {
        if (clock[at] < 514) return false;
        uint8_t sum = 0;
        for (std::size_t k = 0; k < 514; k += 2) sum = static_cast<uint8_t>(sum ^ decode44(n[at + k], n[at + k + 1]));
        return sum == 0;
    };
    const auto mark = [&](std::size_t end) { return Mark{n[end - 3], n[end - 2], n[end - 1]}; };

    std::map<std::tuple<Encoding, Mark, Mark>, std::vector<SectorField>> groups;
    // By the mark's first byte: its pairs may start just past `to`.
    for (std::size_t i = from + 3; i < to + 3 && i + kAddressPairs < size; ++i) {
        if (clock[i] < kAddressPairs) continue;
        const uint8_t volume = decode44(n[i], n[i + 1]), named = decode44(n[i + 2], n[i + 3]);
        const uint8_t sector = decode44(n[i + 4], n[i + 5]), check = decode44(n[i + 6], n[i + 7]);
        if (named != track || sector >= 16 || (volume ^ named ^ sector) != check) continue;
        const Mark address = mark(i);
        const auto add = [&](Encoding e, std::size_t j, bool known, bool dos) {
            if (sector >= sectorsPerTrack(e)) return;
            auto& group = groups[{e, address, mark(j)}];
            if (std::none_of(group.begin(), group.end(), [&](const SectorField& f) { return f.sector == sector; }))
                group.push_back({e, sector, i, j, address, mark(j), known, dos});
        };
        for (std::size_t j = i + kAddressPairs + 3; j <= i + kAddressPairs + kReach && j < size; ++j) {
            const bool dosData = mark(j) == kDosData;
            if (whole(sixes, j, 343)) {
                const bool dos = dosData && address == kAddress16;
                add(Encoding::SixAndTwo, j, dos, dos);
            }
            if (whole(fives, j, 411)) {
                const bool dos = dosData && address == kAddress13;
                add(Encoding::FiveAndThree, j, dos || (dosData && address == kAddressRdos), dos);
            }
            if (checked44(j)) add(Encoding::FourAndFour, j, dosData && address == kAddress13, false);
            else if (address == kNibblesAwayAddress && mark(j) == kNibblesAwayData && clock[j] >= 512)
                add(Encoding::FourAndFour, j, true, false);
        }
    }
    // Known marks first, then the pairs that announce the most sectors; of two
    // that announce as many (a track of blank sectors reads one nibble further
    // on as well), the one whose data starts first.
    std::vector<const std::vector<SectorField>*> order;
    for (const auto& [key, group] : groups)
        if (group.front().known || group.size() * 2 >= sectorsPerTrack(std::get<0>(key))) order.push_back(&group);
    std::stable_sort(order.begin(), order.end(), [](const auto* a, const auto* b) {
        const auto& x = a->front();
        const auto& y = b->front();
        if (x.known != y.known) return x.known;
        if (a->size() != b->size()) return a->size() > b->size();
        return x.data - x.address < y.data - y.address;
    });
    std::vector<SectorField> found;
    std::array<uint16_t, 3> taken{};
    for (const auto* group : order)
        for (const auto& f : *group) {
            auto& mask = taken[static_cast<std::size_t>(f.encoding)];
            if (mask & (1u << f.sector)) continue;
            mask = static_cast<uint16_t>(mask | (1u << f.sector));
            found.push_back(f);
        }
    return found;
}

}  // namespace pom2::gcr

#endif

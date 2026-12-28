// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// DiskImage::catalogSectors — the sectors of a nibble or WOZ image, read for
// a catalog without mounting it, altered marks included (SectorFields.h). Its own
// translation unit so DiskImage.cpp does not grow (R0,
// docs/decisions/project-scope.md).

#include "DiskImage.h"
#include "SectorFields.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

namespace {
// The same table as DiskImage.cpp's: physical sector P holds DOS 3.3 logical
// sector kDos33LogicalForPhysical[P] ([C] Apple DOS 3.3 System Master boot
// sector, $084D — see there).
constexpr int kDos33LogicalForPhysical[16] = {
    0, 7, 14, 6, 13, 5, 12, 4, 11, 3, 10, 2, 9, 1, 8, 15
};
}  // namespace

bool DiskImage::catalogSectors(std::vector<uint8_t> image, const std::string& path, bool nibbleImage, std::vector<uint8_t>& sectors,
                           std::vector<bool>& present, std::string& error, std::string* layout)
{
    auto disk = std::make_unique<DiskImage>();
    size_t payloadOffset = 0, trackBytes = 0;
    if (nibbleImage) {
        const auto format = detectFormat(path, image);
        if (format.kind != ImageKind::Nib232k && format.kind != ImageKind::CNib2 &&
            format.kind != ImageKind::TwoImgNib) {
            error = format.error.empty() ? "Expected a nibble image" : format.error;
            return false;
        }
        payloadOffset = format.payloadOff;
        trackBytes = format.payloadLen / kTracks;
    } else {
        if (!disk->loadWozBytes(std::move(image), "")) { error = disk->lastError; return false; }
        if (!disk->integrityWarning_.empty()) { error = disk->integrityWarning_; return false; }
    }
    // The disk bytes of a track, twice over, so a field that crosses the start
    // of the track is whole. A capture is framed from its second revolution on,
    // the shift register being in step by then. Returns where the first of the
    // two revolutions ends.
    const auto readTrack = [&](int track, std::vector<uint8_t>& nib) -> std::size_t {
        nib.clear();
        if (nibbleImage) {
            const auto first = image.begin() + static_cast<std::ptrdiff_t>(payloadOffset + track*trackBytes);
            for (int turn = 0; turn < 2; ++turn)
                nib.insert(nib.end(), first, first + static_cast<std::ptrdiff_t>(trackBytes));
            return trackBytes;
        }
        auto bits = disk->bitStream[track*4];
        if (disk->rawFluxTrack(track*4).positions) {
            // A FLUX track of a WOZ 2.1: its cells come from the spacing of the
            // transitions (8 LSS cycles a cell), the way the drive reads them.
            // The bit stream the loader keeps beside them is cut at a fixed
            // rate and slips on a disk written a little slow or fast.
            bits.clear();
            const auto& flux = disk->fluxEvents(track*4);
            int last = flux.empty() ? 0 : flux.back() - disk->trackPeriod(track*4);
            for (const int t : flux) {
                for (int k = std::max(1, static_cast<int>(std::lround((t - last) / 8.0))); k > 1; --k)
                    bits.push_back(0);
                bits.push_back(1);
                last = t;
            }
        }
        std::size_t turnEnd = 0;
        uint8_t latch = 0;
        for (int revolution = 0; revolution < 3; ++revolution) {
            for (auto bit : bits) {
                latch = uint8_t(latch*2 + bit);
                if (latch & 128) {
                    if (revolution) nib.push_back(latch);
                    latch = 0;
                }
            }
            if (revolution == 1) turnEnd = nib.size();
        }
        return turnEnd;
    };

    using namespace pom2::gcr;
    struct Decoded { std::array<std::array<uint8_t, 256>, 16> bytes{}; uint32_t mask = 0; };
    // Every track in each of the three encodings: which one the disk is in is
    // known at the end, by the number of sectors.
    std::array<std::vector<Decoded>, 3> all;
    for (auto& tracks : all) tracks.resize(kTracks);
    std::array<unsigned, 3> count{};
    bool altered = false, ownTable = false, nibblesAway = false, ssg = false;
    std::array<uint8_t, 64> own{};
    std::vector<uint8_t> nib;
    const auto take = [&](int track, const std::vector<SectorField>& found, const Inverse& six) {
        // Laid out again as DOS writes them, for the drive's own decoders.
        std::array<TrackBuffer, 2> clean;
        for (auto& buffer : clean) buffer.fill(0xff);
        std::array<std::size_t, 2> at{};
        std::array<uint32_t, 3> fresh{};
        for (const auto& f : found) {
            const auto e = static_cast<std::size_t>(f.encoding);
            if (all[e][track].mask & (1u << f.sector)) continue;
            fresh[e] |= 1u << f.sector;
            if (f.encoding == Encoding::FourAndFour) {
                for (std::size_t k = 0; k < 256; ++k)
                    all[e][track].bytes[f.sector][k] = decode44(nib[f.data + 2*k], nib[f.data + 2*k + 1]);
                nibblesAway = nibblesAway || f.addressMark == kNibblesAwayAddress;
                ssg = ssg || (f.known && f.addressMark == kAddress13);
                continue;
            }
            const auto put = [&](std::initializer_list<uint8_t> bytes) {
                for (const auto b : bytes) clean[e][at[e]++] = b;
            };
            const bool is16 = f.encoding == Encoding::SixAndTwo;
            at[e] += 5;
            put({0xD5, 0xAA, is16 ? uint8_t(0x96) : uint8_t(0xB5)});
            for (std::size_t k = 0; k < kAddressPairs; ++k) put({nib[f.address + k]});
            put({0xDE, 0xAA, 0xEB});
            at[e] += 5;
            put({0xD5, 0xAA, 0xAD});
            for (std::size_t k = 0; k < dataNibbles(f.encoding); ++k)
                put({is16 ? kSixAndTwo[six[nib[f.data + k]]] : nib[f.data + k]});
            put({0xDE, 0xAA, 0xEB});
            altered = altered || !f.known;
        }
        for (std::size_t e = 0; e < 2; ++e) {
            if (!fresh[e]) continue;
            uint8_t decoded[16][256] = {};
            uint32_t mask = 0;
            if (e == 0) decodeNibbles(clean[e], track, decoded, &mask);
            else decodeNibbles13(clean[e], track, decoded, &mask);
            fresh[e] &= mask;
            for (std::size_t s = 0; s < 16; ++s)
                if (fresh[e] & (1u << s)) std::copy_n(decoded[s], 256, all[e][track].bytes[s].begin());
        }
        for (std::size_t e = 0; e < 3; ++e) {
            all[e][track].mask |= fresh[e];
            for (uint32_t m = fresh[e]; m; m &= m - 1) ++count[e];
        }
    };
    Inverse ownInverse{};
    for (int track = 0; track < kTracks; ++track) {
        const auto turnEnd = readTrack(track, nib);
        take(track, findSectors(nib, 0, turnEnd, track), kSixInverse);
        if (track == 0 && (all[0][0].mask & (1u << 7))) {
            // [C] Some disks keep DOS's marks and change the 64 bytes of the
            // 6-and-2 table (Bolo, Gertrude's Puzzles, Infiltrator...): track 0,
            // which the boot PROM reads, is standard and holds the disk's table
            // where DOS 3.3's boot image has its own, $BA29 (DOS sector 4, the
            // physical sector 7, offset $29). Measured on the woz-a-day images.
            std::copy_n(all[0][0].bytes[7].begin() + 0x29, own.size(), own.begin());
            std::array<bool, 256> seen{};
            ownTable = own != kSixAndTwo && std::all_of(own.begin(), own.end(), [&](uint8_t b) {
                const bool fresh = b >= 0x80 && !seen[b];
                seen[b] = true;
                return fresh;
            });
            if (ownTable) ownInverse = invert(own);
        }
        if (ownTable && all[0][track].mask != 0xFFFF)
            take(track, findSectors(nib, 0, turnEnd, track, ownInverse), ownInverse);
    }
    // A few 4-and-4 sectors on a disk that is mostly something else (Microsoft
    // Decathlon has eight) do not make it one of the 10-sector disks.
    if (count[2] * 2 < kTracks * 10u) count[2] = 0;
    const auto best = static_cast<std::size_t>(std::max_element(count.begin(), count.end()) - count.begin());
    if (!count[best]) { error = "No sector of this disk could be read"; return false; }
    const unsigned stride = pom2::gcr::sectorsPerTrack(static_cast<Encoding>(best));
    sectors.assign(kTracks*stride*256, 0);
    present.assign(kTracks*stride, false);
    for (int track = 0; track < kTracks; ++track)
        for (unsigned s = 0; s < stride; ++s) {
            if (!(all[best][track].mask & (1u << s))) continue;
            const unsigned unit = track*stride + (stride == 16 ? kDos33LogicalForPhysical[s] : s);
            std::copy_n(all[best][track].bytes[s].begin(), 256, sectors.begin()+unit*256);
            present[unit] = true;
        }
    if (layout) {
        layout->clear();
        if (stride == 10) *layout = nibblesAway ? "Nibbles Away II" : ssg ? "SSG" : "4-and-4 sectors";
        else if (ownTable) *layout = "own nibble table";
        else if (altered) *layout = "altered sector marks";
    }
    return true;
}

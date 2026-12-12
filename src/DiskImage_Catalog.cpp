// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// DiskImage::catalogSectors — the sectors of a nibble or WOZ image, read for
// a catalog without mounting it (RDOS's 13-sector marks included). Its own
// translation unit so DiskImage.cpp does not grow (R0,
// docs/decisions/project-scope.md).

#include "DiskImage.h"

#include <algorithm>
#include <cmath>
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
                           std::vector<bool>& present, std::string& error)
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
    unsigned stride = 0;
    // Track 1 holds the RDOS catalog and identifies its physical encoding.
    for (int step = 0; step < kTracks; ++step) {
        const int track = step < 2 ? 1-step : step;
        TrackBuffer buffer;
        buffer.fill(0xff);
        if (nibbleImage) {
            std::copy_n(image.begin() + payloadOffset + track*trackBytes, trackBytes, buffer.begin());
        } else {
            auto bits = disk->bitStream[track*4];
            if (bits.empty()) {
                // A FLUX track of a WOZ 2.1 has no bit stream: its cells from
                // the spacing of the transitions (8 LSS cycles a cell).
                const auto& flux = disk->fluxEvents(track*4);
                int last = flux.empty() ? 0 : flux.back() - disk->trackPeriod(track*4);
                for (const int t : flux) {
                    for (int k = std::max(1, static_cast<int>(std::lround((t - last) / 8.0))); k > 1; --k)
                        bits.push_back(0);
                    bits.push_back(1);
                    last = t;
                }
            }
            std::vector<uint8_t> nib;
            uint8_t latch = 0;
            for (int revolution = 0; revolution < 2; ++revolution) {
                for (auto bit : bits) {
                    latch = uint8_t(latch*2 + bit);
                    if (latch & 128) {
                        if (revolution) nib.push_back(latch);
                        latch = 0;
                    }
                }
            }
            // Place padding in a sync gap so a field crossing bit zero stays intact.
            const auto gap = std::adjacent_find(nib.begin(), nib.end(),
                [](uint8_t a, uint8_t b) { return a == 255 && b == 255; });
            if (gap != nib.end() && nib.size() <= buffer.size()) {
                std::rotate(nib.begin(), gap+1, nib.end());
                std::copy(nib.begin(), nib.end(), buffer.begin());
            }
        }
        uint8_t decoded[16][256] = {};
        uint32_t mask = 0;
        if (stride != 16) decodeNibbles13(buffer, track, decoded, &mask, true);
        if (!stride) {
            stride = mask ? 13 : 16;
            sectors.assign(kTracks*stride*256, 0);
            present.assign(kTracks*stride, false);
        }
        if (stride == 16) decodeNibbles(buffer, track, decoded, &mask);
        if (!step && !(mask & 1)) { error = "Cannot decode catalog track"; return false; }
        for (unsigned s = 0; s < stride; ++s) {
            if (!(mask & (1u << s))) continue;
            const unsigned unit = track*stride + (stride == 13 ? s : kDos33LogicalForPhysical[s]);
            std::copy_n(decoded[s], 256, sectors.begin()+unit*256);
            present[unit] = true;
        }
    }
    return true;
}

// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "CaptureBlocks.h"
#include "Disk35Bitstream.h"
#include "Disk35Image.h"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>

namespace pom2 {

bool isCapture35(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() < 12) return false;
    if (!std::memcmp(bytes.data(), "MOOF", 4)) return true;
    if (std::memcmp(bytes.data(), "WOZ", 3)) return false;
    // [B] WOZ 2.1 reference: INFO is the first chunk, at offset 12; its second
    // byte is the disk type, 2 = 3.5" (applesaucefdc.com/woz/reference2).
    return bytes.size() >= 22 && !std::memcmp(bytes.data() + 12, "INFO", 4) && bytes[21] == 2;
}

bool captureBlocks35(std::vector<uint8_t> capture, std::vector<uint8_t>& blocks,
                     std::vector<bool>& present, std::string& error)
{
    auto disk = std::make_unique<Disk35Image>();
    disk->setMfmCapable(true);
    // No path: nothing is claimed on the host and nothing can be saved.
    if (!disk->loadPrepared(std::move(capture), "", true)) { error = disk->lastError(); return false; }
    const std::size_t count = disk->blockCount();
    const bool mfm = disk->kind() == Disk35Image::ImageKind::Moof1440k;
    blocks.assign(count * Disk35Image::kBlockBytes, 0);
    present.assign(count, false);
    for (int track = 0; track < Disk35Image::kTracks; ++track)
        for (int head = 0; head < disk->headCount(); ++head) {
            const auto* cells = disk->originalBitCells(track, head);
            if (!cells) continue;
            decodeTrackSectors(*cells, disk->originalFluxTicks(track, head), disk->trackPeriod125ns(track, head),
                               disk->bitTiming125ns(), mfm, track, head, [&](int sector, const uint8_t* data) {
                const int block = disk->blockIndexFor(track, head, sector);
                if (block < 0 || static_cast<std::size_t>(block) >= count) return;
                std::copy_n(data, Disk35Image::kBlockBytes,
                            blocks.begin() + static_cast<std::ptrdiff_t>(block) * Disk35Image::kBlockBytes);
                present[static_cast<std::size_t>(block)] = true;
            });
        }
    if (std::find(present.begin(), present.end(), true) == present.end()) {
        error = "No sector of this disk could be read";
        return false;
    }
    return true;
}

}

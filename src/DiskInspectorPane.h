// POM2 — GPL-3.0-or-later
#pragma once

#include "BlockVolumeMap.h"
#include "DiskInspectorView.h"
#include "HeadTrail.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {
struct DiskInspectorPane {
    int drive = -1;
    std::string path;
    int capturedId = -1;        // the device `counts` / `counts1` were captured from
    /// "Drive in use": the pane follows the device being accessed
    /// (diskview::follow); off, `drive` is pinned.
    bool follow = false;
    unsigned int texture = 0;   // the surface (side 0), or the block map (blockMap)
    unsigned int texture1 = 0;  // a two-sided 3.5" medium's side 1
    bool colorTexture = true;
    int trackStep = 4;
    std::vector<unsigned> counts;    // side 0 (a 5.25" disk's only side)
    std::vector<unsigned> counts1;   // side 1 of a two-sided 3.5" medium
    // A 3.5" medium: whether the surfaces are the nominal layout of a block
    // image, not a capture.
    bool nominal = false;
    uint32_t blockCount = 0;
    int interleave = 4;   // the nominal layout's (Disk35Image::gcrFormat)
    // A block device: its trail, copied each frame, and the pooled map.
    bool blockMap = false;
    BlockTrail::View blocks;
    // What the blocks hold (BlockVolumeMap.h), and its colours pooled to the
    // map's cells — remade when the volume map, the size or Color changes.
    diskview::BlockVolumeScan volume;
    std::vector<diskview::Rgb> base;
    uint64_t baseGeneration = 0;
    int baseW = 0, baseH = 0;
    bool baseColor = true;
    std::vector<diskview::BlockCell> pooled;
    std::vector<uint32_t> pixels;
    // Pane 0 only: a block device is being observed (HeadTrail.h), so the
    // frame the window closes has to let it go.
    bool observing = false;
};
} // namespace pom2

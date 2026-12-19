// POM2 — GPL-3.0-or-later
#pragma once

#include "BlockVolumeMap.h"
#include "DiskFormatMap.h"
#include "DiskInspectorView.h"
#include "DiskSurface35.h"
#include "HeadTrail.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {
struct DiskInspectorPane {
    int drive = -1;
    std::string path;
    int capturedId = -1;        // the device the surface was captured from
    uint64_t capturedMedia = 0;
    /// "Drive in use": the pane follows the device being accessed
    /// (diskview::follow); off, `drive` is pinned.
    bool follow = false;
    unsigned int texture = 0;   // the surface (side 0), or the block map (blockMap)
    unsigned int texture1 = 0;  // a two-sided 3.5" medium's side 1
    bool colorTexture = true;
    int trackStep = 4;
    std::vector<unsigned> counts;    // a 5.25" disk's surface
    /// What RWTS would read of each slice of `counts` (DiskFormatMap.h),
    /// and whether the texture shows it ("Formats").
    std::vector<surface::FormatSlice> formats;
    bool formatsTexture = false;
    // Raw FLUX snapshot for the selected track.
    bool showTiming = false;
    bool requestTiming = false;
    int timingDrive = -1;
    uint64_t timingMedia = 0;
    int timingTrack = -1;
    std::string timingPath;
    std::vector<int> timingTracks;
    diskview::FluxTiming timing;
    // A 3.5" medium's (DiskSurface35.h), and what its textures were made from.
    diskview::Surface35Scan surface35;
    uint64_t madeSurface = 0, madeVolume = 0;
    bool madeContents = false, madeColor = false, made35 = false;
    // The exact allocation view. Disk II uses the saved sector image;
    // 3.5-inch drives and block devices use the live scan below.
    int allocationDrive = -1;
    std::string allocationPath;
    uint64_t allocationMedia = 0;
    bool allocationLoaded = false;
    int allocationBlock = -1;
    std::vector<uint8_t> sectorImage;
    diskview::BlockVolumeScan sectorVolume;
    // A block device: its trail, copied each frame, and the pooled map.
    bool blockMap = false;
    BlockTrail::View blocks;
    // What the blocks of a block device or a 3.5" disk hold (BlockVolumeMap.h),
    // and its colours pooled to the block map's cells — remade when the volume map, the size or Color changes.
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

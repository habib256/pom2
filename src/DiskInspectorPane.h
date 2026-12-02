// POM2 — GPL-3.0-or-later
#pragma once

#include "DiskInspectorView.h"
#include "HeadTrail.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {
struct DiskInspectorPane {
    int drive = -1;
    std::string path;
    unsigned int texture = 0;   // the surface, or the block map (blockMap)
    bool colorTexture = true;
    int trackStep = 4;
    std::vector<unsigned> counts;
    // A 3.5" medium: the side shown (chosen, not following the head: an 800K
    // read alternates sides track by track), the side `counts` holds, and
    // whether it is the nominal layout of a block image.
    int side = 0;
    int countsSide = 0;
    bool nominal = false;
    uint32_t blockCount = 0;
    int interleave = 4;   // the nominal layout's (Disk35Image::gcrFormat)
    // A block device: its trail, copied each frame, and the pooled map.
    bool blockMap = false;
    BlockTrail::View blocks;
    std::vector<diskview::BlockCell> pooled;
    std::vector<uint32_t> pixels;
    // Pane 0 only: a block device is being observed (HeadTrail.h), so the
    // frame the window closes has to let it go.
    bool observing = false;
};
} // namespace pom2

// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// DiskInspectorPaint — the Disk Inspector's ImGui / GL painting: textures,
// the head and its trail as rings over a surface, the block map of a block
// device. The rules they paint by are DiskInspectorView's (GL-free, tested);
// the window (MainWindow_DiskInspector.cpp) decides what goes in each pane.

#ifndef POM2_DISK_INSPECTOR_PAINT_H
#define POM2_DISK_INSPECTOR_PAINT_H

#include "DiskInspectorDevices.h"
#include "DiskInspectorPane.h"
#include "DiskInspectorView.h"
#include "HeadTrail.h"
#include "imgui.h"

#include <cstdint>
#include <string>
#include <vector>

namespace pom2::inspector {

/// One drive as the window draws it this frame, read under the lock.
struct DriveView {
    int id = -1;
    Kind kind = Kind::Floppy525;
    std::string label, path;
    bool loaded = false;
    int pos = 0;              // the head: quarter-track (5.25") or track * 2 + side (3.5")
    float turn = -1.f;        // its angle in turns; < 0: not drawn
    bool estimated = false;   // 5.25": the angle comes from the nibble cursor
    bool spinning = false, writing = false;
    bool headKnown = false;   // there is a head to draw
    bool derived = false;     // 3.5": the head stands for the last block served
    uint32_t blockCount = 0;
    int sides = 2;
    HeadTrail::View trail;
};

namespace paint {
void uploadRgba(unsigned int& texture, const void* pixels, int w, int h, bool smooth);
void uploadSurface(unsigned int& texture, const std::vector<unsigned>& counts, bool color);
/// A 3.5" medium's two trails, the mechanism's and the blocks', as one.
void merge(HeadTrail::View& into, const HeadTrail::View& from);
ImU32 colour(diskview::Rgb c, float alpha);
/// "head over it 0.4 s ago / written 1.2 s ago" lines for a tooltip.
std::string ages(const HeadTrail::View& t, int pos);
/// The trail as rings, read under write, each fading with its age; the track
/// under a turning head is drawn as now. `side`: the 3.5" side shown.
void drawTrail(ImDrawList* draw, ImVec2 c, float radius, const DriveView& d, int side,
               diskview::Rgb read, diskview::Rgb write);
void drawHead(ImDrawList* draw, ImVec2 c, float radius, const DriveView& d);
/// The block map: the volume's blocks row by row, max-pooled when there are
/// more of them than pixels, each lit in the read and write colours.
void drawBlockMap(DiskInspectorPane& pane, const DriveView& d, diskview::Rgb read, diskview::Rgb write);
}  // namespace paint

}  // namespace pom2::inspector

#endif  // POM2_DISK_INSPECTOR_PAINT_H

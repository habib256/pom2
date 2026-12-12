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
// the window (DiskInspector_ImGui.cpp) decides what goes in each pane.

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

namespace paint {
void uploadRgba(unsigned int& texture, const void* pixels, int w, int h, bool smooth, bool mipmaps = false);
/// A 5.25" surface; `formats`, when given, paints what RWTS would not read
/// in the warm scales (DiskFormatMap.h).
void uploadSurface(unsigned int& texture, const std::vector<unsigned>& counts, bool color,
                   const std::vector<surface::FormatSlice>* formats = nullptr);
/// A 3.5" medium's two trails, the mechanism's and the blocks', as one.
void merge(HeadTrail::View& into, const HeadTrail::View& from);
ImU32 colour(diskview::Rgb c, float alpha);
/// "head over it 0.4 s ago / written 1.2 s ago" lines for a tooltip.
std::string ages(const diskview::TrailTime& time, const HeadTrail::View& t, int pos);
/// The trail as rings, read under write, each fading with its age; the track
/// under a turning head is drawn as now. `side`: the 3.5" side shown.
void drawTrail(ImDrawList* draw, ImVec2 c, float radius, const DriveView& d, int side,
               diskview::Rgb read, diskview::Rgb write, const diskview::TrailTime& time);
/// The head's track as a ring, and its angle as a dot when known. A 3.5"
/// drive's two heads move together: the head not in use (`active` false) is
/// its ring only, dimmed.
void drawHead(ImDrawList* draw, ImVec2 c, float radius, const DriveView& d, bool active = true);
/// A 3.5" medium's sides as textures, remade when the surface, what its blocks
/// hold or the choice of picture changed.
void upload35(DiskInspectorPane& pane, bool contents, bool color);
/// The legend of volumeColour's colours with their block counts, in as many
/// columns as `width` holds.
void drawVolumeLegend(const diskview::BlockVolumeMap& map, bool finished, bool color, float width);
/// Height of the finished ProDOS legend, including spacing after its rows.
float volumeLegendHeight(const diskview::BlockVolumeMap& map, float width);
/// "Directory /VOL/DIR", "/VOL/FILE, from byte ...": what a block holds.
std::string holds(const diskview::BlockVolumeMap& map, uint32_t block);
const diskview::BlockVolumeScan* allocationFor(DiskInspectorPane& pane, const DriveView& drive);
/// One cell per ProDOS block, with live activity for block devices.
void drawAllocation(DiskInspectorPane& pane, const diskview::BlockVolumeScan& scan,
                    const diskview::TrailTime* time, diskview::Rgb read, diskview::Rgb write);
/// The live block view for disks with no recognised ProDOS allocation.
void drawBlockMap(DiskInspectorPane& pane, const DriveView& d, diskview::Rgb read, diskview::Rgb write,
                  const diskview::TrailTime& time, bool color);
}  // namespace paint

}  // namespace pom2::inspector

#endif  // POM2_DISK_INSPECTOR_PAINT_H

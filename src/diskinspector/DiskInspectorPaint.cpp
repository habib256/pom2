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

#include "DiskInspectorPaint.h"

#include "BlockVolumeMap.h"
#include "DiskImage.h"
#include "DiskSurface35.h"
#include "DiskSurfaceMap.h"
#include "ToolGraphics.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace pom2::inspector::paint {

void uploadSurface(unsigned int& texture, const std::vector<unsigned>& counts, bool color,
                   const std::vector<surface::FormatSlice>* formats)
{
    constexpr int size = 768;
    const auto pixels = surface::raster(counts, size, color, formats);
    toolgraphics::uploadRgba(texture, pixels.data(), size, size, true);
}

ImU32 colour(diskview::Rgb c, float alpha)
{
    return IM_COL32(c.r, c.g, c.b, static_cast<int>(std::clamp(alpha, 0.f, 1.f) * 235.f));
}

std::string ages(const diskview::TrailTime& time, const HeadTrail::View& t, int pos)
{
    std::string s;
    char line[64];
    const double r = time.ageSeconds(t.read[static_cast<std::size_t>(pos)]);
    const double w = time.ageSeconds(t.write[static_cast<std::size_t>(pos)]);
    if (r >= 0) { std::snprintf(line, sizeof line, "\nhead over it %.1f s ago", r); s += line; }
    if (w >= 0) { std::snprintf(line, sizeof line, "\nwritten %.1f s ago", w); s += line; }
    return s;
}

// See DiskInspectorPaint.h (drawTrail).
void drawTrail(ImDrawList* draw, ImVec2 c, float radius, const DriveView& d, int side,
               diskview::Rgb read, diskview::Rgb write, const diskview::TrailTime& time)
{
    const bool is35 = d.kind == Kind::Floppy35;
    const int slots = is35 ? diskview::kTracks35 : DiskImage::kQuarterTracks;
    // At least 2.5 px: one 3.5" track of a 300 px disc is under 1.5 px.
    const float thick = std::max(2.5f, radius * diskview::ringWidth(slots) * 2.f);
    for (int p = 0; p < HeadTrail::kPositions; ++p) {
        if (is35 && p % 2 != side) continue;
        const bool live = d.spinning && p == d.pos;
        const auto at = static_cast<std::size_t>(p);
        const float r = live ? 1.f : time.level(d.trail.read[at]);
        const float w = live && d.writing ? 1.f : time.level(d.trail.write[at]);
        if (r <= 0 && w <= 0) continue;
        const float ring = radius * diskview::ringRadius(is35 ? p / 2 : p, slots);
        if (r > 0) draw->AddCircle(c, ring, colour(read, .32f * r), 0, thick);
        if (w > 0) draw->AddCircle(c, ring, colour(write, .32f * w), 0, thick);
    }
}

// Resolve the angular samples against the same snapshot used for the
// surface. One stroke per field, even when the CPU polled hundreds of times.
void drawSectors(ImDrawList* draw, ImVec2 c, float radius, const DriveView& d, int side,
                 const DiskInspectorPane& pane, diskview::Rgb read, diskview::Rgb write,
                 const diskview::TrailTime& time)
{
    const bool sony = d.kind == Kind::Floppy35;
    const int slots = sony ? diskview::kTracks35 : DiskImage::kQuarterTracks;
    struct Mark { diskview::Arc arc; uint32_t at = 0; bool writing = false; };
    std::map<std::pair<int, int>, Mark> marks;
    for (const auto& a : d.trail.accesses) {
        if (sony && a.pos % 2 != side) continue;
        const int pos = sony ? a.pos / 2 : a.pos;
        diskview::Arc arc;
        int key = a.index;
        if (sony) {
            arc = diskview::sectorArc35(pos, a.index, d.blockCount, d.interleave);
        } else {
            const int row = pane.trackStep == 1 ? pos : DiskImage::wholeTrackOf(pos);
            const int bin = (2 * a.index + 1) * surface::bins / (2 * HeadTrail::angularBins);
            const auto field = surface::dataArc(pane.formats, row, bin);
            key = field.start;
            arc = {float(field.start) / surface::bins, float(field.length) / surface::bins};
        }
        if (arc.length <= 0) continue;
        auto& m = marks[{pos, key}];
        if (a.at > m.at || (a.at == m.at && a.writing)) m = {arc, a.at, a.writing};
    }
    for (const auto& [where, m] : marks) {
        const float level = time.level(m.at);
        if (level <= 0) continue;
        const float r = radius * diskview::ringRadius(where.first, slots);
        const float start = (m.arc.start - .25f) * surface::tau;
        draw->PathArcTo(c, r, start, start + m.arc.length * surface::tau);
        draw->PathStroke(colour(m.writing ? write : read, level), std::max(4.f, radius * .016f));
    }
}

void drawHead(ImDrawList* draw, ImVec2 c, float radius, const DriveView& d, bool active)
{
    const bool is35 = d.kind == Kind::Floppy35;
    const float ring = radius * diskview::ringRadius(is35 ? d.pos / 2 : d.pos,
                                               is35 ? diskview::kTracks35 : DiskImage::kQuarterTracks);
    if (!active) {
        draw->AddCircle(c, ring, IM_COL32(255, 255, 255, 60), 0, 1.f);
        return;
    }
    // Dark under light, so it reads on a pale surface (a block image's
    // nominal layout is mostly bright data fields) as on a dark one.
    draw->AddCircle(c, ring, IM_COL32(23, 30, 39, 200), 0, 3.5f);
    draw->AddCircle(c, ring, IM_COL32(255, 255, 255, 200), 0, 1.5f);
    if (d.turn < 0) return;
    const float angle = d.turn * surface::tau;
    const ImVec2 head{c.x + ring * std::sin(angle), c.y - ring * std::cos(angle)};
    const float dot = ImGui::GetFontSize() * .32f;
    draw->AddCircleFilled(head, dot + 2, IM_COL32(23, 30, 39, 255));
    draw->AddCircleFilled(head, dot, d.derived ? IM_COL32(255, 196, 91, 255) : IM_COL32(255, 113, 91, 255));
    draw->AddCircle(head, dot, IM_COL32_WHITE);
}

void upload35(DiskInspectorPane& pane, bool contents, bool color)
{
    const auto& s = pane.surface35.surface();
    if (pane.made35 && pane.madeSurface == pane.surface35.generation() && pane.madeContents == contents &&
        pane.madeColor == color && (!contents || pane.madeVolume == pane.volume.generation()))
        return;
    constexpr int size = 768;
    for (int side = 0; side < s.sides; ++side) {
        const auto pixels = contents ? diskview::rasterContents35(s, side, pane.volume.map(), size, color)
                                     : diskview::rasterFlux35(s, side, size, color);
        toolgraphics::uploadRgba(side ? pane.texture1 : pane.texture, pixels.data(), size, size, true);
    }
    pane.made35 = true;
    pane.madeSurface = pane.surface35.generation();
    pane.madeVolume = pane.volume.generation();
    pane.madeContents = contents;
    pane.madeColor = color;
}

static int volumeLegendColumns(float width)
{
    return std::max(1, static_cast<int>(width / (ImGui::GetFontSize() * 11.f)));
}

float volumeLegendHeight(const diskview::BlockVolumeMap& map, float width)
{
    const auto first = map.counts.begin() + static_cast<int>(diskview::BlockUse::Boot);
    const int entries = static_cast<int>(std::count_if(first, map.counts.end(), [](auto count) { return count != 0; }));
    const int columns = volumeLegendColumns(width);
    return (1 + (entries + columns - 1) / columns) * ImGui::GetTextLineHeightWithSpacing();
}

// See DiskInspectorPaint.h (drawVolumeLegend).
void drawVolumeLegend(const diskview::BlockVolumeMap& map, bool finished, bool color, float width)
{
    if (!map.prodos) {
        ImGui::TextDisabled("No ProDOS volume: contents only");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Each block is brighter the more different bytes it holds:\n"
                              "blank blocks dark blue, text blue, programs green, packed data gold.");
        return;
    }
    ImGui::TextUnformatted(map.path(0).c_str());
    if (!finished) {
        ImGui::TextDisabled("Reading the volume...");
        return;
    }
    const float h = ImGui::GetTextLineHeight();
    const float item = ImGui::GetFontSize() * 11.f;
    const int columns = volumeLegendColumns(width);
    int shown = 0;
    for (int u = static_cast<int>(diskview::BlockUse::Boot); u < static_cast<int>(diskview::BlockUse::Count); ++u) {
        const uint32_t count = map.counts[static_cast<std::size_t>(u)];
        if (count == 0) continue;
        const auto use = static_cast<diskview::BlockUse>(u);
        if (shown % columns) ImGui::SameLine(static_cast<float>(shown % columns) * item);
        ++shown;
        auto c = diskview::useColour(use);
        if (!color) {
            const auto grey = static_cast<uint8_t>((c.r * 77u + c.g * 150u + c.b * 29u) / 256u);
            c = {grey, grey, grey};
        }
        const auto at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled({at.x, at.y + h * .2f}, {at.x + h * .7f, at.y + h * .85f},
                                                  IM_COL32(c.r, c.g, c.b, 255));
        ImGui::GetWindowDrawList()->AddRect({at.x, at.y + h * .2f}, {at.x + h * .7f, at.y + h * .85f},
                                            IM_COL32(255, 255, 255, 60));
        ImGui::Dummy({h * .7f, h});
        ImGui::SameLine();
        ImGui::Text("%s", diskview::blockUseName(use));
        ImGui::SameLine();
        ImGui::TextDisabled("%u", count);
    }
}

// See DiskInspectorPaint.h (holds).
std::string holds(const diskview::BlockVolumeMap& map, uint32_t b)
{
    if (b >= map.use.size()) return {};
    using U = diskview::BlockUse;
    const U use = map.use[b];
    const std::string path = map.path(map.owner[b]);
    char off[32];
    switch (use) {
        case U::Directory: return "Directory " + path;
        case U::Index:     return "Index of " + path;
        case U::Program: case U::Text: case U::Picture: case U::Data:
            std::snprintf(off, sizeof off, "\nfrom byte $%06X", map.ordinal[b] * 512u);
            return path + off;
        case U::Unknown:
            if (map.variety[b] == 0) return {};
            std::snprintf(off, sizeof off, "%s", map.variety[b] == 1 ? "Blank" : "Holds data");
            return off;
        default: return diskview::blockUseName(use);
    }
}
// The block map: the volume's blocks row by row, max-pooled when there are
// more of them than pixels, each lit in the read and write colours.
void drawBlockMap(DiskInspectorPane& pane, const DriveView& d, diskview::Rgb read, diskview::Rgb write,
                  const diskview::TrailTime& time, bool color)
{
    // The first frame a pane shows a device, it is not observed yet: draw
    // its blocks unlit rather than nothing.
    if (pane.blocks.read.size() != d.blockCount) {
        pane.blocks.read.assign(d.blockCount, 0);
        pane.blocks.write.assign(d.blockCount, 0);
        pane.blocks.last = -1;
    }
    const auto n = static_cast<uint32_t>(pane.blocks.read.size());
    if (n == 0) {
        ImGui::TextWrapped("%s", d.label.c_str());
        return;
    }
    const int cols = diskview::blockMapColumns(n);
    const int rows = static_cast<int>((n + static_cast<uint32_t>(cols) - 1) / static_cast<uint32_t>(cols));
    // As wide as the pane, but no taller than leaves room for the controls
    // under it (a 32 MiB volume's map is square).
    const auto avail = ImGui::GetContentRegionAvail();
    const float room = std::max(8 * ImGui::GetFrameHeightWithSpacing(),
                                avail.y - 7.2f * ImGui::GetFrameHeightWithSpacing());
    // The legend goes beside the map when the pane is wide enough for both.
    const float legend = ImGui::GetFontSize() * 11.f;
    const float w = std::max(1.f, std::min(avail.x, room * static_cast<float>(cols) / static_cast<float>(rows)));
    const float h = w * static_cast<float>(rows) / static_cast<float>(cols);
    const int outW = std::min(cols, std::max(1, static_cast<int>(w)));
    const int outH = std::min(rows, std::max(1, static_cast<int>(h)));
    // A block once touched keeps a faint tint: the map remembers the blocks
    // the guest used since the window began showing it.
    diskview::poolBlocks(pane.blocks.read, pane.blocks.write, time, cols, outW, outH, pane.pooled, 0.16f);
    if (w / static_cast<float>(outW) < 3.f) diskview::dilateBlocks(pane.pooled, outW, outH);
    const auto& volume = pane.volume.map();
    if (pane.baseGeneration != pane.volume.generation() || pane.baseW != outW || pane.baseH != outH ||
        pane.baseColor != color || pane.base.size() != pane.pooled.size()) {
        diskview::poolVolume(volume, cols, outW, outH, color, pane.base);
        pane.baseGeneration = pane.volume.generation();
        pane.baseW = outW;
        pane.baseH = outH;
        pane.baseColor = color;
        // Not scanned yet (the first frame a pane shows the device).
        if (pane.base.size() != pane.pooled.size()) pane.base.assign(pane.pooled.size(), {58, 66, 84});
    }
    pane.pixels.resize(pane.pooled.size());
    for (std::size_t i = 0; i < pane.pooled.size(); ++i)
        pane.pixels[i] = diskview::blockColour(pane.pooled[i], pane.base[i], read, write);
    toolgraphics::uploadRgba(pane.texture, pane.pixels.data(), outW, outH, false);
    pane.blockMap = true;
    pane.made35 = false;   // the texture is the map now
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::Image(static_cast<ImTextureID>(pane.texture), ImVec2(w, h));
    // The block served last, ringed while fresh: one block of a 32 MiB
    // volume is under 3 px.
    if (pane.blocks.last >= 0 && pane.blocks.last < static_cast<int64_t>(n)) {
        const auto b = static_cast<uint32_t>(pane.blocks.last);
        const float lv = time.level(pane.blocks.lastWrite ? pane.blocks.write[b] : pane.blocks.read[b]);
        if (lv > 0) {
            const float cw = w / static_cast<float>(cols), ch = h / static_cast<float>(rows);
            const ImVec2 at{pos.x + (static_cast<float>(b % static_cast<uint32_t>(cols)) + .5f) * cw,
                            pos.y + (static_cast<float>(b / static_cast<uint32_t>(cols)) + .5f) * ch};
            const float r = std::max({7.f, cw, ch});
            const auto rgb = pane.blocks.lastWrite ? write : read;
            ImGui::GetWindowDrawList()->AddRect({at.x - r, at.y - r}, {at.x + r, at.y + r},
                                                colour(rgb, lv), 0, 0, 2.5f);
        }
    }
    const bool hovered = ImGui::IsItemHovered();
    const bool beside = avail.x - w >= legend + ImGui::GetStyle().ItemSpacing.x * 2;
    if (beside) {
        ImGui::SameLine();
        ImGui::BeginGroup();
        drawVolumeLegend(volume, pane.volume.finished(), color, legend);
        ImGui::EndGroup();
    }
    if (hovered) {
        const auto m = ImGui::GetMousePos();
        const int col = std::clamp(static_cast<int>((m.x - pos.x) / w * cols), 0, cols - 1);
        const int row = std::clamp(static_cast<int>((m.y - pos.y) / h * rows), 0, rows - 1);
        const auto b = static_cast<uint32_t>(row * cols + col);
        if (b < n) {
            std::string tip = "Block " + std::to_string(b);
            char hex[16];
            std::snprintf(hex, sizeof hex, " ($%04X)", b);
            tip += hex;
            if (const auto what = holds(volume, b); !what.empty()) tip += "\n" + what;
            const double r = time.ageSeconds(pane.blocks.read[b]);
            const double wr = time.ageSeconds(pane.blocks.write[b]);
            char line[64];
            if (r >= 0) { std::snprintf(line, sizeof line, "\nread %.1f s ago", r); tip += line; }
            if (wr >= 0) { std::snprintf(line, sizeof line, "\nwritten %.1f s ago", wr); tip += line; }
            ImGui::SetTooltip("%s", tip.c_str());
        }
    }
    if (!beside) drawVolumeLegend(volume, pane.volume.finished(), color, avail.x);
    ImGui::TextWrapped("%s", d.label.c_str());
    ImGui::TextDisabled("%u blocks, %d a row%s", n, cols, outW < cols || outH < rows ? ", pooled" : "");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A block device has no geometry POM2 models: this is the volume's blocks\n"
                          "in order, not a platter. Smaller than the volume, each pixel keeps\n"
                          "the average colour of what its blocks hold and their freshest read\n"
                          "and write. Brighter: more different bytes. A block touched since the\n"
                          "map began keeps a faint tint after its mark has faded.");
    if (pane.blocks.last >= 0)
        ImGui::TextDisabled("Last: block %lld %s", static_cast<long long>(pane.blocks.last),
                            pane.blocks.lastWrite ? "written" : "read");
    else
        ImGui::TextDisabled("No access yet");
}

}  // namespace pom2::inspector::paint

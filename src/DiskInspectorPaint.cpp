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

#include "DiskImage.h"
#include "DiskSurfaceMap.h"
#include "Pom2GL.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace pom2::inspector::paint {

void uploadRgba(unsigned int& texture, const void* pixels, int w, int h, bool smooth)
{
    GLint previous;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    if (!texture) glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    const GLint filter = smooth ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, previous);
}

void uploadSurface(unsigned int& texture, const std::vector<unsigned>& counts, bool color)
{
    constexpr int size = 768;
    const auto pixels = surface::raster(counts, size, color);
    uploadRgba(texture, pixels.data(), size, size, true);
}

// A 3.5" medium's two trails, the mechanism's and the blocks', as one.
void merge(HeadTrail::View& into, const HeadTrail::View& from)
{
    for (std::size_t p = 0; p < into.read.size(); ++p) {
        into.read[p] = std::max(into.read[p], from.read[p]);
        into.write[p] = std::max(into.write[p], from.write[p]);
    }
}

ImU32 colour(diskview::Rgb c, float alpha)
{
    return IM_COL32(c.r, c.g, c.b, static_cast<int>(std::clamp(alpha, 0.f, 1.f) * 235.f));
}

std::string ages(const HeadTrail::View& t, int pos)
{
    std::string s;
    char line[64];
    const double r = diskview::stampAgeSeconds(t.read[static_cast<std::size_t>(pos)], t.now);
    const double w = diskview::stampAgeSeconds(t.write[static_cast<std::size_t>(pos)], t.now);
    if (r >= 0) { std::snprintf(line, sizeof line, "\nhead over it %.1f s ago", r); s += line; }
    if (w >= 0) { std::snprintf(line, sizeof line, "\nwritten %.1f s ago", w); s += line; }
    return s;
}

// The trail as rings, read under write, each fading with its age; the track
// under a turning head is drawn as now.
void drawTrail(ImDrawList* draw, ImVec2 c, float radius, const DriveView& d, int side,
               diskview::Rgb read, diskview::Rgb write)
{
    const bool is35 = d.kind == Kind::Floppy35;
    const int slots = is35 ? diskview::kTracks35 : DiskImage::kQuarterTracks;
    const float thick = std::max(1.5f, radius * diskview::ringWidth(slots) * (is35 ? 1.f : 2.f));
    for (int p = 0; p < HeadTrail::kPositions; ++p) {
        if (is35 && p % 2 != side) continue;
        const bool live = d.spinning && p == d.pos;
        const auto at = static_cast<std::size_t>(p);
        const float r = live ? 1.f : diskview::trailLevel(d.trail.read[at], d.trail.now);
        const float w = live && d.writing ? 1.f : diskview::trailLevel(d.trail.write[at], d.trail.now);
        if (r <= 0 && w <= 0) continue;
        const float ring = radius * diskview::ringRadius(is35 ? p / 2 : p, slots);
        if (r > 0) draw->AddCircle(c, ring, colour(read, r), 0, thick);
        if (w > 0) draw->AddCircle(c, ring, colour(write, w), 0, thick);
    }
}

void drawHead(ImDrawList* draw, ImVec2 c, float radius, const DriveView& d)
{
    const bool is35 = d.kind == Kind::Floppy35;
    const float ring = radius * diskview::ringRadius(is35 ? d.pos / 2 : d.pos,
                                               is35 ? diskview::kTracks35 : DiskImage::kQuarterTracks);
    draw->AddCircle(c, ring, IM_COL32(255, 255, 255, 118), 0, 1.f);
    if (d.turn < 0) return;
    const float angle = d.turn * surface::tau;
    const ImVec2 head{c.x + ring * std::sin(angle), c.y - ring * std::cos(angle)};
    const float dot = ImGui::GetFontSize() * .32f;
    draw->AddCircleFilled(head, dot + 2, IM_COL32(23, 30, 39, 255));
    draw->AddCircleFilled(head, dot, d.derived ? IM_COL32(255, 196, 91, 255) : IM_COL32(255, 113, 91, 255));
    draw->AddCircle(head, dot, IM_COL32_WHITE);
}

// The block map: the volume's blocks row by row, max-pooled when there are
// more of them than pixels, each lit in the read and write colours.
void drawBlockMap(DiskInspectorPane& pane, const DriveView& d, diskview::Rgb read, diskview::Rgb write)
{
    const auto n = static_cast<uint32_t>(pane.blocks.read.size());
    if (n == 0) {
        ImGui::TextWrapped("%s", d.label.c_str());
        return;
    }
    const int cols = diskview::blockMapColumns(n);
    const int rows = static_cast<int>((n + static_cast<uint32_t>(cols) - 1) / static_cast<uint32_t>(cols));
    const float w = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const float h = w * static_cast<float>(rows) / static_cast<float>(cols);
    const int outW = std::min(cols, std::max(1, static_cast<int>(w)));
    const int outH = std::min(rows, std::max(1, static_cast<int>(h)));
    diskview::poolBlocks(pane.blocks.read, pane.blocks.write, pane.blocks.now, cols, outW, outH, pane.pooled);
    pane.pixels.resize(pane.pooled.size());
    for (std::size_t i = 0; i < pane.pooled.size(); ++i)
        pane.pixels[i] = diskview::blockColour(pane.pooled[i], read, write);
    uploadRgba(pane.texture, pane.pixels.data(), outW, outH, false);
    pane.blockMap = true;
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::Image(static_cast<ImTextureID>(pane.texture), ImVec2(w, h));
    if (ImGui::IsItemHovered()) {
        const auto m = ImGui::GetMousePos();
        const int col = std::clamp(static_cast<int>((m.x - pos.x) / w * cols), 0, cols - 1);
        const int row = std::clamp(static_cast<int>((m.y - pos.y) / h * rows), 0, rows - 1);
        const auto b = static_cast<uint32_t>(row * cols + col);
        if (b < n) {
            std::string tip = "Block " + std::to_string(b);
            char hex[16];
            std::snprintf(hex, sizeof hex, " ($%04X)", b);
            tip += hex;
            const double r = diskview::stampAgeSeconds(pane.blocks.read[b], pane.blocks.now);
            const double wr = diskview::stampAgeSeconds(pane.blocks.write[b], pane.blocks.now);
            char line[64];
            if (r >= 0) { std::snprintf(line, sizeof line, "\nread %.1f s ago", r); tip += line; }
            if (wr >= 0) { std::snprintf(line, sizeof line, "\nwritten %.1f s ago", wr); tip += line; }
            ImGui::SetTooltip("%s", tip.c_str());
        }
    }
    ImGui::TextWrapped("%s", d.label.c_str());
    ImGui::TextDisabled("%u blocks, %d a row%s", n, cols, outW < cols || outH < rows ? ", pooled" : "");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A block device has no geometry POM2 models: this is the volume's blocks\n"
                          "in order, not a platter. Smaller than the volume, each pixel keeps\n"
                          "the freshest read and write of its blocks.");
    if (pane.blocks.last >= 0)
        ImGui::TextDisabled("Last: block %lld %s", static_cast<long long>(pane.blocks.last),
                            pane.blocks.lastWrite ? "written" : "read");
}

}  // namespace pom2::inspector::paint

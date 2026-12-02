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

// The trail as rings, read under write, each fading with its age; the track
// under a turning head is drawn as now.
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
        if (r > 0) draw->AddCircle(c, ring, colour(read, r), 0, thick);
        if (w > 0) draw->AddCircle(c, ring, colour(write, w), 0, thick);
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

// The block map: the volume's blocks row by row, max-pooled when there are
// more of them than pixels, each lit in the read and write colours.
void drawBlockMap(DiskInspectorPane& pane, const DriveView& d, diskview::Rgb read, diskview::Rgb write,
                  const diskview::TrailTime& time)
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
                                avail.y - 9 * ImGui::GetFrameHeightWithSpacing());
    const float w = std::max(1.f, std::min(avail.x, room * static_cast<float>(cols) / static_cast<float>(rows)));
    const float h = w * static_cast<float>(rows) / static_cast<float>(cols);
    const int outW = std::min(cols, std::max(1, static_cast<int>(w)));
    const int outH = std::min(rows, std::max(1, static_cast<int>(h)));
    // A block once touched keeps a faint tint: the map remembers the blocks
    // the guest used since the window began showing it.
    diskview::poolBlocks(pane.blocks.read, pane.blocks.write, time, cols, outW, outH, pane.pooled, 0.16f);
    if (w / static_cast<float>(outW) < 3.f) diskview::dilateBlocks(pane.pooled, outW, outH);
    pane.pixels.resize(pane.pooled.size());
    for (std::size_t i = 0; i < pane.pooled.size(); ++i)
        pane.pixels[i] = diskview::blockColour(pane.pooled[i], read, write);
    uploadRgba(pane.texture, pane.pixels.data(), outW, outH, false);
    pane.blockMap = true;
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
            const double r = time.ageSeconds(pane.blocks.read[b]);
            const double wr = time.ageSeconds(pane.blocks.write[b]);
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
                          "the freshest read and write of its blocks. A block touched since the\n"
                          "map began keeps a faint tint after its mark has faded.");
    if (pane.blocks.last >= 0)
        ImGui::TextDisabled("Last: block %lld %s", static_cast<long long>(pane.blocks.last),
                            pane.blocks.lastWrite ? "written" : "read");
    else
        ImGui::TextDisabled("No access yet");
}

}  // namespace pom2::inspector::paint

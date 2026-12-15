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

#include "DiskInspector_ImGui.h"

#include "Block512Backing.h"
#include "Disk35Image.h"
#include "DiskFormatMap.h"
#include "DiskIICard.h"
#include "DiskInspectorDevices.h"
#include "DiskInspectorPaint.h"
#include "DiskSurfaceMap.h"
#include "EmulationController.h"
#include "HeadTrail.h"
#include "MemoryHeatmap.h"
#include "MemoryHeatmapView.h"
#include "Pom2GL.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {
namespace {
using inspector::DriveView;
using inspector::Kind;
namespace dv = diskview;
using namespace inspector::paint;

constexpr const char* kFluxScale525 = "0 - 50+ transitions per 1/1024 turn";
constexpr const char* kFluxScale35 = "0 - 50+ transitions per 1/1024 turn (100+ on a 1.44 MB disk)";

// The Memory Heatmap's own read and write colours: one language for both tools.
dv::Rgb heatColour(int kind)
{
    const auto c = heatview::kindColour(kind);
    return {c.r, c.g, c.b};
}

struct Look {
    bool showHead = true, showTrail = true;
    bool contents = true, color = true;   // 3.5": what the sectors hold, or their flux
    bool formats = true;                  // 5.25": what RWTS would not read, in warm colours
    dv::Rgb read, write;
    const dv::TrailTime* time = nullptr;
    float fade = dv::kDefaultFadeSeconds;
};

// "\naddress field, track 17 sector 3" — what RWTS makes of a slice.
std::string formatTip(const surface::FormatSlice& f)
{
    using surface::Format;
    std::string tip = std::string("\n") + surface::formatLabel(f);
    if (f.kind == Format::Address && f.track != 0xFF)
        tip += ", track " + std::to_string(f.track);
    if (f.sector >= 0)
        tip += std::string(f.kind == Format::Address ? " " : ", ") + "sector " + std::to_string(f.sector);
    if (f.sector13) tip += " (13-sector)";
    if (const char* why = surface::formatWhyLabel(f.why); *why) tip += std::string(": ") + why;
    return tip;
}

// One side of a disc, `size` pixels across: its surface, the trail and the
// head over it, the tooltip, and (3.5") its caption.
void drawSide(const DiskInspectorPane& pane, const DriveView& d, int side, float size, const Look& look)
{
    using namespace surface;
    const bool is35 = d.kind == Kind::Floppy35;
    const auto& counts = pane.counts;
    ImGui::BeginGroup();
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::Image(static_cast<ImTextureID>(side ? pane.texture1 : pane.texture), ImVec2(size, size));
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 center{pos.x + size * .5f, pos.y + size * .5f};
    const float radius = size * .5f;
    auto* draw = ImGui::GetWindowDrawList();
    if (look.showTrail) drawTrail(draw, center, radius, d, side, look.read, look.write, *look.time);
    const bool headHere = !is35 || d.pos % 2 == side;
    if (look.showHead && d.headKnown) drawHead(draw, center, radius, d, headHere);
    if (hovered && (is35 || !counts.empty())) {
        const auto m = ImGui::GetMousePos();
        const float x = 2 * (m.x - pos.x) / size - 1, y = 2 * (m.y - pos.y) / size - 1;
        float turn = std::atan2(x, -y) / tau;
        if (turn < 0) turn += 1;
        const float r = std::sqrt(x * x + y * y);
        if (!is35) {
            const int i = index(x, y, static_cast<int>(counts.size()) / bins);
            const int qt = dv::slotAtRadius(r, DiskImage::kQuarterTracks);
            if (i >= 0) {
                const auto at = static_cast<std::size_t>(i);
                const std::string what = look.formats && look.color && at < pane.formats.size()
                                             ? formatTip(pane.formats[at]) : std::string();
                ImGui::SetTooltip("Track %.2f   %.1f degrees%s\n%u transitions%s",
                    double(i / bins * pane.trackStep) / 4, (i % bins) * 360.0 / bins, what.c_str(),
                    counts[at], qt >= 0 && look.showTrail ? ages(*look.time, d.trail, qt).c_str() : "");
            }
        } else if (const int t = dv::slotAtRadius(r, dv::kTracks35); t >= 0) {
            const std::string age = look.showTrail ? ages(*look.time, d.trail, t * 2 + side) : "";
            const auto& disc = pane.surface35.surface();
            const auto sd = static_cast<std::size_t>(side);
            const auto at = static_cast<std::size_t>(t * bins + std::min(bins - 1, static_cast<int>(turn * bins)));
            if (at < disc.slices[sd].size()) {
                const dv::Slice35 slice = disc.slices[sd][at];
                const char* field = slice.field == dv::Field35::Data ? "data field"
                    : slice.field == dv::Field35::Address ? "address field" : "gap";
                std::string tip = "Side " + std::to_string(side) + ", track " + std::to_string(t);
                if (slice.block >= 0) {
                    const auto block = static_cast<uint32_t>(slice.block);
                    tip += "   sector " + std::to_string(placeOf35(block, disc.blockCount).sector) +
                           ", block " + std::to_string(block);
                    if (slice.field == dv::Field35::Data)
                        if (const auto what = holds(pane.volume.map(), block); !what.empty()) tip += "\n" + what;
                }
                tip += std::string("\n") + field + ", " + std::to_string(disc.counts[sd][at]) + " transitions" + age;
                ImGui::SetTooltip("%s", tip.c_str());
            }
        }
    }
    if (is35) {
        if (look.showHead && d.headKnown && headHere)
            ImGui::Text("Side %d  ·  head", side);
        else
            ImGui::TextDisabled("Side %d", side);
    }
    ImGui::EndGroup();
}

// The disc(s) of a mounted floppy: one for a 5.25" disk or a 400K 3.5", the
// two sides of a 3.5" side by side when the pane is wide enough for both at
// 11 lines across, else one above the other.
void drawFloppy(const DiskInspectorPane& pane, const DriveView& d, const Look& look)
{
    const bool is35 = d.kind == Kind::Floppy35;
    const int sides = is35 ? std::max(1, pane.surface35.surface().sides) : 1;
    const auto avail = ImGui::GetContentRegionAvail();
    const float width = std::max(1.f, avail.x);
    const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
    const float textLine = ImGui::GetTextLineHeightWithSpacing();
    const float controlLine = ImGui::GetFrameHeightWithSpacing();
    const bool legend = is35 && look.contents;
    const bool across = sides == 2 && (width - spacing.x) * .5f >= 11 * ImGui::GetFontSize();
    const int rows = across ? 1 : sides;

    // Fit the surface above its captions and controls, including wrapped text.
    float below = 3 * controlLine;  // refresh, view options, and trail fade
    below += ImGui::CalcTextSize(d.label.c_str(), nullptr, false, width).y + spacing.y;
    if (is35 && pane.surface35.surface().nominal) below += textLine;
    if (look.showHead && d.headKnown)
        below += width > ImGui::GetFontSize() * 12 ? textLine : 2 * textLine;
    else if (is35 && look.showHead)
        below += textLine;
    if (legend) {
        const auto& map = pane.volume.map();
        if (!map.prodos) below += textLine;
        else below += pane.volume.finished() ? volumeLegendHeight(map, width) : 2 * textLine;
    } else if (!is35 && look.color && look.formats) {
        below += 2 * textLine;
    } else {
        const char* scale = is35 ? kFluxScale35 : kFluxScale525;
        const float scaleWidth = std::max(1.f, width - 6 * ImGui::GetTextLineHeight() - spacing.x);
        below += ImGui::CalcTextSize(scale, nullptr, false, scaleWidth).y + spacing.y;
    }
    const float rowOverhead = spacing.y + (is35 ? textLine : 0.f);
    const float maxHeight = (avail.y - below) / static_cast<float>(rows) - rowOverhead;
    const float maxWidth = across ? (width - spacing.x) * .5f : width;
    const float size = std::max(1.f, std::floor(std::min(maxWidth, maxHeight)));
    for (int side = 0; side < sides; ++side) {
        if (side && across) ImGui::SameLine();
        drawSide(pane, d, side, size, look);
    }
    if (legend) drawVolumeLegend(pane.volume.map(), pane.volume.finished(), look.color, width);
    ImGui::TextWrapped("%s", d.label.c_str());
    if (is35 && pane.surface35.surface().nominal) {
        ImGui::TextDisabled("Nominal layout, not a flux capture");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("This image holds blocks only. The sectors are where POM2's drive\n"
                              "lays them out: five speed zones of 12 to 8 sectors (18 on a\n"
                              "1.44 MB disk), and the flux is what it writes for these blocks.");
    }
    if (!look.showHead || !d.headKnown) {
        if (is35 && !d.headKnown && look.showHead)
            ImGui::TextDisabled("No block read in the last %.3g s", static_cast<double>(look.fade));
        return;
    }
    if (is35)
        ImGui::Text("Track %d  side %d", d.pos / 2, d.pos % 2);
    else
        ImGui::Text("Track %.2f", d.pos / 4.0);
    if (d.turn >= 0 && !is35) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s%.1f°", d.estimated ? "~" : "", d.turn * 360);
        if (d.estimated && ImGui::IsItemHovered())
            ImGui::SetTooltip("Angle estimated from the nibble cursor.");
    }
    if (ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 12) ImGui::SameLine();
    if (d.derived) {
        ImGui::TextDisabled("Derived from block access");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("This unit serves blocks; POM2 models no head for it.\n"
                              "The head stands where the last block it served lies\n"
                              "on a real disk of this format.");
    } else {
        ImGui::TextDisabled("%s", d.spinning ? "Spinning" : "Parked");
    }
}

// Capture a 5.25" disk into the pane's counts and formats and upload it: the
// flux copied under one lock, counted and read (DiskFormatMap.h) without it.
// (A 3.5" one is scanned a few tracks a frame, DiskSurface35.h.)
void capturePane(DiskInspectorPane& pane, const DriveView& d, EmulationController& ctl, bool color, bool formats)
{
    pane.counts.clear();
    pane.formats.clear();
    std::vector<surface::RowFlux> rows;
    {
        auto state = ctl.lockState();
        for (auto& dev : inspector::devices(state, ctl)) {
            if (dev.id != d.id || !dev.loaded() || dev.path() != d.path) continue;
            if (dev.card) {
                const auto& image = dev.card->driveImage(dev.drive);
                if (image.mountId() != d.mountId) continue;
                pane.trackStep = image.isWoz() ? 1 : 4;
                rows = surface::copyRows(image, pane.trackStep);
            }
        }
    }
    if (!rows.empty()) {
        pane.counts = surface::countRows(rows);
        pane.formats = surface::formatRows(rows);
    }
    pane.path = d.path;
    pane.capturedId = d.id;
    pane.capturedMedia = d.mountId;
    pane.blockMap = false;
    pane.colorTexture = color;
    pane.formatsTexture = formats;
    pane.made35 = false;   // the texture is the 5.25" disk now
    if (!pane.counts.empty()) uploadSurface(pane.texture, pane.counts, color, formats ? &pane.formats : nullptr);
}

void captureTiming(DiskInspectorPane& pane, const DriveView& d, EmulationController& ctl)
{
    pane.timingDrive = d.id;
    pane.timingMedia = d.mountId;
    pane.timingPath = d.path;
    pane.timingTracks.clear();
    pane.timing = {};
    int period = 0;
    std::vector<int> positions;
    {
        auto state = ctl.lockState();
        for (const auto& dev : inspector::devices(state, ctl)) {
            if (dev.id != d.id || !dev.card || !dev.loaded() || dev.path() != d.path) continue;
            const auto& image = dev.card->driveImage(dev.drive);
            if (image.mountId() != d.mountId) continue;
            for (int qt = 0; qt < DiskImage::kQuarterTracks; ++qt)
                if (image.rawFluxTrack(qt).periodTicks) pane.timingTracks.push_back(qt);
            if (pane.timingTracks.empty()) break;
            if (!std::binary_search(pane.timingTracks.begin(), pane.timingTracks.end(), pane.timingTrack)) {
                pane.timingTrack = *std::min_element(
                    pane.timingTracks.begin(), pane.timingTracks.end(), [&](int a, int b) {
                        return std::abs(a - d.pos) < std::abs(b - d.pos);
                    });
            }
            const auto raw = image.rawFluxTrack(pane.timingTrack);
            if (raw.positions) {
                period = raw.periodTicks;
                positions = *raw.positions;
            }
            break;
        }
    }
    pane.timing = dv::fluxTiming(positions, period);
}

void drawTimingHistogram(const dv::FluxTiming& timing)
{
    constexpr int ticksPerUs = dv::FluxTiming::kTicksPerMicrosecond;
    constexpr int range = dv::FluxTiming::kRangeMicroseconds;
    constexpr int yDivisions = 3;
    const auto peak = *std::max_element(timing.counts.begin(), timing.counts.end());
    if (!peak) {
        ImGui::TextDisabled("No intervals below %d µs", range);
        return;
    }

    ImGui::Spacing();
    ImGui::TextUnformatted("Transition intervals");
    const float font = ImGui::GetFontSize();
    const float width = ImGui::GetContentRegionAvail().x;
    constexpr char binLabel[] = "125 ns per bin";
    if (width >= ImGui::CalcTextSize("Transition intervals").x +
                 ImGui::CalcTextSize(binLabel).x + font) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x -
                             ImGui::CalcTextSize(binLabel).x);
        ImGui::TextDisabled("%s", binLabel);
    }

    const double rawStep = std::max(1.0, static_cast<double>(peak) / yDivisions);
    const double magnitude = std::pow(10.0, std::floor(std::log10(rawStep)));
    const double step = std::ceil(rawStep / magnitude) * magnitude;
    const double ceiling = step * yDivisions;
    char label[32];
    std::snprintf(label, sizeof(label), "%.0f", ceiling);
    const float leftMargin = ImGui::CalcTextSize(label).x + font * 0.8f;
    const float rightMargin = ImGui::CalcTextSize("16 µs").x * 0.5f;
    const float plotWidth = width - leftMargin - rightMargin;
    if (plotWidth < font * 7.0f) return;

    const float minimumHeight = font * 9.0f;
    const float naturalHeight = std::clamp(plotWidth * 0.34f, minimumHeight, font * 16.0f);
    const float controls = font * (timing.longer ? 8.3f : 7.1f);
    const float height = std::clamp(ImGui::GetContentRegionAvail().y - controls,
                                    minimumHeight, naturalHeight);
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 topLeft(origin.x + leftMargin, origin.y + font * 0.5f);
    const ImVec2 bottomRight(topLeft.x + plotWidth, topLeft.y + height);
    ImGui::InvisibleButton("##flux_intervals", ImVec2(width, height + font * 2.1f));
    auto* draw = ImGui::GetWindowDrawList();
    const auto grid = ImGui::GetColorU32(ImGuiCol_Border, 0.65f);
    const auto muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const auto base = ImGui::GetColorU32(ImGuiCol_PlotHistogram, 0.45f);
    const auto crest = ImGui::GetColorU32(ImGuiCol_PlotHistogram);
    const auto highlight = ImGui::GetColorU32(ImGuiCol_PlotHistogramHovered);
    draw->AddRectFilled(topLeft, bottomRight, ImGui::GetColorU32(ImGuiCol_FrameBg));
    for (int i = 0; i <= yDivisions; ++i) {
        const float y = bottomRight.y - height * i / yDivisions;
        std::snprintf(label, sizeof(label), "%.0f", step * i);
        const float x = topLeft.x - font * 0.45f - ImGui::CalcTextSize(label).x;
        draw->AddText(ImVec2(x, y - font * 0.5f), muted, label);
        draw->AddLine(ImVec2(topLeft.x, y), ImVec2(bottomRight.x, y), grid);
    }
    const int tickSpacing = plotWidth >= font * 31.0f ? 2 : plotWidth >= font * 15.0f ? 4 : 8;
    for (int us = 0; us <= range; us += tickSpacing) {
        const float x = topLeft.x + plotWidth * us / range;
        std::snprintf(label, sizeof(label), "%d µs", us);
        draw->AddText(ImVec2(x - ImGui::CalcTextSize(label).x * 0.5f,
                             bottomRight.y + font * 0.45f), muted, label);
        draw->AddLine(ImVec2(x, topLeft.y), ImVec2(x, bottomRight.y), grid);
    }

    const float bar = plotWidth / static_cast<float>(timing.counts.size());
    const float gap = bar >= 3.5f ? 0.75f : 0.0f;
    const auto mouse = ImGui::GetMousePos();
    int hovered = -1;
    if (ImGui::IsItemHovered() && mouse.x >= topLeft.x && mouse.x < bottomRight.x &&
        mouse.y >= topLeft.y && mouse.y < bottomRight.y) {
        hovered = std::clamp(static_cast<int>((mouse.x - topLeft.x) / bar),
                             0, static_cast<int>(timing.counts.size()) - 1);
        const float x = topLeft.x + bar * (hovered + 0.5f);
        draw->AddLine(ImVec2(x, topLeft.y), ImVec2(x, bottomRight.y),
                      ImGui::GetColorU32(ImGuiCol_PlotHistogramHovered, 0.6f));
    }
    for (int tick = 0; tick < static_cast<int>(timing.counts.size()); ++tick) {
        if (!timing.counts[tick]) continue;
        const float x = topLeft.x + bar * tick;
        const float y = bottomRight.y - height * static_cast<float>(timing.counts[tick] / ceiling);
        const ImU32 top = tick == hovered ? highlight : crest;
        draw->AddRectFilledMultiColor(ImVec2(x + gap * 0.5f, y),
                                      ImVec2(x + bar - gap * 0.5f, bottomRight.y),
                                      top, top, base, base);
    }
    draw->AddRect(topLeft, bottomRight, grid);
    if (hovered >= 0) {
        const unsigned count = timing.counts[hovered];
        ImGui::SetTooltip("%.3f µs\n%u intervals · %.1f%%",
                          static_cast<double>(hovered) / ticksPerUs,
                          count, 100.0 * count / timing.transitions);
    }
}

void drawTiming(DiskInspectorPane& pane, const DriveView& d, EmulationController& ctl)
{
    ImGui::TextWrapped("%s", d.label.c_str());
    if (pane.timingDrive != d.id || pane.timingMedia != d.mountId || pane.timingPath != d.path) {
        if (pane.timingMedia != d.mountId || pane.timingPath != d.path) pane.timingTrack = -1;
        captureTiming(pane, d, ctl);
    }
    if (pane.timingTracks.empty()) return;
    char track[24];
    std::snprintf(track, sizeof(track), "%.2f", pane.timingTrack / 4.0);
    int selected = pane.timingTrack;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
    if (ImGui::BeginCombo("Track", track)) {
        for (int qt : pane.timingTracks) {
            std::snprintf(track, sizeof(track), "%.2f", qt / 4.0);
            if (ImGui::Selectable(track, qt == selected)) selected = qt;
            if (qt == pane.timingTrack) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (selected != pane.timingTrack) {
        pane.timingTrack = selected;
        captureTiming(pane, d, ctl);
    }
    const auto& timing = pane.timing;
    const double ms = timing.periodTicks / (1000.0 * dv::FluxTiming::kTicksPerMicrosecond);
    if (ms <= 0.0) return;
    const auto stats = ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_BordersInnerV;
    if (ImGui::GetContentRegionAvail().x < ImGui::GetFontSize() * 19.0f) {
        ImGui::TextWrapped("%.2f ms per revolution · %.1f RPM · %u transitions", ms, 60000.0 / ms,
                           timing.transitions);
    } else if (ImGui::BeginTable("##timing_stats", 3, stats)) {
        ImGui::TableNextColumn();
        ImGui::TextDisabled("Revolution");
        ImGui::Text("%.2f ms", ms);
        ImGui::TableNextColumn();
        ImGui::TextDisabled("Rotation");
        ImGui::Text("%.1f RPM", 60000.0 / ms);
        ImGui::TableNextColumn();
        ImGui::TextDisabled("Transitions");
        ImGui::Text("%u", timing.transitions);
        ImGui::EndTable();
    }
    drawTimingHistogram(timing);
    if (timing.longer)
        ImGui::TextDisabled("%u intervals at %d µs or longer", timing.longer, dv::FluxTiming::kRangeMicroseconds);
}
}  // namespace

DiskInspectorWindow::DiskInspectorWindow()
{
    pane_.follow = true;
}

void DiskInspectorWindow::inspect(int id)
{
    pane_.drive = id;
    pane_.follow = false;
    pane_.counts.clear();
    pane_.timingDrive = -1;
    followRead_ = true;   // an explicit choice outranks the stored one
    focus_ = true;
}

void DiskInspectorWindow::releaseTextures()
{
    if (pane_.texture) glDeleteTextures(1, &pane_.texture);
    if (pane_.texture1) glDeleteTextures(1, &pane_.texture1);
    pane_.texture = pane_.texture1 = 0;
}

void DiskInspectorWindow::render(EmulationController& ctl, bool& open,
                                 const OpenContents& openContents)
{
    auto& pane = pane_;
    // Not shown — closed, collapsed, or a docked tab behind another: stop
    // recording block maps (drawn every frame, so this runs the frame it
    // stops showing). No pane shows a block device then, and on "Drive in
    // use" every loaded one was observed, 512 KiB a 32 MiB volume.
    const auto release = [&ctl, &pane] {
        if (!pane.observing) return;
        auto state = ctl.lockState();
        for (auto& dev : inspector::devices(state, ctl))
            if (dev.blocks) dev.blocks->stopObservingBlocks();
        pane.observing = false;
    };
    if (!open) {
        release();
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(640, 640), ImGuiCond_FirstUseEver);
    if (focus_) { ImGui::SetNextWindowFocus(); focus_ = false; }
    if (!ImGui::Begin("Disk Inspector", &open)) {
        ImGui::End();
        release();
        return;
    }
    const bool appearing = ImGui::IsWindowAppearing();
    auto* storage = ImGui::GetStateStorage();
    const auto headKey = ImGui::GetID("Show head");
    const auto trailKey = ImGui::GetID("Head trail");
    const auto colorKey = ImGui::GetID("Color");
    const auto contentsKey = ImGui::GetID("Contents");
    const auto formatsKey = ImGui::GetID("Formats");
    const ImGuiID followKey = ImGui::GetID("Drive in use 0");
    if (!followRead_) {
        pane.follow = storage->GetBool(followKey, true);
        followRead_ = true;
    }
    Look look;
    look.showHead = storage->GetBool(headKey, true);
    look.showTrail = storage->GetBool(trailKey, true);
    bool color = storage->GetBool(colorKey, true);
    look.color = color;
    look.contents = storage->GetBool(contentsKey, contents_);
    look.formats = storage->GetBool(formatsKey, true);
    look.read = heatColour(HeatData::Read);
    look.write = heatColour(HeatData::Write);
    const auto refresh = [&] {
        pane.counts.clear();
        pane.timingDrive = -1;
        pane.allocationDrive = -1;
        pane.volume.refresh();
        pane.surface35.refresh();
    };
    if (appearing) refresh();

    uint32_t now = 0;
    std::vector<DriveView> drives;
    {
        auto state = ctl.lockState();
        drives = inspector::gather(state, ctl, look.showHead, &pane, 1, now,
                                   pane.follow && !pane.showTiming);
    }
    // The disk turbo's frames count at the machine's normal rate (TrailTime).
    {
        const int budget = ctl.getCyclesPerFrame(), base = ctl.getBaseCyclesPerFrame();
        time_.advance(now, ctl.turboOverrideActive() && budget > base && budget > 0
                               ? static_cast<double>(base) / budget : 1.0);
    }
    time_.setFadeSeconds(fade_);
    look.fade = fade_;
    pane.volume.digest();
    pane.surface35.digest();
    look.time = &time_;
    for (auto& d : drives)   // a derived head stands while its access is fresh
        if (d.derived && time_.level(d.headAt) <= 0) d.headKnown = d.derived = false;
    if (pane.follow) {
        std::vector<dv::Activity> activity;
        activity.reserve(drives.size());
        for (const auto& d : drives) activity.push_back({d.id, dv::idleOf(d.active, d.lastAccess, time_)});
        if (const int id = dv::follow(follow_, activity, time_.shownNow()); id >= 0) pane.drive = id;
    }

    auto selected = std::find_if(drives.begin(), drives.end(),
        [&](const DriveView& d) { return d.id == pane.drive; });
    if (!drives.empty()) {
        if (selected == drives.end()) {
            selected = std::find_if(drives.begin(), drives.end(), [](const DriveView& d) { return d.loaded; });
            if (selected == drives.end()) selected = drives.begin();
        }

        ImGui::SetNextItemWidth(-1.f);
        const std::string preview = pane.follow ? "Drive in use: " + selected->label : selected->label;
        if (ImGui::BeginCombo("##drive", preview.c_str())) {
            if (ImGui::Selectable("Drive in use", pane.follow)) {
                pane.follow = true;
                follow_ = dv::Follow{};
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Follow the drive or volume being read or written, in emulated time.");
            ImGui::Separator();
            for (auto disk = drives.begin(); disk != drives.end(); ++disk) {
                if (ImGui::Selectable(disk->label.c_str(), !pane.follow && disk == selected)) {
                    pane.follow = false;
                    selected = disk;
                }
            }
            ImGui::EndCombo();
        }
        if (selected->id != pane.drive) {
            pane.drive = selected->id;
            pane.counts.clear();
            pane.surface35.reset();
            pane.volume.reset();
            pane.blocks = {};
        }
        storage->SetBool(followKey, pane.follow);
        ImGui::Separator();
    }

    const float footerHeight = openContents ? ImGui::GetFrameHeightWithSpacing() : 0.f;
    ImGui::BeginChild("##inspector-views", {0.f, -footerHeight});
    const auto finish = [&] {
        ImGui::EndChild();
        if (openContents) {
            const bool available = selected != drives.end() && selected->loaded && !selected->path.empty();
            ImGui::BeginDisabled(!available);
            if (ImGui::Button("Disk contents") && available) openContents(selected->path);
            if (available && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", selected->label.c_str());
            ImGui::EndDisabled();
        }
        ImGui::End();
    };
    bool surfaceShown = false;
    bool allocationShown = false;
    bool blockActivityShown = false;
    const bool selectTiming = pane.requestTiming && pane.showTiming;
    const bool selectSurface = pane.requestTiming && !pane.showTiming;
    pane.requestTiming = false;
    pane.showTiming = false;
    if (selected == drives.end()) {
        ImGui::TextWrapped("This machine has no disk drive and no block device with a disk in it.");
    } else {
        const DriveView& d = *selected;
        const auto* allocation = allocationFor(pane, d);
        const bool blockDevice = d.kind == Kind::Blocks;
        const auto drawSurface = [&] {
            surfaceShown = d.loaded;
            blockActivityShown = blockDevice && d.loaded;
            if (d.kind == Kind::Blocks) {
                pane.counts.clear();
                drawBlockMap(pane, d, look.read, look.write, time_, color);
            } else if (!d.loaded) {
                pane.counts.clear();
                ImGui::TextWrapped("%s", d.label.c_str());
                ImGui::TextWrapped(d.kind == Kind::Floppy35 ? "Insert a 3.5-inch disk in this drive."
                                                            : "Insert a 5.25-inch disk in this drive.");
            } else if (d.kind == Kind::Floppy35) {
                pane.counts.clear();
                if (pane.surface35.mediaId() == d.mountId && pane.surface35.surface().sides > 0) {
                    upload35(pane, look.contents, color);
                    drawFloppy(pane, d, look);
                } else {
                    ImGui::TextWrapped("%s", d.label.c_str());
                    ImGui::TextDisabled("Reading disk surface…");
                }
            } else {
                if (appearing || pane.blockMap || pane.capturedId != d.id ||
                    pane.capturedMedia != d.mountId || pane.path != d.path ||
                    pane.counts.empty()) {
                    capturePane(pane, d, ctl, color, look.formats);
                } else if (pane.colorTexture != color || pane.formatsTexture != look.formats) {
                    uploadSurface(pane.texture, pane.counts, color, look.formats ? &pane.formats : nullptr);
                    pane.colorTexture = color;
                    pane.formatsTexture = look.formats;
                }
                if (!pane.counts.empty()) drawFloppy(pane, d, look);
            }
        };

        if (!d.loaded) {
            drawSurface();
        } else if (ImGui::BeginTabBar("##disk-view")) {
            if ((!blockDevice || !allocation) &&
                ImGui::BeginTabItem("View disk", nullptr, selectSurface ? ImGuiTabItemFlags_SetSelected : 0)) {
                drawSurface();
                ImGui::EndTabItem();
            }
            if (allocation && ImGui::BeginTabItem("Block map")) {
                allocationShown = true;
                blockActivityShown = blockDevice;
                drawAllocation(pane, *allocation, blockDevice ? &time_ : nullptr, look.read, look.write);
                ImGui::EndTabItem();
            }
            if (d.hasRawFlux && ImGui::BeginTabItem("Timing", nullptr,
                    selectTiming ? ImGuiTabItemFlags_SetSelected : 0)) {
                pane.showTiming = true;
                drawTiming(pane, d, ctl);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }

    if (ImGui::Button("Refresh")) refresh();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", pane.showTiming ? "Capture the selected FLUX tracks again after disk writes."
                                               : "Refresh the surfaces and ProDOS allocation.");
    if (!surfaceShown && !allocationShown) {
        finish();
        return;
    }
    const bool floppyShown = surfaceShown && selected->kind != Kind::Blocks;
    const bool shown35 = floppyShown && selected->kind == Kind::Floppy35;
    if (floppyShown) {
        if (ImGui::Checkbox("Show head", &look.showHead)) storage->SetBool(headKey, look.showHead);
        ImGui::SameLine();
        if (ImGui::Checkbox("Head trail", &look.showTrail)) storage->SetBool(trailKey, look.showTrail);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Where the head has been, fading over the time below.\n"
                              "Recorded by the drive at each step, motor stop and write;\n"
                              "paused, the trail stands still.");
        ImGui::SameLine();
    }
    if (surfaceShown && ImGui::Checkbox("Color", &color)) storage->SetBool(colorKey, color);
    const bool shown525 = floppyShown && !shown35;
    if (shown525) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!color);
        if (ImGui::Checkbox("Formats", &look.formats)) storage->SetBool(formatsKey, look.formats);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("The flux of what DOS 3.3's RWTS would read (address and data\n"
                              "fields, sync, gaps) in the density colours; the rest in orange\n"
                              "(non-standard: altered marks, wrong track numbers, other\n"
                              "formats, copy protection) or red (damaged fields, bits no\n"
                              "Disk II writes). Hover the disk to see why.");
    }
    if (shown35) {
        ImGui::SameLine();
        if (ImGui::Checkbox("Contents", &look.contents)) storage->SetBool(contentsKey, look.contents);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A 3.5\" disk's sectors in the colour of what they hold;\n"
                              "off, the disk's flux.");
    }
    if (!floppyShown && !blockActivityShown) {
        finish();
        return;
    }
    const float h = ImGui::GetTextLineHeight();
    const float pad = ImGui::GetStyle().FramePadding.y;   // centred on the slider's row
    auto swatch = [h, pad](ImU32 tint, float width) {
        const auto at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled({at.x, at.y + pad + h * .25f}, {at.x + width, at.y + pad + h * .8f}, tint);
        ImGui::Dummy({width, h});
        ImGui::SameLine();
    };
    // A scale of six swatches, 0 to 50 transitions.
    const auto strip = [h](std::array<uint8_t, 3> (*rgbOf)(unsigned), bool tinted) {
        const auto scale = ImGui::GetCursorScreenPos();
        for (unsigned band = 0; band < 6; ++band) {
            const auto rgb = rgbOf(band * 10);
            const auto gray = band * 51;
            const auto tint = tinted ? IM_COL32(rgb[0], rgb[1], rgb[2], 255) : IM_COL32(gray, gray, gray, 255);
            ImGui::GetWindowDrawList()->AddRectFilled({scale.x + band * h, scale.y + h * .25f},
                {scale.x + (band + 1) * h, scale.y + h * .8f}, tint);
        }
        ImGui::Dummy({6 * h, h});
        ImGui::SameLine();
    };
    if (floppyShown && (!shown35 || !look.contents)) {
        const bool formatScales = shown525 && color && look.formats;
        strip(surface::densityColor, color);
        if (formatScales) ImGui::TextUnformatted("Standard ");
        else ImGui::TextWrapped("%s", shown35 ? kFluxScale35 : kFluxScale525);
        if (formatScales) {
            ImGui::SameLine();
            strip(surface::nonStandardColor, true);
            ImGui::TextUnformatted("Non-standard ");
            ImGui::SameLine();
            strip(surface::damagedColor, true);
            ImGui::TextUnformatted("Damaged");
            ImGui::TextDisabled("Dark to bright: 0 - 50+ transitions per 1/1024 turn");
        }
    }
    swatch(colour(look.read, 1.f), h);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Read");
    ImGui::SameLine();
    swatch(colour(look.write, 1.f), h);
    ImGui::TextUnformatted("Written");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 6.f,
                                     std::min(ImGui::GetFontSize() * 16.f, ImGui::GetContentRegionAvail().x)));
    ImGui::SliderFloat("##fade", &fade_, dv::kMinFadeSeconds, dv::kMaxFadeSeconds, "fade %.2f s",
                       ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("How long a read or a write stays on the picture, in emulated time.\n"
                          "Ctrl+click to type a value, right-click for %.0f s.", double(dv::kDefaultFadeSeconds));
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) fade_ = dv::kDefaultFadeSeconds;

    finish();
}

}  // namespace pom2

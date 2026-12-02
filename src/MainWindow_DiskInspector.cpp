// POM2 — GPL-3.0-or-later
// Tools ▸ Disk Inspector: the surface of a 5.25" or 3.5" disk with its head
// and the head's fading trail, or the block map of a block device. The
// drawing rules are DiskInspectorView's, the inventory DiskInspectorDevices'.
#include "MainWindow.h"
#include "Block512Backing.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "DiskInspectorDevices.h"
#include "DiskInspectorPaint.h"
#include "DiskInspectorView.h"
#include "DiskSurfaceMap.h"
#include "EmulationController.h"
#include "HeadTrail.h"
#include "Memory.h"
#include "MemoryHeatmap.h"
#include "MemoryHeatmapView.h"
#include "Pom2GL.h"
#include "Sony35Drive.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {
using pom2::inspector::Kind;
using InspectorDrive = pom2::inspector::DriveView;
namespace dv = pom2::diskview;
using namespace pom2::inspector::paint;

// The beam's clock: machine time, which an accelerator does not speed up.
uint64_t beamNow(const void* memory) { return static_cast<const Memory*>(memory)->videoNow(); }

// The Memory Heatmap's own read and write colours: one language for both tools.
dv::Rgb heatColour(int kind)
{
    const auto c = pom2::heatview::kindColour(kind);
    return {c.r, c.g, c.b};
}

}  // namespace

void MainWindow::renderDiskInspectorWindow()
{
    using namespace pom2::surface;
    auto& panes = diskInspectorPanes_;
    bool& open = show(pom2::PanelId::DiskInspector);
    if (!open) {
        // The window closed: stop recording block maps (drawn every frame,
        // so this runs the frame it closes).
        if (panes[0].observing) {
            auto state = controller->lockState();
            for (auto& dev : pom2::inspector::devices(state, *controller))
                if (dev.blocks) dev.blocks->stopObservingBlocks();
            panes[0].observing = false;
        }
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(620, 600), ImGuiCond_FirstUseEver);
    if (focusDiskInspector_) { ImGui::SetNextWindowFocus(); focusDiskInspector_ = false; }
    if (!ImGui::Begin("Disk Inspector", &open)) {
        ImGui::End();
        return;
    }
    const bool appearing = ImGui::IsWindowAppearing();
    auto* storage = ImGui::GetStateStorage();
    const auto headKey = ImGui::GetID("Show head");
    const auto trailKey = ImGui::GetID("Head trail");
    const auto colorKey = ImGui::GetID("Color");
    bool showHead = storage->GetBool(headKey, true);
    bool showTrail = storage->GetBool(trailKey, true);
    bool color = storage->GetBool(colorKey, true);
    const dv::Rgb readRgb = heatColour(pom2::HeatData::Read);
    const dv::Rgb writeRgb = heatColour(pom2::HeatData::Write);
    const int paneCount = compareDiskSurfaces_ ? 2 : 1;

    std::vector<InspectorDrive> drives;
    {
        auto state = controller->lockState();
        const pom2::TrailClock beam{&beamNow, &state.memory()};
        bool observing = false;
        for (auto& dev : pom2::inspector::devices(state, *controller)) {
            InspectorDrive d;
            d.id = dev.id;
            d.kind = dev.kind;
            d.loaded = dev.loaded();
            d.path = dev.path();
            d.label = dev.label + "  " + (d.loaded ? pom2::fsPath(d.path).filename().u8string() : "Empty");
            if (dev.card) {
                d.pos = dev.card->getQuarterTrack(dev.drive);
                d.turn = showHead ? dev.card->headTurn(dev.drive) : -1.f;
                d.estimated = !dev.card->usingBitLss();
                d.spinning = dev.card->isMotorOn() && dev.card->getActiveDrive() == dev.drive;
                d.writing = d.spinning && dev.card->writeSessionOpen(dev.drive) &&
                            !dev.card->driveImage(dev.drive).isWriteProtected();
                d.headKnown = true;
                d.trail = dev.card->headTrail(dev.drive).take(0);
            } else if (dev.image35) {
                d.blockCount = dev.image35->blockCount();
                d.sides = dev.image35->headCount();
                auto& blocks = dev.image35->headTrail();
                if (!blocks.clock) blocks.clock = beam;
                d.trail = blocks.take(dev.image35->mountId());
                if (dev.sony) {
                    auto& head = dev.sony->headTrail();
                    if (!head.clock) head.clock = beam;
                    merge(d.trail, head.take(dev.image35->mountId()));
                    d.pos = dev.sony->track() * 2 + (dev.sony->side1() ? 1 : 0);
                    d.spinning = d.loaded && dev.sony->isMotorOn();
                    d.headKnown = true;
                } else if (d.trail.lastPos >= 0 && dv::trailLevel(d.trail.lastAt, d.trail.now) > 0) {
                    d.pos = d.trail.lastPos;
                    d.derived = d.headKnown = true;
                    const auto arc = dv::sectorArc35(d.pos / 2, d.trail.lastSector, d.blockCount,
                                                     dev.image35->gcrFormat().interleave);
                    d.turn = arc.start + arc.length * .5f;
                }
            } else if (dev.blocks) {
                d.blockCount = static_cast<uint32_t>(dev.blocks->blockCount());
                bool shown = false;
                for (int n = 0; n < paneCount; ++n) {
                    if (panes[n].drive != dev.id) continue;
                    if (!shown) dev.blocks->observeBlocks(beam);
                    shown = observing = true;
                    dev.blocks->takeBlockTrail(panes[n].blocks);
                }
                if (!shown) dev.blocks->stopObservingBlocks();
            }
            drives.push_back(std::move(d));
        }
        panes[0].observing = observing;
    }

    const bool stacked = compareDiskSurfaces_ && ImGui::GetContentRegionAvail().x < 32 * ImGui::GetFontSize();
    if (drives.empty()) {
        ImGui::TextWrapped("This machine has no disk drive and no block device with a disk in it.");
    } else if (ImGui::BeginTable(stacked ? "SurfacesStacked" : "Surfaces", stacked ? 1 : paneCount,
                                 ImGuiTableFlags_SizingStretchSame)) {
        for (int n = 0; n < paneCount; ++n) {
            ImGui::TableNextColumn();
            ImGui::PushID(n);
            auto& pane = panes[n];
            auto selected = std::find_if(drives.begin(), drives.end(),
                [&](const InspectorDrive& d) { return d.id == pane.drive; });
            const bool changed = selected == drives.end();
            if (changed) {
                const auto preferred = [&](const InspectorDrive& d) {
                    return d.loaded && (!n || d.id != panes[0].drive);
                };
                selected = std::find_if(drives.begin(), drives.end(), preferred);
                if (selected == drives.end()) {
                    selected = drives.begin();
                    if (n && selected->id == panes[0].drive && drives.size() > 1) ++selected;
                }
            }
            pane.drive = selected->id;
            const InspectorDrive& d = *selected;
            const bool is35 = d.kind == Kind::Floppy35;
            if (d.kind == Kind::Blocks) {
                pane.counts.clear();
                drawBlockMap(pane, d, readRgb, writeRgb);
            } else if (!d.loaded) {
                pane.counts.clear();
                ImGui::TextWrapped("%s", d.label.c_str());
                ImGui::TextWrapped(is35 ? "Insert a 3.5-inch disk in this drive."
                                        : "Insert a 5.25-inch disk in this drive.");
            } else {
                const int headSide = d.headKnown ? d.pos % 2 : 0;
                const int side = !is35 ? 0 : std::clamp(pane.side, 0, d.sides - 1);
                if (changed || appearing || pane.blockMap || pane.path != d.path || pane.counts.empty() ||
                    (is35 && pane.countsSide != side)) {
                    pane.counts.clear();
                    auto state = controller->lockState();
                    for (auto& dev : pom2::inspector::devices(state, *controller)) {
                        if (dev.id != pane.drive || !dev.loaded() || dev.path() != d.path) continue;
                        pane.path = d.path;
                        if (dev.card) {
                            const auto& image = dev.card->driveImage(dev.drive);
                            pane.trackStep = image.isWoz() ? 1 : 4;
                            pane.counts = capture(image, pane.trackStep);
                        } else if (dev.image35) {
                            pane.counts = dv::capture35(*dev.image35, side, pane.nominal);
                            pane.countsSide = side;
                            pane.blockCount = dev.image35->blockCount();
                            pane.interleave = dev.image35->gcrFormat().interleave;
                        }
                    }
                    pane.blockMap = false;
                    if (!pane.counts.empty()) {
                        uploadSurface(pane.texture, pane.counts, color);
                        pane.colorTexture = color;
                    }
                } else if (pane.colorTexture != color) {
                    uploadSurface(pane.texture, pane.counts, color);
                    pane.colorTexture = color;
                }
                if (!pane.counts.empty()) {
                    const float discSide = std::max(1.f, ImGui::GetContentRegionAvail().x);
                    const auto pos = ImGui::GetCursorScreenPos();
                    ImGui::Image(static_cast<ImTextureID>(pane.texture), ImVec2(discSide, discSide));
                    const ImVec2 center{pos.x + discSide * .5f, pos.y + discSide * .5f};
                    const float radius = discSide * .5f;
                    auto* draw = ImGui::GetWindowDrawList();
                    if (showTrail) drawTrail(draw, center, radius, d, side, readRgb, writeRgb);
                    if (showHead && d.headKnown && (!is35 || headSide == side)) drawHead(draw, center, radius, d);
                    if (ImGui::IsItemHovered()) {
                        const auto m = ImGui::GetMousePos();
                        const float x = 2 * (m.x - pos.x) / discSide - 1, y = 2 * (m.y - pos.y) / discSide - 1;
                        float turn = std::atan2(x, -y) / tau;
                        if (turn < 0) turn += 1;
                        const float r = std::sqrt(x * x + y * y);
                        if (!is35) {
                            const int i = index(x, y, static_cast<int>(pane.counts.size()) / bins);
                            const int qt = dv::slotAtRadius(r, DiskImage::kQuarterTracks);
                            if (i >= 0)
                                ImGui::SetTooltip("Track %.2f   %.1f degrees\n%u transitions%s",
                                    double(i / bins * pane.trackStep) / 4, (i % bins) * 360.0 / bins,
                                    pane.counts[i], qt >= 0 && showTrail ? ages(d.trail, qt).c_str() : "");
                        } else if (const int t = dv::slotAtRadius(r, dv::kTracks35); t >= 0) {
                            const std::string age = showTrail ? ages(d.trail, t * 2 + side) : "";
                            if (pane.nominal) {
                                const auto spot = dv::spotAt35(t, turn, pane.blockCount, pane.interleave);
                                const int b = pom2::blockOf35(t, side, spot.sector, pane.blockCount);
                                const char* field = spot.field == dv::Field35::Data ? "data field"
                                    : spot.field == dv::Field35::Address ? "address field" : "gap";
                                if (b >= 0)
                                    ImGui::SetTooltip("Track %d side %d   sector %d, block %d\n%s%s",
                                                      t, side, spot.sector, b, field, age.c_str());
                                else
                                    ImGui::SetTooltip("Track %d side %d   gap%s", t, side, age.c_str());
                            } else {
                                const int bin = std::min(bins - 1, static_cast<int>(turn * bins));
                                ImGui::SetTooltip("Track %d side %d   %.1f degrees\n%u transitions%s", t, side,
                                                  turn * 360.0, pane.counts[static_cast<std::size_t>(t * bins + bin)],
                                                  age.c_str());
                            }
                        }
                    }
                    ImGui::TextWrapped("%s", d.label.c_str());
                    if (is35) {
                        if (d.sides > 1) {
                            ImGui::TextUnformatted("Side");
                            ImGui::SameLine();
                            ImGui::RadioButton("0", &pane.side, 0);
                            ImGui::SameLine();
                            ImGui::RadioButton("1", &pane.side, 1);
                        }
                        if (pane.nominal) {
                            ImGui::TextDisabled("Nominal layout, not a flux capture");
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("This image holds blocks only. The picture is where POM2's drive\n"
                                                  "lays them out: five speed zones of 12 to 8 sectors (18 on a\n"
                                                  "1.44 MB disk), gaps dark, address fields dim, data bright.");
                        }
                    }
                    if (showHead && d.headKnown) {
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
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::Separator();
    for (int n = 0; n < paneCount && !drives.empty(); ++n) {
        auto& pane = panes[n];
        const auto selected = std::find_if(drives.begin(), drives.end(),
            [&](const InspectorDrive& d) { return d.id == pane.drive; });
        ImGui::PushID(n);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##drive", selected == drives.end() ? "Select drive" : selected->label.c_str())) {
            for (const auto& drive : drives) {
                if (ImGui::Selectable(drive.label.c_str(), drive.id == pane.drive) && drive.id != pane.drive) {
                    pane.drive = drive.id;
                    pane.counts.clear();
                    pane.side = 0;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    if (ImGui::Checkbox("Compare drives", &compareDiskSurfaces_) && compareDiskSurfaces_)
        panes[1].counts.clear();
    ImGui::SameLine();
    if (ImGui::Button("Refresh"))
        for (auto& pane : panes) pane.counts.clear();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Capture the mounted surfaces again after disk writes.");
    if (ImGui::Checkbox("Show head", &showHead)) storage->SetBool(headKey, showHead);
    ImGui::SameLine();
    if (ImGui::Checkbox("Head trail", &showTrail)) storage->SetBool(trailKey, showTrail);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Where the head has been, fading over about 3 s of emulated time.\n"
                          "Recorded by the drive at each step, motor stop and write;\n"
                          "paused, the trail stands still.");
    ImGui::SameLine();
    if (ImGui::Checkbox("Color", &color)) storage->SetBool(colorKey, color);
    const float h = ImGui::GetTextLineHeight();
    auto swatch = [h](ImU32 tint, float width) {
        const auto at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled({at.x, at.y + h * .25f}, {at.x + width, at.y + h * .8f}, tint);
        ImGui::Dummy({width, h});
        ImGui::SameLine();
    };
    const auto scale = ImGui::GetCursorScreenPos();
    for (unsigned band = 0; band < 6; ++band) {
        const auto rgb = densityColor(band * 10);
        const auto gray = band * 51;
        const auto tint = color ? IM_COL32(rgb[0], rgb[1], rgb[2], 255) : IM_COL32(gray, gray, gray, 255);
        ImGui::GetWindowDrawList()->AddRectFilled({scale.x + band * h, scale.y + h * .25f},
            {scale.x + (band + 1) * h, scale.y + h * .8f}, tint);
    }
    ImGui::Dummy({6 * h, h});
    ImGui::SameLine();
    ImGui::TextWrapped("0 - 50+ transitions per 1/1024 turn");
    swatch(colour(readRgb, 1.f), h);
    ImGui::TextUnformatted("Read");
    ImGui::SameLine();
    swatch(colour(writeRgb, 1.f), h);
    ImGui::TextUnformatted("Written");
    ImGui::SameLine();
    ImGui::TextDisabled("fading over ~3 s of emulated time");

    ImGui::End();
}

// POM2 — GPL-3.0-or-later
#include "MainWindow.h"
#include "DiskIICard.h"
#include "DiskSurfaceMap.h"
#include "EmulationController.h"
#include "Memory.h"
#include "Pom2GL.h"
#include "Utf8Path.h"

namespace {
struct InspectorDrive {
    int id;
    std::string label, path;
    bool loaded;
    int quarterTrack;
    float turn;
    bool estimated;
    bool spinning;
};

void uploadSurface(unsigned int& texture, const std::vector<unsigned>& counts, bool color)
{
    constexpr int size = 768;
    const auto pixels = pom2::surface::raster(counts, size, color);
    GLint previous;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    if (!texture) glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glBindTexture(GL_TEXTURE_2D, previous);
}
}

void MainWindow::renderDiskInspectorWindow()
{
    using namespace pom2::surface;
    bool& open = show(pom2::PanelId::DiskInspector);
    if (!open) return;
    ImGui::SetNextWindowSize(ImVec2(620, 560), ImGuiCond_FirstUseEver);
    if (focusDiskInspector_) { ImGui::SetNextWindowFocus(); focusDiskInspector_ = false; }
    if (!ImGui::Begin("Disk Inspector", &open)) {
        ImGui::End();
        return;
    }
    const bool appearing = ImGui::IsWindowAppearing();
    auto* storage = ImGui::GetStateStorage();
    const auto headKey = ImGui::GetID("Show head");
    const auto colorKey = ImGui::GetID("Color");
    bool showHead = storage->GetBool(headKey, true);
    bool color = storage->GetBool(colorKey, true);

    std::vector<InspectorDrive> drives;
    {
        auto state = controller->lockState();
        auto& bus = state.memory().slotBus();
        for (int slot = 0; slot < SlotBus::kSlotCount; ++slot) {
            auto* card = dynamic_cast<DiskIICard*>(bus.peripheral(slot));
            if (!card) continue;
            for (int d = 0; d < DiskIICard::kDriveCount; ++d) {
                const auto& image = card->driveImage(d);
                auto name = image.isLoaded() ? pom2::fsPath(image.getPath()).filename().u8string() : "Empty";
                const int qt = card->getQuarterTrack(d);
                const float turn = showHead ? card->headTurn(d) : -1.f;
                drives.push_back({slot * 2 + d, "S" + std::to_string(slot) + " D" +
                    std::to_string(d + 1) + "  " + name, image.getPath(), image.isLoaded(), qt, turn, !card->usingBitLss(),
                    card->isMotorOn() && card->getActiveDrive() == d});
            }
        }
    }

    const int panes = compareDiskSurfaces_ ? 2 : 1;
    const bool stacked = compareDiskSurfaces_ && ImGui::GetContentRegionAvail().x < 32 * ImGui::GetFontSize();
    if (drives.empty()) {
        ImGui::TextWrapped("This machine has no Disk II drive.");
    } else if (ImGui::BeginTable(stacked ? "SurfacesStacked" : "Surfaces", stacked ? 1 : panes, ImGuiTableFlags_SizingStretchSame)) {
        for (int n = 0; n < panes; ++n) {
            ImGui::TableNextColumn();
            ImGui::PushID(n);
            auto& pane = diskInspectorPanes_[n];
            auto selected = std::find_if(drives.begin(), drives.end(),
                [&](const InspectorDrive& d) { return d.id == pane.drive; });
            const bool changed = selected == drives.end();
            if (changed) {
                const auto preferred = [&](const InspectorDrive& d) {
                    return d.loaded && (!n || d.id != diskInspectorPanes_[0].drive);
                };
                selected = std::find_if(drives.begin(), drives.end(), preferred);
                if (selected == drives.end()) {
                    selected = drives.begin();
                    if (n && selected->id == diskInspectorPanes_[0].drive && drives.size() > 1) ++selected;
                }
            }
            pane.drive = selected->id;
            if (!selected->loaded) {
                pane.counts.clear();
                ImGui::TextWrapped("%s", selected->label.c_str());
                ImGui::TextWrapped("Insert a 5.25-inch disk in this drive.");
            } else {
                if (changed || appearing ||
                    pane.path != selected->path || pane.counts.empty()) {
                    pane.counts.clear();
                    {
                        auto state = controller->lockState();
                        auto* card = dynamic_cast<DiskIICard*>(state.memory().slotBus().peripheral(pane.drive / 2));
                        if (card) {
                            const auto& image = card->driveImage(pane.drive % 2);
                            if (image.isLoaded() && image.getPath() == selected->path) {
                                pane.path = image.getPath();
                                pane.trackStep = image.isWoz() ? 1 : 4;
                                pane.counts = capture(image, pane.trackStep);
                            }
                        }
                    }
                    if (!pane.counts.empty()) {
                        uploadSurface(pane.texture, pane.counts, color);
                        pane.colorTexture = color;
                    }
                } else if (pane.colorTexture != color) {
                    uploadSurface(pane.texture, pane.counts, color);
                    pane.colorTexture = color;
                }
                if (!pane.counts.empty()) {
                    const float side = std::max(1.f, ImGui::GetContentRegionAvail().x);
                    const auto pos = ImGui::GetCursorScreenPos();
                    ImGui::Image(static_cast<ImTextureID>(pane.texture), ImVec2(side, side));
                    if (showHead) {
                        const ImVec2 center{pos.x+side*.5f, pos.y+side*.5f};
                        const float radius = side*.5f * (1 - (selected->quarterTrack + .5f) *
                            (1-hub) / DiskImage::kQuarterTracks);
                        auto* draw = ImGui::GetWindowDrawList();
                        draw->AddCircle(center, radius, IM_COL32(255,255,255,118), 0, 1.f);
                        if (selected->turn >= 0) {
                            const float angle = selected->turn * tau;
                            const ImVec2 head{center.x + radius*std::sin(angle), center.y - radius*std::cos(angle)};
                            const float dot = ImGui::GetFontSize()*.32f;
                            draw->AddCircleFilled(head,dot+2,IM_COL32(23,30,39,255));
                            draw->AddCircleFilled(head,dot,IM_COL32(255,113,91,255));
                            draw->AddCircle(head,dot,IM_COL32_WHITE);
                        }
                    }
                    if (ImGui::IsItemHovered()) {
                        const auto m = ImGui::GetMousePos();
                        const int i = index(2*(m.x-pos.x)/side-1, 2*(m.y-pos.y)/side-1,
                                            int(pane.counts.size()) / bins);
                        if (i >= 0)
                            ImGui::SetTooltip("Track %.2f   %.1f degrees\n%u transitions",
                                double(i / bins * pane.trackStep) / 4, (i % bins) * 360.0 / bins, pane.counts[i]);
                    }
                    ImGui::TextWrapped("%s", selected->label.c_str());
                    if (showHead) {
                        ImGui::Text("Track %.2f", selected->quarterTrack / 4.0);
                        if (selected->turn >= 0) {
                            ImGui::SameLine();
                            ImGui::TextDisabled("%s%.1f°", selected->estimated ? "~" : "", selected->turn * 360);
                            if (selected->estimated && ImGui::IsItemHovered())
                                ImGui::SetTooltip("Angle estimated from the nibble cursor.");
                        }
                        if (ImGui::GetContentRegionAvail().x > ImGui::GetFontSize()*12) ImGui::SameLine();
                        ImGui::TextDisabled("%s", selected->spinning ? "Spinning" : "Parked");
                    }
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::Separator();
    for (int n = 0; n < panes && !drives.empty(); ++n) {
        auto& pane = diskInspectorPanes_[n];
        const auto selected = std::find_if(drives.begin(), drives.end(),
            [&](const InspectorDrive& d) { return d.id == pane.drive; });
        ImGui::PushID(n);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##drive", selected == drives.end() ? "Select drive" : selected->label.c_str())) {
            for (const auto& drive : drives) {
                if (ImGui::Selectable(drive.label.c_str(), drive.id == pane.drive) && drive.id != pane.drive) {
                    pane.drive = drive.id;
                    pane.counts.clear();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    if (ImGui::Checkbox("Compare drives", &compareDiskSurfaces_) && compareDiskSurfaces_)
        diskInspectorPanes_[1].counts.clear();
    ImGui::SameLine();
    if (ImGui::Button("Refresh"))
        for (auto& pane : diskInspectorPanes_) pane.counts.clear();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Capture the mounted surfaces again after disk writes.");
    if (ImGui::Checkbox("Show head", &showHead)) storage->SetBool(headKey, showHead);
    ImGui::SameLine();
    if (ImGui::Checkbox("Color", &color)) storage->SetBool(colorKey, color);
    const auto scale = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    for (unsigned band = 0; band < 6; ++band) {
        const auto rgb = densityColor(band * 10);
        const auto gray = band * 51;
        const auto tint = color ? IM_COL32(rgb[0],rgb[1],rgb[2],255) : IM_COL32(gray,gray,gray,255);
        ImGui::GetWindowDrawList()->AddRectFilled({scale.x+band*h,scale.y+h*.25f},
            {scale.x+(band+1)*h,scale.y+h*.8f},tint);
    }
    ImGui::Dummy({6*h,h});
    ImGui::SameLine();
    ImGui::TextWrapped("0 - 50+ transitions per 1/1024 turn");

    ImGui::End();
}

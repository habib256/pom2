// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskLibrary_ImGui.h"

#include "DiskInspectorPaint.h"
#include "imgui.h"

#include <algorithm>
#include <cstring>

namespace pom2 {
namespace {

constexpr std::size_t kBlockBytes = prodosfs::kBlockBytes;

const uint8_t* blockBytes(const std::vector<uint8_t>& image, std::size_t block)
{
    return block < image.size() / kBlockBytes ? image.data() + block * kBlockBytes : nullptr;
}

void showBlock(const diskview::BlockVolumeMap& map, std::size_t block, const char* side)
{
    if (block >= map.use.size()) {
        ImGui::Text("%s: outside the image", side);
        return;
    }
    const auto description = inspector::paint::holds(map, static_cast<uint32_t>(block));
    ImGui::Text("%s: %s", side, description.c_str());
}

}

void DiskLibrary_ImGui::CatalogAllocation::advance(const std::vector<uint8_t>& image)
{
    if (scan.finished()) return;
    scan.advance(1, static_cast<uint32_t>(image.size() / kBlockBytes), 0,
                 [&](uint32_t block) { return blockBytes(image, block); });
    scan.digest();
    if (!scan.finished()) return;

    const auto& map = scan.map();
    paths.reserve(map.owners.size());
    for (std::size_t i = 0; i < map.owners.size(); ++i) {
        const auto& owner = map.owners[i];
        if (owner.parent <= 0) paths.push_back(i == 0 ? std::string{} : owner.name);
        else {
            const auto& parent = paths[static_cast<std::size_t>(owner.parent)];
            // DiskCatalog also bounds paths while listing directories.
            paths.push_back(!parent.empty() && parent.size() + 1 + owner.name.size() <= 1024
                            ? parent + '/' + owner.name : std::string{});
        }
    }
}

const std::string& DiskLibrary_ImGui::CatalogAllocation::ownerAt(std::size_t block) const
{
    static const std::string empty;
    const auto& owners = scan.map().owner;
    if (block >= owners.size() || owners[block] < 0) return empty;
    return paths[static_cast<std::size_t>(owners[block])];
}

void DiskLibrary_ImGui::renderCatalogBlocks()
{
    const auto* image = catalog_.prodosBlocks();
    if (!image) return;
    const auto* otherImage = catalogComparing_ ? catalogCompared_.prodosBlocks() : nullptr;
    catalogAllocation_.advance(*image);
    if (otherImage) catalogComparedAllocation_.advance(*otherImage);
    if (!catalogAllocation_.scan.finished() || (otherImage && !catalogComparedAllocation_.scan.finished())) {
        ImGui::TextUnformatted("Reading ProDOS allocation…");
        return;
    }

    const auto& map = catalogAllocation_.scan.map();
    const auto& otherMap = catalogComparedAllocation_.scan.map();
    const auto count = static_cast<int>(std::max(map.use.size(), otherImage ? otherMap.use.size() : 0));
    if (count == 0) return;
    catalogBlock_ = std::min(catalogBlock_, count - 1);

    const auto differs = [&](std::size_t block) {
        const auto* left = blockBytes(*image, block);
        const auto* right = blockBytes(*otherImage, block);
        return !left || !right || std::memcmp(left, right, kBlockBytes) != 0 ||
               map.use[block] != otherMap.use[block] ||
               catalogAllocation_.ownerAt(block) != catalogComparedAllocation_.ownerAt(block) ||
               map.ordinal[block] != otherMap.ordinal[block];
    };

    const std::string selected = catalogSelection_ >= 0
        ? catalog_.files()[static_cast<std::size_t>(catalogSelection_)].path : std::string{};
    bool jump = false;
    int blockInput = std::max(catalogBlock_, 0);
    ImGui::SetNextItemWidth(130.f);
    if (ImGui::InputInt("Block", &blockInput, 1, 16)) {
        catalogBlock_ = std::clamp(blockInput, 0, count - 1);
        jump = true;
    }
    if (!selected.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Find selected file")) {
            for (int i = 0; i < count; ++i) {
                if (catalogAllocation_.ownerAt(i) != selected) continue;
                catalogBlock_ = i;
                jump = true;
                break;
            }
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(selected.c_str());
    }

    if (catalogBlock_ >= 0 && catalogBlock_ < count) {
        const auto block = static_cast<std::size_t>(catalogBlock_);
        showBlock(map, block, otherImage ? "First image" : "Allocation");
        if (otherImage) {
            showBlock(otherMap, block, "Second image");
            const auto* left = blockBytes(*image, block);
            const auto* right = blockBytes(*otherImage, block);
            if (!left || !right) {
                ImGui::TextUnformatted("Block exists in only one image.");
            } else {
                if (map.use[block] != otherMap.use[block]) ImGui::TextUnformatted("Block use changed.");
                if (catalogAllocation_.ownerAt(block) != catalogComparedAllocation_.ownerAt(block))
                    ImGui::TextUnformatted("File or directory owning this block changed.");
                if (map.ordinal[block] != otherMap.ordinal[block])
                    ImGui::TextUnformatted("Position within the file changed.");
                const auto first = std::mismatch(left, left + kBlockBytes, right);
                if (first.first != left + kBlockBytes)
                    ImGui::Text("First differing byte $%03X ($%02X → $%02X).",
                                static_cast<unsigned>(first.first - left),
                                static_cast<unsigned>(*first.first), static_cast<unsigned>(*first.second));
                if (!differs(block)) ImGui::TextDisabled("Identical block.");
            }
        }
    }

    inspector::paint::drawVolumeLegend(map, true, true, ImGui::GetContentRegionAvail().x);
    if (otherImage) ImGui::TextDisabled("Amber outline marks a difference. Fill shows the first image.");

    constexpr int columns = 48;
    const float cell = std::clamp((ImGui::GetContentRegionAvail().x -
                                   ImGui::GetStyle().ScrollbarSize -
                                   2 * ImGui::GetStyle().WindowPadding.x) / columns, 6.f, 18.f);
    const int rowCount = (count + columns - 1) / columns;
    if (jump) ImGui::SetNextWindowScroll({-1.f, (catalogBlock_ / columns) * cell});
    if (ImGui::BeginChild("##catalog-block-grid", {}, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const bool hover = ImGui::IsWindowHovered();
        ImGuiListClipper clip;
        clip.Begin(rowCount, cell);
        while (clip.Step()) for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row) {
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            // The clipper advances by exactly one row including item spacing.
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
            ImGui::Dummy({columns * cell, cell});
            ImGui::PopStyleVar();
            for (int col = 0; col < columns; ++col) {
                const int block = row * columns + col;
                if (block >= count) break;
                const ImVec2 min{origin.x + col * cell, origin.y};
                const ImVec2 max{min.x + cell - 1.f, min.y + cell - 1.f};
                const auto color = diskview::volumeColour(map, static_cast<uint32_t>(block));
                draw->AddRectFilled(min, max, IM_COL32(color.r, color.g, color.b, 255));
                if (otherImage && differs(block))
                    draw->AddRect(min, max, IM_COL32(255, 170, 52, 255));
                if (block == catalogBlock_ || (!selected.empty() && catalogAllocation_.ownerAt(block) == selected))
                    draw->AddRect({min.x + 1.f, min.y + 1.f}, {max.x - 1.f, max.y - 1.f}, IM_COL32_WHITE);
                if (!hover || mouse.x < min.x || mouse.x >= max.x || mouse.y < min.y || mouse.y >= max.y ||
                    !ImGui::IsMouseHoveringRect(min, max)) continue;
                ImGui::BeginTooltip();
                ImGui::Text("Block %d ($%04X)", block, block);
                showBlock(map, block, otherImage ? "First image" : "Allocation");
                if (otherImage) showBlock(otherMap, block, "Second image");
                ImGui::EndTooltip();
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    catalogBlock_ = block;
                    const auto& owner = catalogAllocation_.ownerAt(block);
                    const auto& files = catalog_.files();
                    const auto file = std::lower_bound(files.begin(), files.end(), owner,
                        [](const DiskCatalog::File& f, const std::string& path) { return f.path < path; });
                    if (file != files.end() && file->path == owner && !file->directory) {
                        const int index = static_cast<int>(file - files.begin());
                        if (catalogSelection_ != index) selectCatalogFile(index);
                    }
                }
            }
        }
    }
    ImGui::EndChild();
}

}

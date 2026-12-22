// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "diskcommander/DiskCatalog.h"
#include "DiskInspectorHost.h"
#include "DiskInspectorPaint.h"
#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace pom2::inspector::paint {

const diskview::BlockVolumeScan* allocationFor(DiskInspectorPane& pane, const DriveView& drive)
{
    if (pane.allocationDrive != drive.id || pane.allocationPath != drive.path ||
        pane.allocationMedia != drive.mountId || pane.allocationLoaded != drive.loaded) {
        pane.allocationDrive = drive.id;
        pane.allocationPath = drive.path;
        pane.allocationMedia = drive.mountId;
        pane.allocationLoaded = drive.loaded;
        pane.allocationBlock = -1;
        pane.sectorImage.clear();
        pane.sectorVolume.reset();

        if (drive.loaded && drive.kind == Kind::Floppy525 && DiskCatalog::supportsPath(drive.path)) {
            // Disk II's live nibble stream is kept separately from its saved block layout.
            DiskCatalog catalog;
            std::string error;
            if (catalog.open(drive.path, error)) {
                if (const auto* blocks = catalog.prodosBlocks()) pane.sectorImage = *blocks;
            }
        }
    }

    if (!drive.loaded) return nullptr;
    if (drive.kind != Kind::Floppy525)
        return pane.volume.mediaId() == drive.mountId && pane.volume.map().prodos ? &pane.volume : nullptr;

    if (pane.sectorImage.empty()) return nullptr;
    if (!pane.sectorVolume.finished()) {
        constexpr std::size_t blockSize = prodosfs::kBlockBytes;
        const std::size_t blocks = pane.sectorImage.size() / blockSize;
        // The Peek contract: null when there is no such block.
        pane.sectorVolume.advance(1, static_cast<uint32_t>(blocks), 0,
                                  [&](uint32_t block) -> const uint8_t* {
                                      return block < blocks ? pane.sectorImage.data() + block * blockSize
                                                            : nullptr;
                                  });
        pane.sectorVolume.digest();
    }
    return &pane.sectorVolume;
}

void drawAllocation(DiskInspectorPane& pane, const diskview::BlockVolumeScan& scan,
                    const diskview::TrailTime* time, diskview::Rgb read, diskview::Rgb write)
{
    if (!scan.finished()) {
        ImGui::TextUnformatted("Reading ProDOS allocation…");
        return;
    }
    const auto& map = scan.map();
    const auto count = static_cast<int>(map.use.size());
    if (count == 0) return;
    auto& selected = pane.allocationBlock;
    selected = std::min(selected, count - 1);

    const int32_t owner = selected >= 0 ? map.owner[static_cast<std::size_t>(selected)] : -1;
    const auto& trail = pane.blocks;
    const bool live = time && trail.read.size() == map.use.size() && trail.write.size() == map.use.size();
    const auto level = [time](uint32_t stamp) -> uint8_t {
        return stamp ? static_cast<uint8_t>(std::max(time->level(stamp), .16f) * 255.f + .5f) : 0;
    };

    const auto available = ImGui::GetContentRegionAvail();
    const auto& style = ImGui::GetStyle();
    const float controls = ImGui::GetFrameHeightWithSpacing() * (time ? 2.f : 1.f);
    const float reserved = volumeLegendHeight(map, available.x) + controls + style.ItemSpacing.y;
    const float height = std::max(ImGui::GetFrameHeight(), std::floor(available.y - reserved));
    // The browser's GL has no vertex offset: one draw list holds 65 536
    // vertices, four a cell, and past that the picture is garbled. There the
    // cells grow (and the grid scrolls) so that no more than 12 000 show, and
    // a selected file is lightened, not outlined (2026-12-14).
    const bool oneIndexRange = !(ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasVtxOffset);
    const float smallest = std::max(4.f, ImGui::GetFontSize() * .45f);
    const float minimumCell = !oneIndexRange ? smallest
        : std::max(smallest, std::sqrt(std::max(0.f, available.x * height) / 12000.f));
    const int rowsThatFit = std::max(1, static_cast<int>((height - 2 * style.WindowPadding.y) / minimumCell));
    const int colsThatFit = std::max(1, static_cast<int>((available.x - 2 * style.WindowPadding.x) / minimumCell));
    const bool scroll = count > rowsThatFit * colsThatFit;
    const auto flags = scroll ? ImGuiWindowFlags_AlwaysVerticalScrollbar
                              : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::BeginChild("##allocation-grid", {0.f, height}, ImGuiChildFlags_Borders, flags)) {
        const auto room = ImGui::GetContentRegionAvail();
        const float width = std::max(1.f, room.x);
        const float innerHeight = std::max(1.f, room.y);
        // Keep cells close to square, using enough columns to fit all rows when possible.
        const int maxCols = std::clamp(static_cast<int>(width / minimumCell), 1, count);
        const int neededCols = (count + rowsThatFit - 1) / rowsThatFit;
        const int balancedCols = static_cast<int>(std::round(std::sqrt(count * width / innerHeight)));
        const int columns = std::clamp(balancedCols, std::min(neededCols, maxCols), maxCols);
        const int rows = (count + columns - 1) / columns;
        const float cellWidth = width / columns;
        const float cellHeight = scroll ? minimumCell : innerHeight / rows;
        const float gap = std::min(1.f, std::min(cellWidth, cellHeight) * .15f);

        const auto origin = ImGui::GetCursorScreenPos();
        ImGui::Dummy({width, rows * cellHeight});
        auto* draw = ImGui::GetWindowDrawList();
        const auto mouse = ImGui::GetMousePos();
        const bool hover = ImGui::IsWindowHovered();
        const int first = std::clamp(static_cast<int>(std::floor((draw->GetClipRectMin().y - origin.y) / cellHeight)),
                                     0, rows);
        const int end = std::clamp(static_cast<int>(std::ceil((draw->GetClipRectMax().y - origin.y) / cellHeight)),
                                   first, rows);
        for (int row = first; row < end; ++row) {
            for (int col = 0; col < columns; ++col) {
                const int block = row * columns + col;
                if (block >= count) break;
                const ImVec2 min{origin.x + col * cellWidth, origin.y + row * cellHeight};
                const ImVec2 max{min.x + cellWidth - gap, min.y + cellHeight - gap};
                const auto index = static_cast<std::size_t>(block);
                const auto rgb = diskview::volumeColour(map, static_cast<uint32_t>(block));
                const auto activity = live ? diskview::BlockCell{level(trail.read[index]), level(trail.write[index]), true}
                                           : diskview::BlockCell{};
                const bool ofFile = owner >= 0 && map.owner[index] == owner;
                auto fill = diskview::blockColour(activity, rgb, read, write);
                if (oneIndexRange && ofFile)
                    for (const int shift : {IM_COL32_R_SHIFT, IM_COL32_G_SHIFT, IM_COL32_B_SHIFT})
                        fill += ((255u - ((fill >> shift) & 255u)) * 3 / 5) << shift;
                draw->AddRectFilled(min, max, fill);
                if (block == selected || (ofFile && !oneIndexRange))
                    draw->AddRect({min.x + gap, min.y + gap}, {max.x - gap, max.y - gap}, IM_COL32_WHITE);
                if (live && trail.last == block) {
                    const float fresh = time->level(trail.lastWrite ? trail.write[index] : trail.read[index]);
                    if (fresh > 0) draw->AddRect(min, max, colour(trail.lastWrite ? write : read, fresh), 0.f, 0, 2.f);
                }
                if (!hover || mouse.x < min.x || mouse.x >= max.x || mouse.y < min.y || mouse.y >= max.y ||
                    !ImGui::IsMouseHoveringRect(min, max)) continue;
                ImGui::BeginTooltip();
                ImGui::Text("Block %d ($%04X)", block, block);
                const auto what = holds(map, static_cast<uint32_t>(block));
                if (!what.empty()) ImGui::TextUnformatted(what.c_str());
                if (live) {
                    const auto lastRead = time->ageSeconds(trail.read[index]);
                    const auto lastWrite = time->ageSeconds(trail.write[index]);
                    if (lastRead >= 0) ImGui::TextDisabled("Read %.1f s ago", lastRead);
                    if (lastWrite >= 0) ImGui::TextDisabled("Written %.1f s ago", lastWrite);
                }
                ImGui::EndTooltip();
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) selected = block;
            }
        }
    }
    ImGui::EndChild();
    drawVolumeLegend(map, true, true, available.x);
}

}

// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskLibrary_ImGui.h"

#include "AtomicFileReplace.h"
#include "DiskInspectorPaint.h"
#include "NativeFileDialog.h"
#include "Pom2GL.h"
#include "Utf8Path.h"
#include "imgui.h"

#include <algorithm>
#include <cstdio>

namespace pom2 {

DiskLibrary_ImGui::~DiskLibrary_ImGui()
{
    if (catalogPreviewTexture_) glDeleteTextures(1, &catalogPreviewTexture_);
}

void DiskLibrary_ImGui::resetCatalogComparison()
{
    catalogHasDiff_ = false;
    catalogDiff_.clear();
    catalogCompared_ = {};
    catalogComparedAllocation_ = {};
}

void DiskLibrary_ImGui::openCatalog(const std::string& path, bool compare)
{
    catalog_ = DiskCatalog{};
    catalogAllocation_ = {};
    catalogBlock_ = -1;
    catalogPath_ = path;
    catalogOpen_ = true;
    catalogComparing_ = compare;
    selectCatalogFile(-1);
    catalogOther_[0] = '\0';
    resetCatalogComparison();
    catalogError_.clear();
    (void)catalog_.open(path, catalogError_);
}

void DiskLibrary_ImGui::selectCatalogFile(int index)
{
    if (catalogPreviewTexture_) {
        glDeleteTextures(1, &catalogPreviewTexture_);
        catalogPreviewTexture_ = 0;
    }
    catalogPreview_ = {};
    catalogPreviewResetScroll_ = true;
    catalogSelection_ = index;
    catalogOutput_[0] = '\0';
}

void DiskLibrary_ImGui::renderCatalogPreview()
{
    if (catalogSelection_ < 0) {
        ImGui::TextDisabled("Select a file to preview it.");
        return;
    }
    const auto& file = catalog_.files()[static_cast<std::size_t>(catalogSelection_)];
    if (catalogPreview_.format.empty() && catalogPreview_.message.empty()) {
        std::vector<uint8_t> bytes;
        if (catalog_.read(file.path, bytes, catalogPreview_.message))
            catalogPreview_ = previewDiskFile(catalog_.isProDOS(), file.type, file.aux, bytes);
        if (!catalogPreview_.rgba.empty()) {
            inspector::paint::uploadRgba(catalogPreviewTexture_, catalogPreview_.rgba.data(),
                                         catalogPreview_.width, catalogPreview_.height, false);
            catalogPreview_.rgba = {};
        }
    }
    ImGui::TextUnformatted(file.path.c_str());
    if (!catalogPreview_.format.empty()) ImGui::TextDisabled("%s", catalogPreview_.format.c_str());
    if (!catalogPreview_.message.empty()) ImGui::TextWrapped("%s", catalogPreview_.message.c_str());
    if (!catalogPreview_.text.empty()) ImGui::TextUnformatted(catalogPreview_.text.c_str());
    if (catalogPreviewTexture_) {
        // HGR and DHGR cover the same area on the Apple II screen.
        const float width = std::min(ImGui::GetContentRegionAvail().x, 560.f);
        ImGui::Image(static_cast<ImTextureID>(catalogPreviewTexture_), {width, width * 384.f / 560.f});
    }
}

void DiskLibrary_ImGui::renderCatalog()
{
    if (!catalogOpen_) return;
    ImGui::SetNextWindowSize(ImVec2(780, 520), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Disk contents", &catalogOpen_)) { ImGui::End(); return; }
    ImGui::TextWrapped("%s", catalogPath_.c_str());
    ImGui::TextUnformatted(catalog_.volume().c_str());
    ImGui::Checkbox("Compare with another image", &catalogComparing_);
    if (catalogComparing_) {
        if (ImGui::InputText("Other image", catalogOther_.data(), catalogOther_.size()))
            resetCatalogComparison();
        if (nativeFileDialogAvailable()) {
            ImGui::SameLine();
            if (ImGui::Button("Browse…")) {
                std::string chosen;
                if (nativeFileDialog(false, "Compare disk images", "po,dsk,do,hdv,image,2mg,2img", {}, {}, chosen) ==
                    FileDialogResult::Selected) {
                    if (chosen.size() < catalogOther_.size()) {
                        std::snprintf(catalogOther_.data(), catalogOther_.size(), "%s", chosen.c_str());
                        resetCatalogComparison();
                    } else catalogError_ = "The selected path is too long";
                }
            }
        }
        if (ImGui::Button("Compare")) {
            resetCatalogComparison();
            catalogError_.clear();
            catalogHasDiff_ = catalogCompared_.open(catalogOther_.data(), catalogError_) &&
                              catalog_.compare(catalogCompared_, catalogDiff_, catalogError_);
        }
        if (catalogHasDiff_ && catalogDiff_.empty()) ImGui::TextUnformatted("No file differences");
    } else if (catalogSelection_ >= 0) {
        const auto& file = catalog_.files()[static_cast<std::size_t>(catalogSelection_)];
        ImGui::InputText("Extract to", catalogOutput_.data(), catalogOutput_.size());
        if (nativeFileDialogAvailable()) {
            ImGui::SameLine();
            if (ImGui::Button("Save as…")) {
                std::string chosen;
                if (nativeFileDialog(true, "Extract file", {}, {}, utf8(fsPath(file.path).filename()), chosen) ==
                    FileDialogResult::Selected) {
                    if (chosen.size() < catalogOutput_.size())
                        std::snprintf(catalogOutput_.data(), catalogOutput_.size(), "%s", chosen.c_str());
                    else catalogError_ = "The selected path is too long";
                }
            }
        }
        ImGui::BeginDisabled(catalogOutput_[0] == 0);
        if (ImGui::Button("Extract")) {
            std::vector<uint8_t> bytes;
            catalogError_.clear();
            if (catalog_.read(file.path, bytes, catalogError_)) {
                std::error_code ec;
                if (!writeFileAtomic(fsPath(catalogOutput_.data()), bytes.data(), bytes.size(), ec, false))
                    catalogError_ = "Extraction failed: " + ec.message();
                else
                    catalogError_ = "Extracted " + file.path;
            }
        }
        ImGui::EndDisabled();
    }
    if (!catalogError_.empty()) ImGui::TextWrapped("%s", catalogError_.c_str());
    if (!ImGui::BeginTabBar("##disk-catalog-tabs")) { ImGui::End(); return; }
    if (ImGui::BeginTabItem(catalogComparing_ ? "File differences###catalog-files" : "Files###catalog-files")) {
        const float width = catalogComparing_ ? 0.f : ImGui::GetContentRegionAvail().x * .44f;
        if (ImGui::BeginChild("##disk-catalog-rows", {width, 0}, ImGuiChildFlags_Borders,
                             ImGuiWindowFlags_HorizontalScrollbar)) {
            ImGuiListClipper clip;
            if (catalogComparing_) {
                clip.Begin(static_cast<int>(catalogDiff_.size()));
                while (clip.Step()) for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                    const auto& change = catalogDiff_[static_cast<std::size_t>(i)];
                    using Change = DiskCatalog::Change;
                    ImGui::Text("%s  %s   %s", change.kind == Change::Added ? "Added" :
                                change.kind == Change::Removed ? "Removed" : "Modified",
                                change.path.c_str(), change.reason.c_str());
                }
            } else {
                const auto& files = catalog_.files();
                clip.Begin(static_cast<int>(files.size()));
                while (clip.Step()) for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                    const auto& file = files[static_cast<std::size_t>(i)];
                    ImGui::PushID(i);
                    if (file.directory) ImGui::Text("%s/", file.path.c_str());
                    else {
                        const std::string label = file.path + "   " + std::to_string(file.size) + " bytes";
                        const auto start = ImGui::GetCursorScreenPos();
                        const float rowWidth = std::max(ImGui::GetContentRegionAvail().x,
                                                        ImGui::CalcTextSize(label.c_str()).x);
                        if (ImGui::Selectable("##file", i == catalogSelection_, 0, {rowWidth, 0})) {
                            selectCatalogFile(i);
                            catalogError_.clear();
                        }
                        ImGui::GetWindowDrawList()->AddText(start, ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
                    }
                    ImGui::PopID();
                }
            }
        }
        ImGui::EndChild();
        if (!catalogComparing_) {
            ImGui::SameLine();
            if (catalogPreviewResetScroll_) {
                ImGui::SetNextWindowScroll({0, 0});
                catalogPreviewResetScroll_ = false;
            }
            if (ImGui::BeginChild("##disk-file-preview", {}, ImGuiChildFlags_Borders,
                                  ImGuiWindowFlags_HorizontalScrollbar))
                renderCatalogPreview();
            ImGui::EndChild();
        }
        ImGui::EndTabItem();
    }
    if (catalog_.isProDOS() && ImGui::BeginTabItem("Block map")) {
        renderCatalogBlocks();
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    ImGui::End();
}

}

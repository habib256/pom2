// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskLibrary_ImGui.h"

#include "AtomicFileReplace.h"
#include "Sha256.h"
#include <fstream>
#include "DiskInspectorPaint.h"
#include "MediaSource.h"
#include "NativeFileDialog.h"
#include "Pom2GL.h"
#include "Utf8Path.h"
#include "hgrpaint/PaintLayout.h"
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <utility>

namespace pom2 {

// A sidecar describes only the exact byte stream for which it was produced.
static std::string readCaptureReview(const std::string& path)
{
    std::ifstream report(fsPath(path + ".pom2-review"), std::ios::binary | std::ios::ate);
    if (!report) return "No capture report. Generate one with tools/review_capture.py.";
    if (report.tellg() > 2048) return "Invalid capture report.";
    report.seekg(0);
    std::string header, hash, boot, copy, fs, reference, oracle, extra;
    if (!std::getline(report, header) || header != "POM2-CAPTURE-1" ||
        !std::getline(report, hash) || !std::getline(report, boot) || !std::getline(report, copy) ||
        !std::getline(report, fs) || !std::getline(report, reference) || !std::getline(report, oracle) ||
        reference.rfind("Reference SHA-256: ", 0) != 0 || std::getline(report, extra)) return "Invalid capture report.";
    if ((boot != "Boot: matched-oracle" && boot != "Boot: oracle-missed" && boot != "Boot: untested") ||
        (copy != "Copy: matches-reference" && copy != "Copy: differs-from-reference" && copy != "Copy: no-reference") ||
        (fs != "Filesystem: raw-unassessed" && fs != "Filesystem: referenced-sectors-allocated" &&
         fs != "Filesystem: inconsistent" && fs != "Filesystem: unrecognized")) return "Invalid capture report.";
    std::ifstream file(fsPath(path), std::ios::binary | std::ios::ate);
    const auto length = file.tellg();
    if (length < 0 || length > 64 * 1024 * 1024) return "Capture report could not be checked.";
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), length) ||
        file.peek() != std::char_traits<char>::eof() || file.bad() || sha256Hex(bytes.data(), bytes.size()) != hash) return "Capture report no longer matches this image.";
    return boot + "\n" + copy + "\n" + fs + "\n" + reference + "\n" + oracle;
}

DiskLibrary_ImGui::~DiskLibrary_ImGui()
{
    if (catalogPreviewTexture_) glDeleteTextures(1, &catalogPreviewTexture_);
}

void DiskLibrary_ImGui::openCatalog(const std::string& path)
{
    catalog_ = DiskCatalog{};
    catalogPath_ = path;
    captureReview_ = readCaptureReview(path);
    catalogOpen_ = true;
    catalogFocusRequested_ = true;
    catalogExtraction_ = -1;
    selectCatalogFile(-1);
    catalogError_.clear();
    (void)catalog_.open(path, catalogError_);
    catalogSearch_[0] = '\0';
    updateCatalogRows();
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
    ImGui::TextWrapped("%s", file.path.c_str());
    if (!catalogPreview_.format.empty()) ImGui::TextDisabled("%s", catalogPreview_.format.c_str());
    if (!catalogPreview_.message.empty()) ImGui::TextWrapped("%s", catalogPreview_.message.c_str());
    if (!catalogPreview_.text.empty()) {
        ImGui::PushTextWrapPos(0.f);
        ImGui::TextUnformatted(catalogPreview_.text.c_str());
        ImGui::PopTextWrapPos();
    }
    if (catalogPreviewTexture_) {
        // HGR and DHGR have the same displayed proportions.
        constexpr float aspect = 280.f / 192.f;
        const auto available = ImGui::GetContentRegionAvail();
        const float width = std::min(available.x, available.y * aspect);
        if (width > 0.f)
            ImGui::Image(static_cast<ImTextureID>(catalogPreviewTexture_), {width, width / aspect});
    }
}

void DiskLibrary_ImGui::extractCatalogFile(int index, const std::string& destination)
{
    const auto& file = catalog_.files()[static_cast<std::size_t>(index)];
    std::vector<uint8_t> bytes;
    catalogError_.clear();
    if (!catalog_.read(file.path, bytes, catalogError_)) return;

    std::error_code ec;
    if (!writeFileAtomic(fsPath(destination), bytes.data(), bytes.size(), ec, false))
        catalogError_ = "Extraction failed: " + ec.message();
    else
        catalogError_ = "Extracted " + file.path;
}

void DiskLibrary_ImGui::updateCatalogRows()
{
    const auto& files = catalog_.files();
    catalogRows_.clear();
    catalogRows_.reserve(files.size());
    for (std::size_t i = 0; i < files.size(); ++i)
        if (!catalogSearch_[0] ||
            ImStristr(files[i].path.c_str(), nullptr, catalogSearch_.data(), nullptr))
            catalogRows_.push_back(static_cast<int>(i));
}

bool DiskLibrary_ImGui::renderCatalogFiles()
{
    ImGui::SetNextItemWidth(-1.f);
    const bool filtered = ImGui::InputTextWithHint("##catalog-search", "Search files by name",
                                                  catalogSearch_.data(), catalogSearch_.size(),
                                                  ImGuiInputTextFlags_EscapeClearsAll);
    if (filtered) updateCatalogRows();
    if (catalogSelection_ >= 0 &&
        !std::binary_search(catalogRows_.begin(), catalogRows_.end(), catalogSelection_))
        selectCatalogFile(-1);

    const auto& files = catalog_.files();
    const int count = static_cast<int>(catalogRows_.size());
    const auto selected = std::lower_bound(catalogRows_.begin(), catalogRows_.end(), catalogSelection_);
    const int current = catalogSelection_ >= 0 ? static_cast<int>(selected - catalogRows_.begin()) : -1;
    int reveal = filtered ? current : -1;
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
        hgrpaint::layout::holdKeyboard();
        const auto& keys = ImGui::GetIO();
        if (!keys.KeyAlt && !keys.KeyCtrl && !keys.KeySuper && !keys.KeyShift &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
            const int direction = int(ImGui::IsKeyPressed(ImGuiKey_DownArrow)) -
                                  int(ImGui::IsKeyPressed(ImGuiKey_UpArrow));
            if (direction) {
                const int start = current >= 0 ? current : direction > 0 ? -1 : count;
                for (int row = start + direction; row >= 0 && row < count; row += direction) {
                    const int index = catalogRows_[static_cast<std::size_t>(row)];
                    if (files[static_cast<std::size_t>(index)].directory) continue;
                    selectCatalogFile(index);
                    catalogError_.clear();
                    reveal = row;
                    break;
                }
            }
        }
    }

    bool requestExtract = false;
    if (filtered && reveal < 0) ImGui::SetNextWindowScroll({-1.f, 0.f});
    if (ImGui::BeginChild("##disk-catalog-rows", {}, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        if (count == 0) ImGui::TextDisabled(catalogSearch_[0] ? "No files match." : "No files.");
        ImGuiListClipper clip;
        clip.Begin(count);
        if (reveal >= 0) clip.IncludeItemByIndex(reveal);
        while (clip.Step()) for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row) {
            const int index = catalogRows_[static_cast<std::size_t>(row)];
            const auto& file = files[static_cast<std::size_t>(index)];
            ImGui::PushID(index);
            if (file.directory) {
                ImGui::Text("%s/", file.path.c_str());
            } else {
                const std::string label = file.path + "   " + std::to_string(file.size) + " bytes";
                const auto start = ImGui::GetCursorScreenPos();
                const float rowWidth = std::max(ImGui::GetContentRegionAvail().x,
                                                ImGui::CalcTextSize(label.c_str()).x);
                if (ImGui::Selectable("##file", index == catalogSelection_, 0, {rowWidth, 0})) {
                    if (index != catalogSelection_) selectCatalogFile(index);
                    catalogError_.clear();
                }
                if (row == reveal && !ImGui::IsItemVisible()) ImGui::SetScrollHereY();
                if (ImGui::BeginPopupContextItem("##file-actions")) {
                    if (ImGui::MenuItem("Extract to…")) {
                        if (catalogSelection_ != index) selectCatalogFile(index);
                        requestExtract = true;
                    }
                    ImGui::EndPopup();
                }
                ImGui::GetWindowDrawList()->AddText(start, ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    return requestExtract;
}

void DiskLibrary_ImGui::renderCatalog(const ListMountedDisks& listMounted)
{
    if (!catalogOpen_) return;
    const bool opening = std::exchange(catalogFocusRequested_, false);
    if (opening) {
        ImGui::SetNextWindowFocus();
        ImGui::SetNextWindowCollapsed(false);
    }
    ImGui::SetNextWindowSize(ImVec2(780, 520), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Disk contents", &catalogOpen_)) { ImGui::End(); return; }
    const auto& volume = catalog_.volume();
    const float left = ImGui::GetCursorPosX();
    const float volumeWidth = ImGui::CalcTextSize(volume.c_str()).x;
    const float volumeX = left + ImGui::GetContentRegionAvail().x - volumeWidth;
    const float wrapX = volumeX - ImGui::GetStyle().ItemSpacing.x;
    if (volume.empty()) {
        ImGui::TextWrapped("%s", catalogPath_.c_str());
    } else if (wrapX - left >= ImGui::GetFontSize() * 8.f) {
        ImGui::PushTextWrapPos(wrapX);
        ImGui::TextUnformatted(catalogPath_.c_str());
        ImGui::PopTextWrapPos();
        ImGui::SameLine(volumeX);
        ImGui::TextUnformatted(volume.c_str());
    } else {
        ImGui::SetCursorPosX(std::max(left, volumeX));
        ImGui::TextWrapped("%s", volume.c_str());
        ImGui::TextWrapped("%s", catalogPath_.c_str());
    }
    if (listMounted) {
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("Mounted disks").x + 4 * ImGui::GetFontSize());
        if (ImGui::BeginCombo("##catalog-mounted", "Mounted disks")) {
            const auto mounted = listMounted();
            if (mounted.empty()) ImGui::TextDisabled("No mounted disks.");
            for (const auto& disk : mounted) {
                const std::string label = disk.location + " · " + mediaDisplayName(disk.path);
                ImGui::PushID(disk.location.c_str());
                ImGui::PushID(disk.path.c_str());
                const bool select = ImGui::Selectable(label.c_str(), disk.path == catalogPath_);
                ImGui::PopID();
                ImGui::PopID();
                if (select && disk.path != catalogPath_) {
                    ImGui::EndCombo();
                    openCatalog(disk.path);
                    ImGui::End();
                    return;
                }
            }
            ImGui::EndCombo();
        }
    }
    bool requestExtract = false;
    ImGui::TextWrapped("%s", captureReview_.c_str());
    if (!catalogError_.empty()) ImGui::TextWrapped("%s", catalogError_.c_str());
    constexpr ImGuiTableFlags paneFlags = ImGuiTableFlags_Resizable |
                                         ImGuiTableFlags_BordersInnerV |
                                         ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##catalog-panes", 2, paneFlags)) {
        ImGui::TableSetupColumn("Files", ImGuiTableColumnFlags_WidthStretch, .44f);
        ImGui::TableSetupColumn("Preview", ImGuiTableColumnFlags_WidthStretch, .56f);
        ImGui::TableNextColumn();
        requestExtract = renderCatalogFiles();
        ImGui::TableNextColumn();
        if (catalogPreviewResetScroll_) {
            ImGui::SetNextWindowScroll({0, 0});
            catalogPreviewResetScroll_ = false;
        }
        if (ImGui::BeginChild("##disk-file-preview", {}, ImGuiChildFlags_Borders))
            renderCatalogPreview();
        ImGui::EndChild();
        ImGui::EndTable();
    }
    constexpr const char* extractPopup = "Extract file##catalog";
    if (requestExtract) {
        const auto& file = catalog_.files()[static_cast<std::size_t>(catalogSelection_)];
        std::string destination;
        const auto picked = nativeFileDialog(true, "Extract file", {}, {},
                                             utf8(fsPath(file.path).filename()), destination);
        if (picked == FileDialogResult::Selected) extractCatalogFile(catalogSelection_, destination);
        if (picked == FileDialogResult::Unavailable) {
            catalogExtraction_ = catalogSelection_;
            catalogOutput_[0] = '\0';
            ImGui::OpenPopup(extractPopup);
        }
    }
    if (ImGui::BeginPopupModal(extractPopup, nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        if (catalogExtraction_ < 0) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            ImGui::End();
            return;
        }
        const auto& file = catalog_.files()[static_cast<std::size_t>(catalogExtraction_)];
        ImGui::TextUnformatted(file.path.c_str());
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 28);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputTextWithHint("##catalog-output", "Enter the destination file path",
                                                   catalogOutput_.data(), catalogOutput_.size(),
                                                   ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::BeginDisabled(catalogOutput_[0] == 0);
        const bool extract = ImGui::Button("Extract");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            catalogExtraction_ = -1;
            ImGui::CloseCurrentPopup();
        } else if ((enter || extract) && catalogOutput_[0] != 0) {
            extractCatalogFile(catalogExtraction_, catalogOutput_.data());
            catalogExtraction_ = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::End();
}

}

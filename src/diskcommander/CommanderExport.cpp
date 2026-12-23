// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
// Disk Commander: Save as — the preview in a form host programs open (a PNG,
// UTF-8 text, CSV), beside Extract, which keeps the original bytes. What is
// written is decided in PreviewExport.h; this file asks where.
#include "CommanderState.h"

#include "AtomicFileReplace.h"
#include "MediaAutosave.h"
#include "diskcommander/CommanderMediaGuard.h"
// Keep PNG export independent of the host's image writer.
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include "PngFile.h"
#include "Utf8Path.h"
#include "diskcommander/PreviewExport.h"
#include "imgui.h"

namespace pom2 {

void DiskCommander_ImGui::State::CatalogPane::saveCatalogPreview(const std::string& destination, bool replace)
{
    if (catalogSelection_ < 0) return;
    const auto kind = previewSaveKind(catalogPreview_, catalogPreviewTexture_ != 0);
    std::error_code ec;
    // As Extract: never over the image being browsed, nor one a drive or an
    // ADTPro server holds (CommanderMediaGuard.h).
    if (replace && (commanderMediaInUse(destination) ||
                    std::filesystem::equivalent(fsPath(destination), fsPath(catalogPath_), ec))) {
        catalogError_ = "Save failed: choose a file other than a disk image in use";
        return;
    }
    ec.clear();
    bool ok = false;
    if (kind == PreviewSaveKind::Picture) {
        std::vector<uint32_t> scratch;
        const uint32_t* pixels = catalogPreview_.frameDelayMs.empty()
            ? catalogStill_.data()
            : previewFramePixels(catalogPreview_, static_cast<std::size_t>(std::max(0, catalogPlayback_.frame)), scratch);
        if (!pixels || (catalogPreview_.frameDelayMs.empty() &&
                        catalogStill_.size() != std::size_t(catalogPreview_.width) * catalogPreview_.height)) {
            catalogError_ = "Save failed: the picture is not available";
            return;
        }
        std::vector<uint32_t> shaped;
        int height = 0;
        pictureForSaving(pixels, catalogPreview_.width, catalogPreview_.height, catalogPreview_.aspect, shaped, height);
        // A typed path never replaces: the publish itself refuses an existing
        // file. A check before it left a window another program could fill.
        ok = writeRgbaPng(fsPath(destination), shaped.data(), catalogPreview_.width, height, ec, replace);
    } else if (kind == PreviewSaveKind::Text || kind == PreviewSaveKind::Worksheet) {
        const std::string text = kind == PreviewSaveKind::Text ? catalogPreview_.text
                                                               : worksheetCsv(catalogPreview_, catalogFormulas_);
        ok = writeFileAtomic(fsPath(destination), text.data(), text.size(), ec, replace);
    } else {
        return;
    }
    catalogError_ = ok ? "Saved " + destination : "Save failed: " + ec.message();
}

void DiskCommander_ImGui::State::CatalogPane::renderCatalogSaveAs()
{
    if (catalogSelection_ < 0 || catalogPreview_.work) return;
    const auto kind = previewSaveKind(catalogPreview_, catalogPreviewTexture_ != 0);
    if (kind == PreviewSaveKind::None) return;
    const char* label = kind == PreviewSaveKind::Picture ? "Save as PNG…"
                      : kind == PreviewSaveKind::Worksheet ? "Save as CSV…" : "Save as text…";
    if (ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize(label).x + 2 * ImGui::GetFontSize())
        ImGui::SameLine();
    constexpr const char* typed = "Save preview##catalog";
    if (ImGui::Button(label)) {
        const auto& file = entries()[static_cast<std::size_t>(catalogSelection_)];
        std::string destination;
        const auto picked = services_.pick(DiskCommanderHost::Dialog::Save, "Save preview", {},
                                             previewSaveName(file.path, kind), destination);
        if (picked == DiskCommanderHost::Choice::Selected) saveCatalogPreview(destination, true);
        if (picked == DiskCommanderHost::Choice::Unavailable) {
            catalogSaveOutput_[0] = '\0';
            catalogSaveTyped_ = true;
        }
    }
    ImGui::SetItemTooltip(kind == PreviewSaveKind::Picture
        ? "The picture as shown, its rows repeated to keep its shape. Extract keeps the original file."
        : "What the preview shows, for programs on this computer. Extract keeps the original file.");
    if (std::exchange(catalogSaveTyped_, false)) ImGui::OpenPopup(typed);
    if (ImGui::BeginPopupModal(typed, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 28);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputTextWithHint("##catalog-save", "Enter the destination file path",
                                                   catalogSaveOutput_.data(), catalogSaveOutput_.size(),
                                                   ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::BeginDisabled(catalogSaveOutput_[0] == 0);
        const bool save = ImGui::Button("Save");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ImGui::CloseCurrentPopup();
        } else if ((enter || save) && catalogSaveOutput_[0] != 0) {
            // A typed path never replaces a file, as Extract's does not.
            saveCatalogPreview(catalogSaveOutput_.data(), false);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

} // namespace pom2

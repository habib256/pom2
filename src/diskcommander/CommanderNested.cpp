// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
// Disk Commander: a disk image or an archive found in the catalog, opened in
// place of the catalog it was found in, and the way back out. Nothing is
// extracted to the host, and only a partition is written back (DiskCatalog::
// place): the inner catalog reads the bytes the outer one
// read, and the outer one waits in catalogParents_ until Up comes back to it.
#include "CommanderState.h"

#include "MediaSource.h"
#include "Utf8Path.h"
#include "imgui.h"

namespace pom2 {

// Deep enough for a disk inside an archive inside a disk inside an archive.
constexpr std::size_t kMaxNestedCatalogs = 6;

void DiskCommander_ImGui::State::CatalogPane::openNestedCatalog(int index)
{
    if (host() && catalogFileOpenable(index)) {
        openCatalog(utf8(fsPath(hostPath_) / fsPath(entries()[index].path)));
        return;
    }
    if (index < 0 || static_cast<std::size_t>(index) >= catalog_.files().size()) return;
    const auto file = catalog_.files()[static_cast<std::size_t>(index)];
    if (catalogParents_.size() >= kMaxNestedCatalogs) {
        catalogError_ = "Too many disks and archives opened one inside another";
        return;
    }
    std::vector<uint8_t> bytes;
    std::string name, error;
    if (!catalog_.readForOpening(file, bytes, name, error)) {
        catalogError_ = "Cannot open " + file.path + ": " + error;
        return;
    }
    DiskCatalog inner;
    if (!inner.openNested(std::move(bytes), name, error)) {
        catalogError_ = "Cannot open " + file.path + ": " + error;
        return;
    }
    if (catalogParents_.empty()) catalog_.placeInside(file, inner);
    const std::string outer = catalogLocation_.empty() ? mediaDisplayName(catalogPath_) : catalogLocation_;
    // The preview may hold a reader of this catalog (a film's companions).
    selectCatalogFile(-1);
    catalogExpanded_ = false;
    catalogParents_.push_back({std::move(catalog_), outer, catalogDirectory_, index, catalogView_});
    catalog_ = std::move(inner);
    catalogLocation_ = outer + " > " + file.path;
    catalogDirectory_.clear();
    catalogView_ = -1;
    catalogSearch_[0] = '\0';
    catalogError_.clear();
    updateCatalogRows();
}

bool DiskCommander_ImGui::State::CatalogPane::catalogFileOpenable(int index) const
{
    if (index < 0 || static_cast<std::size_t>(index) >= entries().size()) return false;
    if (host()) return DiskCatalog::supportsPath(entries()[index].path);
    return catalog_.canOpen(catalog_.files()[static_cast<std::size_t>(index)]) ||
           (index == catalogSelection_ && catalogContentOpenable_);
}

void DiskCommander_ImGui::State::CatalogPane::closeNestedCatalog()
{
    if (catalogParents_.empty()) return;
    selectCatalogFile(-1);
    catalogExpanded_ = false;
    auto level = std::move(catalogParents_.back());
    catalogParents_.pop_back();
    catalog_ = std::move(level.catalog);
    catalogLocation_ = catalogParents_.empty() ? std::string() : level.location;
    catalogDirectory_ = level.directory;
    catalogView_ = level.view;
    catalogSearch_[0] = '\0';
    catalogError_.clear();
    updateCatalogRows();
    selectCatalogFile(level.selection);
}

void DiskCommander_ImGui::State::CatalogPane::reopenPartition(const VolumePlace& place)
{
    for (std::size_t i = 0; i < catalog_.files().size(); ++i) {
        if (!catalog_.isAt(catalog_.files()[i], place)) continue;
        openNestedCatalog(int(i));
        return;
    }
}

void DiskCommander_ImGui::State::CatalogPane::renderCatalogLocation()
{
    if (catalogParents_.empty()) return;
    // The path above says where this catalog was found; Close goes back there.
    const std::string back = catalogParents_.back().location;
    if (ImGui::Button("Close")) {
        closeNestedCatalog();
        return;
    }
    ImGui::SetItemTooltip("Back to %s", back.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled(catalog_.place() ? "A partition of %s" : "Opened from the catalog of %s, read only", back.c_str());
}

} // namespace pom2

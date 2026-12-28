// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "CommanderState.h"
#include "AtomicFileReplace.h"
#include "HostFileTag.h"
#include "MediaSource.h"
#include "Utf8Path.h"
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <utility>

namespace pom2 {
namespace fs = std::filesystem;

struct DragEntry { const void* pane; int index; };
static constexpr auto commanderTitle = "Disk Commander###Disk contents";

bool DiskCommander_ImGui::State::catalogHasFocus() const
{
    // Called from GLFW between ImGui frames as well as by the rewind poll.
    if (!catalogOpen_ || !ImGui::GetCurrentContext()) return false;
    auto* window = ImGui::FindWindowByName(commanderTitle);
    auto* focus = ImGui::GetCurrentContext()->NavWindow;
    return window && !window->Collapsed && focus && ImGui::IsWindowChildOf(focus, window, true, false);
}

void DiskCommander_ImGui::State::openCatalog(const std::string& path)
{
    transfer_ = {};
    dialog_ = {};
    panes_[activePane_].openCatalog(path);
    auto& other = panes_[1-activePane_];
    if (!other.host() && other.catalogPath_.empty()) {
#ifdef __EMSCRIPTEN__
        quickView_ = true;
#else
        std::error_code ec;
        const auto image = fs::absolute(fsPath(path), ec);
        if (!ec) other.openHost(utf8(image.parent_path()));
#endif
    }
    catalogOpen_ = catalogFocusRequested_ = true;
}

std::string DiskCommander_ImGui::State::CatalogPane::location() const
{
    if (host()) return hostPath_;
    return (catalogParents_.empty() ? catalogPath_ : catalogLocation_) + " /" + catalogDirectory_;
}

void DiskCommander_ImGui::State::CatalogPane::openHost(const std::string& path)
{
    std::error_code ec;
    const auto root = fs::canonical(fsPath(path), ec);
    std::vector<DiskCatalog::File> rows;
    if (!ec) {
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code status;
            DiskCatalog::File row;
            row.path = utf8(it->path().filename());
            row.directory = it->is_directory(status);
            if (!row.directory) {
                if (!it->is_regular_file(status)) continue;
                const auto size = it->file_size(status);
                row.readable = !status && size <= UINT32_MAX;
                if (row.readable) row.size = static_cast<uint32_t>(size);
            }
            rows.push_back(std::move(row));
        }
    }
    if (ec) { catalogError_ = ec.message(); return; }
    opening_.cancel();   // an image still being read is not shown over the folder
    afterOpen_ = {};
    selectCatalogFile(-1);
    catalog_ = {};
    catalogParents_.clear();
    catalogPath_.clear();
    catalogLocation_.clear();
    catalogDirectory_.clear();
    catalogError_.clear();
    captureReview_.clear();
    catalogView_ = -1;
    catalogSearch_[0] = 0;
    catalogExpanded_ = false;
    hostPath_ = utf8(root);
    hostFiles_ = std::move(rows);
    updateCatalogRows();
}

bool DiskCommander_ImGui::State::CatalogPane::readPreview(const DiskCatalog::File& file,
        std::vector<uint8_t>& bytes, std::string& error, bool records)
{
    if (!host()) return records ? catalog_.readDosRecords(file, bytes, error)
                                : catalog_.read(file.path, bytes, error);
    if (file.size > (16u << 20)) { error = "Host preview limit is 16 MiB"; return false; }
    std::ifstream in(fsPath(hostPath_) / fsPath(file.path), std::ios::binary);
    bytes.resize(file.size);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), file.size) ||
        in.peek() != std::char_traits<char>::eof() || in.bad()) {
        error = "File changed or unreadable. Refresh the panel.";
        return false;
    }
    return true;
}

void DiskCommander_ImGui::State::CatalogPane::refresh()
{
    if (host()) { openHost(hostPath_); return; }
    const auto dir = catalogDirectory_;
    const auto path = catalogPath_;
    const auto partition = catalogParents_.empty() ? std::nullopt : catalog_.place();
    openCatalogNow(path);
    if (partition) reopenPartition(*partition);
    if (!dir.empty() && std::any_of(entries().begin(), entries().end(), [&](const auto& file) {
            return file.directory && file.path + "/" == dir;
        })) {
        catalogDirectory_ = dir;
        updateCatalogRows();
    }
}

void DiskCommander_ImGui::State::CatalogPane::reload()
{
    if (host()) { openHost(hostPath_); return; }
    if (!catalogParents_.empty() && catalog_.place()) { refresh(); return; }
    AfterOpen after;
    after.directory = catalogParents_.empty() ? catalogDirectory_ : std::string();
    after.view = catalogParents_.empty() ? catalogView_ : -1;
    openCatalog(catalogPath_, std::move(after));
}

void DiskCommander_ImGui::State::CatalogPane::up()
{
    if (catalogDirectory_.empty() && !catalogParents_.empty()) { closeNestedCatalog(); return; }
    std::string previous;
    if (catalogDirectory_.empty()) {
#ifndef __EMSCRIPTEN__
        const auto path = fsPath(host() ? hostPath_ : catalogPath_);
        previous = utf8(path.filename());
        openHost(utf8(path.parent_path().empty() ? fs::path(".") : path.parent_path()));
#else
        return;
#endif
    } else {
        previous = catalogDirectory_.substr(0, catalogDirectory_.size()-1);
        catalogDirectory_ = previous.substr(0, previous.rfind('/') + 1);
        if (catalog_.viewCount() > 1 && catalogDirectory_ == "ProDOS/") catalogDirectory_.clear();
        catalogSearch_[0] = 0;
        updateCatalogRows();
    }
    const auto& files = entries();
    const auto it = std::find_if(files.begin(), files.end(), [&](const auto& f) { return f.path == previous; });
    selectCatalogFile(it == files.end() ? -1 : int(it-files.begin()));
}

bool DiskCommander_ImGui::State::CatalogPane::readableSelection() const
{
    return catalogSelection_ >= 0 && !entries()[catalogSelection_].directory && entries()[catalogSelection_].readable;
}

// A `.cpm` image: known as CP/M by its name, even without a file on it.
static bool cpmImagePath(const std::string& path)
{
    auto ext = utf8(fsPath(path).extension());
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c += 32;
    return ext == ".cpm";
}

bool DiskCommander_ImGui::State::CatalogPane::writableImage() const
{
    return (catalogParents_.empty() || catalog_.place()) && !catalog_.readOnly() && !catalog_.missingSectors() &&
        DiskFileImport::supports(catalogPath_) &&
        catalog_.viewCount() == 1 && (catalog_.viewName(0) == "DOS" || catalog_.viewName(0) == "ProDOS");
}

bool DiskCommander_ImGui::State::CatalogPane::flatWritable() const
{
    if (host() || !catalogParents_.empty() || catalog_.readOnly() || catalog_.missingSectors() ||
        (!DiskFileImport::supports(catalogPath_) && !cpmImagePath(catalogPath_))) return false;
    if (const auto* cpm = catalog_.cpmDisk()) return FlatVolume::refusal(*cpm).empty();
    if (const auto* flat = catalog_.legacyDisk()) return FlatVolume::refusal(*flat).empty();
    return false;
}

std::unique_ptr<FlatVolume> DiskCommander_ImGui::State::CatalogPane::flatVolume() const
{
    if (!flatWritable()) return nullptr;
    if (const auto* cpm = catalog_.cpmDisk()) return std::make_unique<FlatVolume>(*cpm);
    return std::make_unique<FlatVolume>(*catalog_.legacyDisk());
}

std::vector<int> DiskCommander_ImGui::State::CatalogPane::selection() const
{
    if (!marks_.empty()) return {marks_.begin(), marks_.end()};
    if (catalogSelection_ >= 0 && entries()[catalogSelection_].readable) return {catalogSelection_};
    return {};
}

void DiskCommander_ImGui::State::CatalogPane::createDirectory(const std::string& name, const CommitCatalogImport& commitImport)
{
    catalogError_.clear();
    if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\:") != std::string::npos) {
        catalogError_ = "Enter a single folder name";
        return;
    }
    std::string created = name, notice;
    if (host()) {
        std::error_code ec;
        if (!fs::create_directory(fsPath(hostPath_) / fsPath(name), ec)) {
            catalogError_ = ec ? ec.message() : "Folder already exists";
            return;
        }
    } else {
        DiskFileImport pending;
        if (!commitImport || !writableImage() || catalog_.viewName(0) != "ProDOS") {
            catalogError_ = "Choose a writable ProDOS volume";
            return;
        }
        pending.place = catalog_.place();
        if (!pending.prepareDirectory(catalogPath_, catalogDirectory_, name, catalogError_) ||
            !commitImport(pending, false, catalogError_)) return;
        notice = catalogError_;
        created = pending.guestPath;
    }
    refresh();
    if (!catalogError_.empty()) return;
    catalogError_ = notice;
    for (int i : catalogRows_) if (entries()[i].path == created) {
        selectCatalogFile(i);
        revealSelection_ = true;
        break;
    }
}

// Below zero when `a` comes first, whatever the case; names that differ only
// by case keep a fixed order. Not ImStricmp: imgui.cpp returns the OPPOSITE
// sign of strcmp (`*str2 - *str1`; 1.92.9, commit b334d19b in imgui_pin.env),
// which listed the names from Z to A under the ascending arrow.
static int compareNames(const std::string& a, const std::string& b)
{
    const auto fold = [](char c) {
        return int(static_cast<unsigned char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c));
    };
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
        if (const int d = fold(a[i]) - fold(b[i])) return d;
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    return a.compare(b);
}

void DiskCommander_ImGui::State::CatalogPane::sortRows()
{
    const auto& files = entries();
    std::sort(catalogRows_.begin(), catalogRows_.end(), [&](int a, int b) {
        const auto& x = files[a];
        const auto& y = files[b];
        if (physicalOrder_) return x.ordinal < y.ordinal;
        if (x.directory != y.directory) return x.directory;
        if (descending_) std::swap(a, b);
        const auto& left = files[a];
        const auto& right = files[b];
        if (sortColumn_ == 1 && left.type != right.type) return left.type < right.type;
        if (sortColumn_ == 2 && left.aux != right.aux) return left.aux < right.aux;
        if (sortColumn_ == 3 && left.size != right.size) return left.size < right.size;
        return compareNames(left.path, right.path) < 0;
    });
}

static std::string typeLabel(const DiskCatalog& catalog, const DiskCatalog::File& file)
{
    if (file.directory) return "DIR";
    if (catalog.usesDosTypes(file)) {
        switch (file.type & 127) {
            case 0: return "T";
            case 1: return "I";
            case 2: return "A";
            case 4: return "B";
            case 8: return "S";
            case 16: return "R";
        }
    } else if (catalog.prodosTyped(file)) {
        switch (file.type) {
            case 4: return "TXT";
            case 6: return "BIN";
            case 0xfa: return "INT";
            case 0xfc: return "BAS";
            case 0xff: return "SYS";
        }
    }
    char hex[8];
    std::snprintf(hex, sizeof hex, "$%02X", unsigned(file.type));
    return hex;
}

void DiskCommander_ImGui::State::CatalogPane::selectRange(int index)
{
    if (rangeAnchor_ < 0) rangeAnchor_ = catalogSelection_ >= 0 ? catalogSelection_ : index;
    const auto first = std::find(catalogRows_.begin(), catalogRows_.end(), rangeAnchor_);
    const auto last = std::find(catalogRows_.begin(), catalogRows_.end(), index);
    if (first == catalogRows_.end() || last == catalogRows_.end()) return;
    marks_.clear();
    for (auto it = std::min(first,last); it <= std::max(first,last); ++it) {
        const auto& file = entries()[*it];
        if (file.readable) marks_.insert(*it);
    }
}

bool DiskCommander_ImGui::State::CatalogPane::renderCatalogFiles(bool keyboard)
{
    int iconBudget=2;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##filter", "Filter by path, *.SYSTEM, TYPE=BIN, AUX=$2000, SIZE>8192, LOCKED", catalogSearch_.data(), catalogSearch_.size(),
                                 ImGuiInputTextFlags_EscapeClearsAll)) {
        updateCatalogRows();
        if (std::find(catalogRows_.begin(), catalogRows_.end(), catalogSelection_) == catalogRows_.end())
            selectCatalogFile(-1);
    }
    const auto& files = entries();
    const int count = int(catalogRows_.size());
    // A navigation row, never part of the sortable, markable file list.
    constexpr int parent = -2; // -1 means no selection
    bool hasParent = !catalogDirectory_.empty() || !catalogParents_.empty();
#ifndef __EMSCRIPTEN__
    if (host()) {
        const auto path = fsPath(hostPath_);
        hasParent = path != path.root_path();
    } else if (!catalogPath_.empty()) hasParent = true;
#endif
    const auto toggle = [&](int i) {
        if (i >= 0 && files[i].readable && !marks_.erase(i)) marks_.insert(i);
    };
    int open = -1;
    bool extract = false, reveal = std::exchange(revealSelection_, false) && catalogSelection_ >= 0;
    const auto& io = ImGui::GetIO();
    if (keyboard && !io.WantTextInput) {
        if ((io.KeyCtrl || io.KeySuper) && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
            for (int i : catalogRows_) if (files[i].readable) marks_.insert(i);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_KeypadMultiply, false) ||
            ((io.KeyCtrl || io.KeySuper) && !io.KeyAlt && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_I, false)))
            for (int i : catalogRows_) toggle(i);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) { marks_.clear(); rangeAnchor_ = -1; }
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) { up(); return false; }
        if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_Enter, false)) open = catalogSelection_;
        const bool insert = ImGui::IsKeyPressed(ImGuiKey_Insert, false);
        if (insert || ImGui::IsKeyPressed(ImGuiKey_Space, false)) toggle(catalogSelection_);
        const int page = std::max(1, int(ImGui::GetContentRegionAvail().y /
            (ImGui::GetTextLineHeight() + 2*ImGui::GetStyle().CellPadding.y))-4);
        const int step = page * (int(ImGui::IsKeyPressed(ImGuiKey_PageDown)) -
                                 int(ImGui::IsKeyPressed(ImGuiKey_PageUp))) +
                         int(insert || ImGui::IsKeyPressed(ImGuiKey_DownArrow)) -
                         int(ImGui::IsKeyPressed(ImGuiKey_UpArrow));
        const bool home = ImGui::IsKeyPressed(ImGuiKey_Home);
        const bool end = ImGui::IsKeyPressed(ImGuiKey_End);
        if ((step || home || end) && (count || hasParent)) {
            const auto it = std::find(catalogRows_.begin(), catalogRows_.end(), catalogSelection_);
            const int pos = it != catalogRows_.end() ? int(it-catalogRows_.begin()) :
                            (catalogSelection_ == parent || step > 0 ? -1 : count);
            const int next = std::clamp(home ? 0 : end ? count-1 : pos+step,
                                        hasParent && (!count || !io.KeyShift) ? -1 : 0, count-1);
            if (io.KeyShift && next >= 0) selectRange(catalogRows_[next]);
            else rangeAnchor_ = -1;
            selectCatalogFile(next < 0 ? parent : catalogRows_[next]);
            reveal = next >= 0;
        }
    }
    const float em = ImGui::GetFontSize();
    const float width = ImGui::GetContentRegionAvail().x;
    const bool type = !host() && width > 17*em;
    const bool aux = type && width > 24*em;
    const auto flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                       ImGuiTableFlags_Sortable | ImGuiTableFlags_BordersInnerV;
    if (ImGui::BeginTable("##files", 2+type+aux, flags, {0, -ImGui::GetTextLineHeightWithSpacing()})) {
        ImGui::TableSetupScrollFreeze(0, hasParent ? 2 : 1);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_DefaultSort, 1, 0);
        if (type) ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 3.2f*em, 1);
        if (aux) ImGui::TableSetupColumn("Aux", ImGuiTableColumnFlags_WidthFixed, 4*em, 2);
        ImGui::TableSetupColumn("Bytes", ImGuiTableColumnFlags_WidthFixed, 5.3f*em, 3);
        ImGui::TableHeadersRow();
        if (auto* spec = ImGui::TableGetSortSpecs(); spec && spec->SpecsDirty && spec->SpecsCount) {
            sortColumn_ = int(spec->Specs[0].ColumnUserID);
            descending_ = spec->Specs[0].SortDirection == ImGuiSortDirection_Descending;
            sortRows();
            spec->SpecsDirty = false;
        }
        if (hasParent) {
            ImGui::TableNextColumn();
            if (ImGui::Selectable("  ..", catalogSelection_ == parent,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                selectCatalogFile(parent);
                if (ImGui::IsMouseDoubleClicked(0)) open = parent;
            }
            ImGui::SetItemTooltip("Go up (Backspace)");
            ImGui::TableSetColumnIndex(ImGui::TableGetColumnCount()-1);
            ImGui::TextDisabled("<DIR>");
        }
        ImGuiListClipper clip;
        clip.Begin(count);
        if (reveal) {
            const auto row=std::find(catalogRows_.begin(),catalogRows_.end(),catalogSelection_);
            if (row!=catalogRows_.end()) clip.IncludeItemByIndex(int(row-catalogRows_.begin()));
        }
        while (clip.Step()) for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r) {
            const int i = catalogRows_[r];
            const auto& f = files[i];
            ImGui::PushID(i);
            ImGui::TableNextColumn();
            auto pos = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##row", catalogSelection_ == i, ImGuiSelectableFlags_SpanAllColumns |
                                  ImGuiSelectableFlags_AllowDoubleClick, {0, ImGui::GetTextLineHeight()})) {
                if (io.KeyShift) selectRange(i);
                else rangeAnchor_ = -1;
                if (catalogSelection_ != i) selectCatalogFile(i);
                if (io.KeyCtrl || io.KeySuper) toggle(i);
                if (ImGui::IsMouseDoubleClicked(0)) open = i;
            }
            if (f.readable && ImGui::BeginDragDropSource()) {
                const DragEntry drag{this,i};
                ImGui::SetDragDropPayload("POM2_DC_ENTRY",&drag,sizeof drag);
                ImGui::TextUnformatted(f.path.c_str());
                if (marks_.count(i)) ImGui::Text("%zu marked",marks_.size());
                ImGui::EndDragDropSource();
            }
            if (reveal && i == catalogSelection_ && !ImGui::IsItemVisible()) ImGui::SetScrollHereY();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s%s", f.path.c_str(), f.readable ? "" : " (unreadable)");
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem("Mark", "Space", marks_.count(i), f.readable)) toggle(i);
                for (auto action : {"Properties", "Rename", "Delete"}) {
                    if (ImGui::MenuItem(action, nullptr, false, f.readable)) {
                        marks_.clear();
                        selectCatalogFile(i);
                        request_ = action;
                    }
                }
                if (!f.directory && !host() && ImGui::MenuItem("Extract to…", nullptr, false, f.readable)) {
                    selectCatalogFile(i);
                    extract = true;
                }
                if (!f.directory && catalogFileOpenable(i) && ImGui::MenuItem("Open contents")) open = i;
                ImGui::EndPopup();
            }
            const bool marked = marks_.count(i);
            const bool locked = !host() && (catalog_.usesDosTypes(f) ? f.access != 0 :
                catalog_.prodosTyped(f) && !(f.access & 2));
            const auto label = (marked ? "* " : f.directory ? "> " : !f.readable ? "! " : locked ? "L " : "  ") +
                               f.path.substr(catalogDirectory_.size()) + (f.boot ? "  [BOOT]" : "");
            const auto color = marked ? ImGui::GetColorU32(ImGuiCol_PlotHistogram) :
                               ImGui::GetColorU32(f.readable ? ImGuiCol_Text : ImGuiCol_TextDisabled);
            if (miniatures_ && !f.directory && f.readable && (f.size==8192 || f.size==16384 || f.size==8184)) {
                if (!icons_.count(i) && iconBudget>0) {
                    --iconBudget;
                    std::vector<uint8_t> bytes;
                    std::string why;
                    auto& icon=icons_[i];
                    if (readPreview(f,bytes,why)) {
                        const auto pic=previewCatalogFile(host()?"ProDOS":catalog_.viewName(f.view),
                            host()?6:f.type,f.aux?f.aux:0x2000,f.path,bytes,{},true);
                        if (pic.width>0 && pic.height>0 && pic.rgba.size()>=size_t(pic.width)*pic.height)
                            for (int y=0;y<12;++y) for (int x=0;x<18;++x)
                                icon.push_back(pic.rgba[(y*pic.height/12)*pic.width+x*pic.width/18]);
                    }
                }
                const auto it=icons_.find(i);
                if (it!=icons_.end() && !it->second.empty()) {
                    const float u=ImGui::GetTextLineHeight()/12;
                    for (int y=0;y<12;++y) for (int x=0;x<18;++x)
                        ImGui::GetWindowDrawList()->AddRectFilled({pos.x+x*u,pos.y+y*u},
                            {pos.x+(x+1)*u,pos.y+(y+1)*u},it->second[y*18+x]);
                    pos.x+=20*u;
                }
            }
            ImGui::GetWindowDrawList()->AddText(pos, color, label.c_str());
            if (type) { ImGui::TableNextColumn(); ImGui::TextUnformatted(typeLabel(catalog_, f).c_str()); }
            if (aux) { ImGui::TableNextColumn(); if (!f.directory) ImGui::Text("$%04X", unsigned(f.aux)); }
            ImGui::TableNextColumn();
            if (f.directory) ImGui::TextDisabled("<DIR>");
            else if (!f.readable) ImGui::TextDisabled("—");
            else ImGui::Text("%u", unsigned(f.size));
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    uint64_t bytes = 0;
    for (int i : marks_) bytes += files[i].size;
    if (marks_.empty()) ImGui::TextDisabled("%d entries", count);
    else ImGui::Text("%zu marked  ·  %llu bytes", marks_.size(), (unsigned long long)bytes);
    if (!freeSpace_.empty()) {
        const float x = (ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x) - ImGui::CalcTextSize(freeSpace_.c_str()).x;
        if (x > ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetStyle().ItemSpacing.x) {
            ImGui::SameLine(x);
            ImGui::TextDisabled("%s", freeSpace_.c_str());
        }
    }
    if (open == parent && hasParent) { up(); return false; }
    if (open >= 0) {
        if (files[open].directory) {
            if (host()) openHost(utf8(fsPath(hostPath_) / fsPath(files[open].path)));
            else {
                catalogDirectory_ = files[open].path + "/";
                catalogSearch_[0] = 0;
                selectCatalogFile(-1);
                updateCatalogRows();
            }
        } else if (catalogFileOpenable(open)) openNestedCatalog(open);
        else if (files[open].readable) { selectCatalogFile(open); catalogExpanded_ = true; }
        return false;
    }
    return extract;
}

void DiskCommander_ImGui::State::CatalogPane::renderPane(bool active, bool keyboard,
        const ListMountedDisks& listMounted, const CommitCatalogImport& commitImport)
{
    if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
    const auto title = host() ? "Host" : catalog_.viewCount() == 1 ? catalog_.viewName(0) : "Disk";
    if (ImGui::Button((std::string(title)+"  v").c_str())) ImGui::OpenPopup("Sources");
    ImGui::SetItemTooltip("Choose a drive, image or folder");
    if (active) ImGui::PopStyleColor();
    if (ImGui::BeginPopup("Sources")) {
#ifndef __EMSCRIPTEN__
        std::string path;
        if (ImGui::MenuItem("Open image or archive…") &&
            services_.pick(DiskCommanderHost::Dialog::Open, "Open disk or archive", hostPath_, {}, path) == DiskCommanderHost::Choice::Selected)
            openCatalog(path);
        if (ImGui::MenuItem("Host folder…") &&
            services_.pick(DiskCommanderHost::Dialog::Folder,"Choose host folder",hostPath_,{},path) == DiskCommanderHost::Choice::Selected) openHost(path);
#endif
        if (listMounted) for (const auto& disk : listMounted()) {
            const std::string label = disk.location + " · " + mediaDisplayName(disk.path);
            if (ImGui::MenuItem(label.c_str())) openCatalog(disk.path);
        }
        if (catalog_.viewCount() > 1) {
            ImGui::Separator();
            for (int i = -1; i < int(catalog_.viewCount()); ++i) {
                if (ImGui::MenuItem(i < 0 ? "All filesystems" : catalog_.viewName(i).c_str(), nullptr, catalogView_ == i)) {
                    catalogView_ = i;
                    catalogDirectory_.clear();
                    selectCatalogFile(-1);
                    updateCatalogRows();
                }
            }
        }
        if (!captureReview_.empty()) { ImGui::Separator(); ImGui::TextUnformatted(captureReview_.c_str()); }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Up")) up();
    ImGui::SameLine();
    const auto& io = ImGui::GetIO();
    if (ImGui::Button("Refresh") || (keyboard && (io.KeyCtrl || io.KeySuper) && !io.KeyAlt && !io.KeyShift &&
        ImGui::IsKeyPressed(ImGuiKey_R, false))) reload();
    if (!catalogParents_.empty() && !catalog_.place()) ImGui::SetItemTooltip("Return to the outer image and reload it");
    if (!host() && ImGui::GetContentRegionAvail().x > ImGui::GetFontSize()*8) ImGui::SameLine();
    if (!host()) renderCatalogImport(commitImport);
    const auto path = location();
    const auto label = host() ? path : (catalogParents_.empty() ? mediaDisplayName(catalogPath_) : catalogLocation_) +
                                       " /" + catalogDirectory_;
    if (ImGui::Selectable(label.c_str(),false) && catalogParents_.empty()) request_="Go to path";
    ImGui::SetItemTooltip("%s\n%s", path.c_str(), catalog_.volume().c_str());
    if (opening()) {
        ImGui::TextDisabled("Opening %s…", mediaDisplayName(catalogPath_).c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel")) cancelOpen();
    }
    if (!catalogError_.empty()) {
        ImGui::TextUnformatted(catalogError_.c_str());
        ImGui::SetItemTooltip("%s", catalogError_.c_str());
    }
    // A CP/M directory that reads in two sector orders lists and reads, and
    // refuses every write (CpmDiskFs.h): say so before the user tries one.
    if (const auto warning = host() ? std::string() : catalog_.warning(); !warning.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.72f, 0.25f, 1.0f));
        ImGui::TextWrapped("%s", warning.c_str());
        ImGui::PopStyleColor();
    }
    renderExtraction(renderCatalogFiles(keyboard));
}

void DiskCommander_ImGui::State::renderCatalog()
{
    if (!catalogOpen_) {
        // Closed: an image still being read is not wanted any more.
        for (auto& pane : panes_) pane.cancelOpen();
        return;
    }
    for (auto& pane : panes_) pane.pollOpen();
    const auto& save=services.commit;
    const auto& listMounted=services.listMounted;
    const auto& playTune=services.playTune;
    CommitCatalogImport commitImport;
    if (save) commitImport=[&](const DiskFileImport& pending,bool replace,std::string& error) {
        if (!save(pending,replace,error)) return false;
        if (undoing_ || pending.previous.empty()) return true;
        auto undo=pending.inverse();
        size_t used=undo.image.size()+undo.previous.size();
        for (const auto& past:diskHistory_) used+=past.image.size()+past.previous.size();
        while (!diskHistory_.empty() && (used>(64u<<20) || diskHistory_.size()>=8)) {
            used-=diskHistory_.front().image.size()+diskHistory_.front().previous.size();
            diskHistory_.erase(diskHistory_.begin());
        }
        diskHistory_.push_back(std::move(undo));
        return true;
    };
    if (services.readFavorite && services.saveFavorite) {
        for (int n=0;n<2;++n) {
            auto& pane=panes_[n];
            const auto saved=services.readFavorite(10+n);
            const auto sep=saved.find('|');
            const auto path=saved.substr(0,sep);
            std::error_code ec;
            if (!restoredPanels_ && !path.empty()) {
                if (n!=activePane_) {
                    if (sep==std::string::npos && fs::is_directory(fsPath(path),ec)) pane.openHost(path);
                    else if (sep!=std::string::npos && fs::is_regular_file(fsPath(path),ec)) pane.openCatalog(path);
                }
                if (!pane.host() && pane.catalogPath_==path && sep!=std::string::npos) {
                    const auto dir=saved.substr(sep+1);
                    // Still being read: the directory is placed once it is.
                    if (pane.opening()) { if (pane.afterOpen_.directory.empty()) pane.afterOpen_.directory=dir; }
                    else for (const auto& entry:pane.entries()) if (entry.directory && entry.path+"/"==dir) {
                        pane.catalogDirectory_=dir;
                        pane.updateCatalogRows();
                        break;
                    }
                }
            }
            if (!pane.catalogParents_.empty() || (!pane.host() && !pane.catalog_.viewCount())) continue;
            const auto value=pane.host()?pane.hostPath_:pane.catalogPath_+"|"+pane.catalogDirectory_;
            if (value!=saved && value.find_first_of("\r\n")==std::string::npos) services.saveFavorite(10+n,value);
        }
        restoredPanels_=true;
    }
    if (std::exchange(catalogFocusRequested_, false)) {
        ImGui::SetNextWindowFocus();
        ImGui::SetNextWindowCollapsed(false);
    }
    ImGui::SetNextWindowSize({1000, 680}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(commanderTitle, &catalogOpen_)) { ImGui::End(); return; }
    const auto& io = ImGui::GetIO();
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (focused) {
        ImGui::SetNextFrameWantCaptureKeyboard(true);
        ImGui::GetIO().WantCaptureKeyboard = true;
    }
    const bool keys = focused && !io.WantTextInput && !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (panes_[activePane_].catalogExpanded_) {
        panes_[activePane_].renderExpanded();
        ImGui::End();
        return;
    }
    const bool narrow = ImGui::GetContentRegionAvail().x < 37*ImGui::GetFontSize();
    const bool chord = keys && (io.KeyCtrl || io.KeySuper) && !io.KeyAlt && !io.KeyShift;
    const bool plain = keys && !io.KeyCtrl && !io.KeySuper && !io.KeyAlt && !io.KeyShift;
    if (ImGui::Button((activePane_ ^ swapped_) ? "Right  [Tab]" : "Left  [Tab]") ||
        (keys && ImGui::IsKeyPressed(ImGuiKey_Tab, false))) {
        activePane_ ^= 1;
        quickView_ = false;
    }
    auto& source = panes_[activePane_];
    auto& dest = panes_[1-activePane_];
    source.playTune_ = playTune;
    ImGui::SameLine();
    ImGui::Checkbox("Quick view", &quickView_);
    if (chord && ImGui::IsKeyPressed(ImGuiKey_Q, false)) quickView_ = !quickView_;
    if (!narrow) ImGui::SameLine();
    // Swap only the presentation. Preview readers hold pointers to their original pane.
    if (ImGui::Button("Swap") || (chord && ImGui::IsKeyPressed(ImGuiKey_U, false))) swapped_ = !swapped_;
    ImGui::SetItemTooltip("Swap left and right (Ctrl+U)");
    ImGui::SameLine();
    ImGui::BeginDisabled(!source.catalog_.viewCount() || !dest.catalog_.viewCount());
    if (ImGui::Button("Compare disks")) {
        if (panes_[swapped_].catalog_.compare(panes_[!swapped_].catalog_, differences_, source.catalogError_))
            ImGui::OpenPopup("Compare disks");
    }
    ImGui::EndDisabled();
    if (ImGui::BeginPopupModal("Compare disks", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%zu differences across both catalogs", differences_.size());
        if (ImGui::BeginChild("##changes", {ImGui::GetFontSize()*32, ImGui::GetFontSize()*16}, ImGuiChildFlags_Borders)) {
            for (const auto& change : differences_)
                ImGui::TextWrapped("%s  %s  ·  %s", change.kind == DiskCatalog::Change::Added ? "+" :
                    change.kind == DiskCatalog::Change::Removed ? "-" : "! ", change.path.c_str(), change.reason.c_str());
        }
        ImGui::EndChild();
        if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (ImGui::GetContentRegionAvail().x > ImGui::GetFontSize()*6) ImGui::SameLine();
    renderCommanderTools(source, dest, keys, commitImport);
    const bool wrap = ImGui::GetContentRegionAvail().x < ImGui::GetFontSize()*34;
    const float height = std::max(1.f, ImGui::GetContentRegionAvail().y-(wrap ? 2 : 1)*ImGui::GetFrameHeightWithSpacing());
    int activate = activePane_;
    bool dropped=false;
    const auto draw = [&](int side, bool preview) {
        panes_[side].miniatures_=thumbnails_;
        ImGui::PushID(side);
        if (preview && source.catalogPreviewResetScroll_) {
            ImGui::SetNextWindowScroll({0,0});
            source.catalogPreviewResetScroll_ = false;
        }
        const bool highlight = side == activePane_ && !preview;
        if (highlight) ImGui::PushStyleColor(ImGuiCol_Border, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
        if (ImGui::BeginChild(preview ? "##quick" : "##pane", {0,height}, ImGuiChildFlags_Borders)) {
            if (preview) source.renderCatalogPreview();
            else {
                if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
                    (ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1))) activate = side;
                panes_[side].renderPane(side == activePane_, keys && side == activePane_, listMounted, commitImport);
            }
        }
        ImGui::EndChild();
        if (!preview && !quickView_ && side!=activePane_ && ImGui::BeginDragDropTarget()) {
            if (const auto* payload=ImGui::AcceptDragDropPayload("POM2_DC_ENTRY")) {
                const auto& drag=*static_cast<const DragEntry*>(payload->Data);
                if (drag.pane==&source && drag.index>=0 && size_t(drag.index)<source.entries().size()) {
                    if (!source.marks_.count(drag.index)) source.marks_.clear();
                    source.selectCatalogFile(drag.index);
                    dropped=true;
                    activate=activePane_;
                }
            }
            ImGui::EndDragDropTarget();
        }
        if (highlight) ImGui::PopStyleColor();
        ImGui::PopID();
    };
    if (narrow) draw(activePane_, quickView_);
    else if (ImGui::BeginTable("##commander", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV |
                               ImGuiTableFlags_SizingStretchSame, {0, height})) {
        // Change selection before drawing its preview, even on the right.
        // Discarding an old preview also deletes its GL texture.
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(activePane_ ^ swapped_);
        draw(activePane_, false);
        ImGui::TableSetColumnIndex(1-(activePane_ ^ swapped_));
        draw(1-activePane_, quickView_);
        ImGui::EndTable();
    }
    ImGui::BeginDisabled(!source.readableSelection());
    if (ImGui::Button("F3 View") || (plain && source.readableSelection() && ImGui::IsKeyPressed(ImGuiKey_F3, false)))
        source.catalogExpanded_ = true;
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool selected = source.catalogSelection_ >= 0 && source.entries()[source.catalogSelection_].readable;
    ImGui::BeginDisabled(!source.readableSelection());
    if (ImGui::Button("F4 Edit") || (plain && source.readableSelection() && ImGui::IsKeyPressed(ImGuiKey_F4,false)))
        source.request_ = "Edit";
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool canCopy = (!source.marks_.empty() || selected) && !quickView_ &&
        (dest.host() || ((dest.writableImage() || dest.flatWritable()) && commitImport));
    ImGui::BeginDisabled(!canCopy);
    const bool copy = ImGui::Button((activePane_ ^ swapped_) ? "F5 Copy <" : "F5 Copy >");
    ImGui::EndDisabled();
    if (!wrap) ImGui::SameLine();
    const bool canMove = canCopy && (source.writableImage() || source.flatWritable() || source.host());
    ImGui::BeginDisabled(!canMove);
    const bool move = ImGui::Button("F6 Move") || (plain && ImGui::IsKeyPressed(ImGuiKey_F6, false));
    ImGui::EndDisabled();
    if (canMove && move && io.KeyShift) source.request_ = "Rename";
    else if ((canMove && move) || (canCopy && (dropped || copy || (plain && ImGui::IsKeyPressed(ImGuiKey_F5, false))))) {
        transfer_ = source.prepareCopy(dest, canMove && move);
        ImGui::OpenPopup("Copy files");
    }
    if (keys && selected && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F6, false)) source.request_ = "Rename";
    const bool canCreate = !quickView_ && (source.host() ||
        (commitImport && source.writableImage() && source.catalog_.viewName(0) == "ProDOS"));
    ImGui::SameLine();
    ImGui::BeginDisabled(!canCreate);
    const bool folder = ImGui::Button("F7 MkDir");
    ImGui::EndDisabled();
    if (!canCreate && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Choose a host folder or a writable ProDOS image");
    if (canCreate && (folder || (plain && ImGui::IsKeyPressed(ImGuiKey_F7, false)))) {
        newFolder_[0] = 0;
        ImGui::OpenPopup("New folder");
    }
    ImGui::SameLine();
    const bool canDelete = (source.host() || source.writableImage() || (source.flatWritable() && commitImport)) &&
        (selected || !source.marks_.empty());
    ImGui::BeginDisabled(!canDelete);
    if (ImGui::Button("F8 Delete") || (canDelete && plain && ImGui::IsKeyPressed(ImGuiKey_F8,false)))
        source.request_ = "Delete";
    ImGui::EndDisabled();
    const float dialogWidth = std::min(ImGui::GetFontSize()*36, io.DisplaySize.x*0.8f);
    if (ImGui::BeginPopupModal("New folder", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(dialogWidth);
        ImGui::TextUnformatted(source.location().c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(dialogWidth);
        const bool enter = ImGui::InputTextWithHint("##folder", source.host() ? "Folder name" : "ProDOS name (1–15 characters)",
            newFolder_.data(), newFolder_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::BeginDisabled(!newFolder_[0]);
        const bool create = ImGui::Button("Create");
        ImGui::EndDisabled();
        if ((create || enter) && newFolder_[0]) {
            source.createDirectory(newFolder_.data(), commitImport);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    renderTransfer(source, dest, commitImport);
    renderCommanderDialog(source, dest, commitImport);
    if (!catalogOpen_) transfer_ = {};
    activePane_ = activate;
    ImGui::End();
}
} // namespace pom2

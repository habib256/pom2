// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "CommanderState.h"
#include "CommanderFilter.h"

#include "AtomicFileReplace.h"
#include "GuestNameText.h"
#include "diskcommander/CommanderMediaGuard.h"
#include <cstdio>
#include "HostFileImport.h"
#include "HostFileTag.h"
#include "MediaSource.h"
#include "Utf8Path.h"
#include "diskcommander/CatalogTune.h"
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace pom2 {

// The host name an extracted file is offered under: its type and load address
// ride in it (HostFileTag.h), as `pom2_dos33 get` and the host folder write it,
// so the file comes back as it left.
std::string DiskCommander_ImGui::State::CatalogPane::suggestedName(const DiskCatalog& catalog, const DiskCatalog::File& file,
                                                             const std::vector<uint8_t>* data)
{
    const auto slash = file.path.rfind('/');
    std::string leaf = slash == std::string::npos ? file.path : file.path.substr(slash + 1);
    if (catalog.usesDosTypes(file)) {
        const uint8_t type = file.type & 0x7F;
        // An A file's load address is in its line links only; $0801 without them.
        leaf = hostNameForGuestFile(leaf, prodosTypeFromDos33(type), type != 2 ? file.aux : data ? applesoftLoadAddress(*data) : kApplesoftLoadAddress);
    } else if (catalog.prodosTyped(file) && !file.disk) leaf = hostNameForGuestFile(leaf, file.type, file.aux);
    else if (file.disk) leaf += ".po";
    for (char& c : leaf) if (c == '\\' || c == ':') c = '_';
    // Control characters, `<>"|?*` and Windows device names (GuestNameText.h).
    return hostSafeLeafName(leaf);
}

DiskCommander_ImGui::State::CatalogPane::~CatalogPane()
{
    releaseTexture();
}

void DiskCommander_ImGui::State::CatalogPane::releaseTexture()
{
    if (catalogPreviewTexture_) services_.release(std::exchange(catalogPreviewTexture_,0));
}

void DiskCommander_ImGui::State::CatalogPane::uploadTexture(const uint32_t* pixels, bool smooth)
{
    if (services_.upload && services_.release) {
        catalogPreviewTexture_=services_.upload(catalogPreviewTexture_,pixels,
            catalogPreview_.width,catalogPreview_.height,smooth);
    }
}

void DiskCommander_ImGui::State::CatalogPane::resetForOpen(const std::string& path)
{
    opening_.cancel();
    afterOpen_ = {};
    catalogExpanded_ = false;
    catalogDirectory_.clear();
    selectCatalogFile(-1);
    catalogParents_.clear();
    catalogLocation_.clear();
    catalog_ = DiskCatalog{};
    catalogPath_ = path;
    catalogView_ = -1;
    captureReview_ = services_.captureReview ? services_.captureReview(path) : std::string{};
    hostPath_.clear();
    hostFiles_.clear();
    catalogExtraction_ = -1;
    catalogImport_ = {};
    selectCatalogFile(-1);
    catalogError_.clear();
    openedVersion_ = {};
    catalogSearch_[0] = '\0';
    updateCatalogRows();
}

void DiskCommander_ImGui::State::CatalogPane::openCatalog(const std::string& path, AfterOpen after)
{
    resetForOpen(path);
    afterOpen_ = std::move(after);
    opening_.start(path);
    pollOpen();   // the browser build has no thread: already done
}

void DiskCommander_ImGui::State::CatalogPane::openCatalog(const std::string& path)
{
    openCatalog(path, AfterOpen{});
}

void DiskCommander_ImGui::State::CatalogPane::openCatalogNow(const std::string& path)
{
    resetForOpen(path);
    finishOpen(CatalogOpenJob::openNow(path));
}

void DiskCommander_ImGui::State::CatalogPane::pollOpen()
{
    CatalogOpenJob::Result result;
    if (opening_.take(result)) finishOpen(std::move(result));
}

void DiskCommander_ImGui::State::CatalogPane::cancelOpen()
{
    if (!opening_.busy()) return;
    opening_.cancel();
    afterOpen_ = {};
    catalogError_ = "Opening cancelled. Refresh to open " + mediaDisplayName(catalogPath_) + " again.";
}

// The UI thread: the catalog read off it becomes the pane's.
void DiskCommander_ImGui::State::CatalogPane::finishOpen(CatalogOpenJob::Result result)
{
    openedVersion_ = result.stamp;
    catalog_ = std::move(result.catalog);
    catalogError_ = std::move(result.error);
    const auto after = std::exchange(afterOpen_, {});
    if (result.opened) {
        if (after.view >= -1 && after.view < int(catalog_.viewCount())) catalogView_ = after.view;
        const auto& files = entries();
        if (!after.directory.empty() && (after.anyDirectory ||
                std::any_of(files.begin(), files.end(), [&](const DiskCatalog::File& f) {
                    return f.directory && f.path + "/" == after.directory;
                }))) catalogDirectory_ = after.directory;
    }
    updateCatalogRows();
    if (result.opened && !after.jump.empty()) {
        jump(after.jump);
        if (after.run && readableSelection()) request_ = "Load or run";
    }
}

void DiskCommander_ImGui::State::CatalogPane::selectCatalogFile(int index)
{
    releaseTexture();
    catalogPreview_ = {};
    if (!catalogExpanded_) catalogImageZoom_ = 0;
    catalogResetImageScroll_ = true;
    catalogPictureHasAlpha_ = false;
    catalogFormulas_ = false;
    catalogInterpretation_=0; catalogRecordSize_=256; catalogSpriteWidth_=40;
    catalogFrame_ = -1; catalogPlayback_ = {};
    catalogPreviewResetScroll_ = true;
    catalogSelection_ = index;
    catalogHex_ = false;
    catalogHexPage_ = 0;
    catalogHexBytes_.clear();
    catalogTune_.clear();
    catalogStill_.clear();
    catalogContentOpenable_ = false;
}

static std::string worksheetColumn(unsigned index)
{
    std::string name;
    for (++index; index; index = (index - 1) / 26)
        name.insert(name.begin(), static_cast<char>('A' + (index - 1) % 26));
    return name;
}

static void renderWorksheet(ImFont* mono, const DiskFilePreview& preview, bool& showFormulas, const std::function<void()>& saveAs)
{
    const bool database = !preview.fieldNames.empty();
    if (!database) ImGui::Checkbox("Show formulas", &showFormulas);
    saveAs();
    const auto flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                       ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##worksheet", static_cast<int>(preview.worksheetColumns + 1), flags))
        return;
    ImGui::TableSetupScrollFreeze(1, 1);
    const float unit = ImGui::GetFontSize();
    ImGui::TableSetupColumn(database ? "Record" : "Row", ImGuiTableColumnFlags_WidthFixed, 4 * unit);
    for (unsigned col = 0; col < preview.worksheetColumns; ++col) {
        auto name = database ? preview.fieldNames[col] : worksheetColumn(col);
        name += "###column" + std::to_string(col);
        ImGui::TableSetupColumn(name.c_str(), ImGuiTableColumnFlags_WidthFixed, 8 * unit);
    }
    ImGui::TableHeadersRow();
    if (mono) ImGui::PushFont(mono,0.f);

    const unsigned firstRow = preview.cells.empty() ? 1u : std::min(1u, preview.cells.begin()->first.first);
    ImGuiListClipper clip;
    clip.Begin(static_cast<int>(preview.tableRows + 1 - firstRow));
    while (clip.Step()) {
        for (int line = clip.DisplayStart; line < clip.DisplayEnd; ++line) {
            unsigned row = firstRow + line;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("%u", row);
            auto it = preview.cells.lower_bound({row, 0});
            for (; it != preview.cells.end() && it->first.first == row; ++it) {
                unsigned col = it->first.second;
                if (!ImGui::TableSetColumnIndex(static_cast<int>(col + 1)))
                    continue;
                const auto& cell = it->second;
                const auto& shown = showFormulas && !cell.formula.empty() ? cell.formula : cell.value;
                // Keep one line per row so the clipper can seek in sparse worksheets.
                const auto* end = shown.data() + std::min(shown.size(), shown.find_first_of("\r\n"));
                if (cell.alignRight && !showFormulas) {
                    const float offset = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(shown.data(), end).x;
                    if (offset > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset);
                }
                ImGui::TextUnformatted(shown.data(), end);
                if (ImGui::IsItemHovered()) {
                    ImGui::BeginTooltip();
                    if (database) ImGui::TextDisabled("%s (record %u)", preview.fieldNames[col].c_str(), row);
                    else ImGui::TextDisabled("%s%u", worksheetColumn(col).c_str(), row);
                    ImGui::TextUnformatted(cell.value.c_str());
                    if (!cell.formula.empty())
                        ImGui::Text("= %s", cell.formula.c_str());
                    ImGui::EndTooltip();
                }
            }
        }
    }
    if (mono) ImGui::PopFont();
    ImGui::EndTable();
}

int DiskCommander_ImGui::State::CatalogPane::adjacentCatalogFile(int direction) const
{
    const auto it = std::find(catalogRows_.begin(), catalogRows_.end(), catalogSelection_);
    if (it == catalogRows_.end() || *it != catalogSelection_) return -1;
    const auto& files = entries();
    for (int i = int(it - catalogRows_.begin()) + direction;
         i >= 0 && i < int(catalogRows_.size()); i += direction) {
        const int index = catalogRows_[i];
        if (!files[index].directory && files[index].readable) return index;
    }
    return -1;
}

static bool pictureHasAlpha(const uint32_t* pixels, size_t count)
{
    return std::any_of(pixels, pixels + count, [](uint32_t p) { return (p >> 24) != 255; });
}

void DiskCommander_ImGui::State::CatalogPane::renderCatalogPreview()
{
    if (catalogSelection_ < 0) {
        ImGui::TextDisabled("Select a file to preview it.");
        return;
    }
    const auto& file = entries()[static_cast<std::size_t>(catalogSelection_)];
    if (file.directory) { ImGui::TextDisabled("Directory"); return; }
    if (!file.readable) {
        ImGui::TextDisabled("Listed only: a title line, a second entry of one name, or a file that cannot be read.");
        return;
    }
    const bool showInterpretation = !catalogExpanded_ || catalogInterpretation_ != 0 || catalogHex_;
    if (catalogFileOpenable(catalogSelection_)) {
        if (ImGui::Button("Open contents")) {
            openNestedCatalog(catalogSelection_);
            return;
        }
        ImGui::SetItemTooltip("Browse the disk or archive this file holds, without extracting it.");
        ImGui::SameLine();
    }
    if (!catalogExpanded_) {
        if (ImGui::Button("Expand preview")) catalogExpanded_ = true;
        ImGui::SameLine();
    }
    if (showInterpretation && file.readable && ImGui::Checkbox("Hex", &catalogHex_) && catalogHex_) {
        catalogHexPage_ = 0;
        if (!readPreview(file, catalogHexBytes_, catalogError_)) catalogHex_ = false;
    }
    if (catalogHex_) {
        constexpr size_t pageSize = 256;
        const size_t last = catalogHexBytes_.empty() ? 0 : (catalogHexBytes_.size()-1)/pageSize;
        ImGui::BeginDisabled(catalogHexPage_ == 0);
        if (ImGui::Button("Previous")) --catalogHexPage_;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(catalogHexPage_ >= last);
        if (ImGui::Button("Next")) ++catalogHexPage_;
        ImGui::EndDisabled();
        const size_t end = std::min(catalogHexBytes_.size(), (catalogHexPage_+1)*pageSize);
        for (size_t pos = catalogHexPage_*pageSize; pos < end; pos += 16) {
            char line[80];
            int len = std::snprintf(line, sizeof(line), "%08X  ", unsigned(pos));
            for (size_t j = pos; j < pos + 16; ++j) {
                if (j < end) len += std::snprintf(line+len, sizeof(line)-len, "%02X ", unsigned(catalogHexBytes_[j]));
                else { line[len++] = ' '; line[len++] = ' '; line[len++] = ' '; }
            }
            line[len++] = ' ';
            for (size_t j = pos; j < std::min(end, pos+16); ++j) {
                const auto ch = catalogHexBytes_[j] & 127;
                line[len++] = ch >= 32 && ch < 127 ? char(ch) : '.';
            }
            ImGui::TextUnformatted(line, line+len);
        }
        if (catalogHexBytes_.empty()) ImGui::TextDisabled("Empty file.");
        return;
    }
    const char* interpretations[]={"Automatic","Apple text","UTF-8","CP437","Windows-1252","Fixed-length records","a2dgrx pixmap","a2dgrx opacity mask","Apple text, French letters"};
    bool changed = false;
    if (showInterpretation) {
        ImGui::SetNextItemWidth(180.f);
        changed = ImGui::Combo("View as", &catalogInterpretation_, interpretations, IM_ARRAYSIZE(interpretations));
    }
    const auto interpretation=static_cast<PreviewInterpretation>(catalogInterpretation_);
    if(interpretation==PreviewInterpretation::Records) {
        changed|=ImGui::InputInt("Record length",&catalogRecordSize_);
        catalogRecordSize_=std::clamp(catalogRecordSize_,1,4096);
    } else if(interpretation==PreviewInterpretation::Sprite || interpretation==PreviewInterpretation::Mask) {
        changed|=ImGui::InputInt("Width in pixels",&catalogSpriteWidth_);
        catalogSpriteWidth_=std::clamp(catalogSpriteWidth_,1,80);
    }
    if(changed) {
        releaseTexture();
        catalogPreview_={};catalogFrame_=-1;catalogPlayback_={};
        catalogTune_.clear(); catalogStill_.clear(); catalogContentOpenable_ = false;
    }
    const auto tuneName = [&] {
        const auto leaf = file.path.substr(file.path.find_last_of('/') + 1);
        if (host()) return leaf;
        const bool dosTyped = catalog_.usesDosTypes(file);
        return catalogTuneName(leaf, dosTyped ? prodosTypeFromDos33(file.type) :
                               catalog_.prodosTyped(file) ? file.type : uint8_t(0), file.aux);
    };
    if (catalogPreview_.format.empty() && catalogPreview_.message.empty()) {
        std::vector<uint8_t> bytes;
        if (readPreview(file, bytes, catalogPreview_.message, interpretation == PreviewInterpretation::Records)) {
            const std::string fs = host() ? "Host" : catalog_.filesystem(file);
            catalogContentOpenable_ = DiskCatalog::looksLikeContainer(bytes);
            if(interpretation!=PreviewInterpretation::Automatic) {
                catalogPreview_=previewBytesAs(bytes,interpretation,interpretation==PreviewInterpretation::Records ? catalogRecordSize_ : catalogSpriteWidth_);
            } else if (fs == "CPM" && cpmfs::extensionMeansText(file.path)) {
                bytes = cpmfs::CpmDisk::textFromCpm(bytes);
                catalogPreview_ = previewBytesAs(bytes,PreviewInterpretation::Cp437,0);
            } else if (fs.rfind("RDOS", 0) == 0 && (file.type == 'T' || file.type == 'A' || file.type == 'B')) {
                const uint8_t type = file.type == 'T' ? 0 : file.type == 'A' ? 2 : 4;
                catalogPreview_ = previewCatalogFile("DOS", type, file.aux, file.path, bytes, {}, true);
            } else if (std::string tune, name = tuneName(); describeCatalogTune(bytes, tune, name)) {
                catalogPreview_.format = "Music";
                catalogPreview_.text = std::move(tune);
                catalogTune_ = std::move(bytes);
            } else catalogPreview_ = previewCatalogFile(host() ? "Host" : catalog_.usesDosTypes(file) ? "DOS" :
                                                         catalog_.prodosTyped(file) ? "ProDOS" : fs,
                                                         file.type, file.aux, file.path, bytes,
                // Kept by a film until it is read: selectCatalogFile drops
                // the preview before the catalog can change.
                [this](const std::string& sibling, std::vector<uint8_t>& data) {
                    std::string error; return catalog_.read(sibling,data,error);
                }, true);
        }
        catalogWrapText_ = catalogPreview_.format != "40-column text screen" &&
                           catalogPreview_.format != "80-column text screen" &&
                           catalogPreview_.format != "AppleWorks Word Processor";
    }
    // A film is read a few milliseconds a frame, so the window keeps answering.
    if (catalogPreview_.work && continuePreview(catalogPreview_, std::chrono::milliseconds(8)))
        ImGui::TextDisabled("Reading the film: %zu pictures so far", catalogPreview_.frameDelayMs.size());
    const int textureLimit = services_.maxTextureSide ? services_.maxTextureSide() : 8192;
    if (!catalogPreview_.work && (catalogPreview_.width > textureLimit ||
                                  catalogPreview_.height > textureLimit)) {
        catalogPreview_.message = "The picture is " + std::to_string(catalogPreview_.width) + " x " +
            std::to_string(catalogPreview_.height) + ", larger than this GPU's textures (" +
            std::to_string(textureLimit) + ").";
        catalogPreview_.rgba = {};
        catalogPreview_.animation = {};
        catalogPreview_.frameDelayMs.clear();
        catalogPreview_.width = catalogPreview_.height = 0;
    }
    if (!catalogPreview_.work) {
        if (!catalogPreview_.rgba.empty()) {
            catalogPictureHasAlpha_ = pictureHasAlpha(catalogPreview_.rgba.data(), catalogPreview_.rgba.size());
            uploadTexture(catalogPreview_.rgba.data(), catalogPreview_.format == "JPEG");
            // Kept for Save as; the preview itself no longer needs it.
            catalogStill_ = std::move(catalogPreview_.rgba);
            catalogPreview_.rgba = {};
        }
    }
    if (!catalogExpanded_) ImGui::TextWrapped("%s", file.path.c_str());
    if (!file.note.empty()) ImGui::TextWrapped("%s", file.note.c_str());
    if (!catalogPreview_.format.empty() && (!catalogExpanded_ || !catalogPreviewTexture_))
        ImGui::TextDisabled("%s", catalogPreview_.format.c_str());
    if (!catalogPreview_.message.empty()) ImGui::TextWrapped("%s", catalogPreview_.message.c_str());
    if (!catalogTune_.empty()) {
        ImGui::BeginDisabled(!playTune_);
        if (ImGui::Button("Play in AY Keyboard")) {
            const auto& path = file.path;
            std::string error;
            catalogError_ = playTune_(catalogTune_, tuneName(), error)
                ? "Playing " + path + " in the AY Keyboard" : "AY Keyboard: " + error;
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Tools > AY Keyboard plays it on three AY chips, at the Mockingboard's clock by default.");
    }
    if (catalogPreview_.worksheetColumns) {
        renderWorksheet(services_.monoFont ? services_.monoFont() : nullptr, catalogPreview_, catalogFormulas_, [this] { renderCatalogSaveAs(); });
    } else if (!catalogPreview_.text.empty()) {
        const char* sizes[] = {"85%", "100%", "125%", "150%", "200%"};
        constexpr float scales[] = {.85f, 1.f, 1.25f, 1.5f, 2.f};
        ImGui::SetNextItemWidth(6 * ImGui::GetFontSize());
        ImGui::Combo("Text size", &catalogTextSize_, sizes, IM_ARRAYSIZE(sizes));
        ImGui::SameLine();
        ImGui::Checkbox("Wrap", &catalogWrapText_);
        if (ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize("Copy text").x + 2 * ImGui::GetFontSize())
            ImGui::SameLine();
        if (ImGui::Button("Copy text"))
            ImGui::SetClipboardText(catalogPreview_.text.c_str());
        if (catalogTune_.empty()) renderCatalogSaveAs();
        if (ImGui::BeginChild("##document", {}, ImGuiChildFlags_None,
                              catalogWrapText_ ? 0 : ImGuiWindowFlags_HorizontalScrollbar)) {
            ImGui::PushFont(services_.monoFont ? services_.monoFont() : nullptr, ImGui::GetStyle().FontSizeBase * scales[catalogTextSize_]);
            if (catalogWrapText_) ImGui::PushTextWrapPos(0.f);
            ImGui::TextUnformatted(catalogPreview_.text.c_str());
            if (catalogWrapText_) ImGui::PopTextWrapPos();
            ImGui::PopFont();
        }
        ImGui::EndChild();
    }
    if (!catalogPreview_.work && !catalogPreview_.frameDelayMs.empty()) {
        const int frames=int(catalogPreview_.frameDelayMs.size());
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        auto& player = catalogPlayback_;
        const auto& delays = catalogPreview_.frameDelayMs;
        player.update(delays, catalogPreview_.animationPlays, now);
        const bool finished = catalogPreview_.animationPlays > 0 &&
                              player.completed >= catalogPreview_.animationPlays;
        if (!finished && delays[player.frame] < 0) {
            if (ImGui::Button("Next picture"))
                player.nextPicture(delays, catalogPreview_.animationPlays, now);
        } else if (ImGui::Button(player.playing ? "Pause" : "Play")) {
            if (finished) player.seek(0, now);
            player.playing = !player.playing;
        }
        ImGui::SameLine();
        int displayed = player.frame + 1;
        // Ctrl+click types a number: without the clamp a frame past the last
        // one read beyond the delays and the pixels.
        if (ImGui::SliderInt("Frame", &displayed, 1, frames, "%d", ImGuiSliderFlags_AlwaysClamp)) {
            player.seek(std::clamp(displayed, 1, frames) - 1, now);
            player.playing = false;
        }
        const int frame = player.frame;
        if(frame!=catalogFrame_) {
            std::vector<uint32_t> scratch;
            if (auto* pixels = previewFramePixels(catalogPreview_, frame, scratch)) {
                catalogPictureHasAlpha_ = catalogPreview_.format == "GIF" &&
                    pictureHasAlpha(pixels, size_t(catalogPreview_.width) * catalogPreview_.height);
                uploadTexture(pixels, false);
            }
            catalogFrame_=frame;
        }
    }
    if (catalogPreviewTexture_) {
        const float aspect = catalogPreview_.aspect > 0.f ? catalogPreview_.aspect
            : float(catalogPreview_.width) / catalogPreview_.height;
        const char* zoom[] = {"Fit", "Pixel fit", "1x", "2x", "4x", "8x"};
        ImGui::SetNextItemWidth(7 * ImGui::GetFontSize());
        const bool resized = ImGui::Combo("Zoom", &catalogImageZoom_, zoom, IM_ARRAYSIZE(zoom));
        ImGui::SameLine();
        ImGui::TextDisabled("%d x %d", catalogPreview_.width, catalogPreview_.height);
        renderCatalogSaveAs();
        if (catalogExpanded_) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", catalogPreview_.format.c_str());
        }
        if (std::exchange(catalogResetImageScroll_, false) || resized || catalogImageZoom_ < 2)
            ImGui::SetNextWindowScroll({0, 0});
        if (ImGui::BeginChild("##picture", {}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
            const auto space = ImGui::GetContentRegionAvail();
            const auto framebuffer = ImGui::GetIO().DisplayFramebufferScale;
            const ImVec2 dpi{std::max(1.f, framebuffer.x), std::max(1.f, framebuffer.y)};
            const float nativeWidth = catalogPreview_.width / dpi.x;
            const float fitWidth = std::min(space.x, space.y * aspect);
            float width = fitWidth;
            if (catalogImageZoom_ == 1 && fitWidth >= nativeWidth)
                width = nativeWidth * std::floor(fitWidth / nativeWidth);
            else if (catalogImageZoom_ >= 2)
                width = nativeWidth * (1 << (catalogImageZoom_ - 2));
            if (width > 0) {
                const float height = width / aspect;
                const auto origin = ImGui::GetCursorPos();
                ImGui::SetCursorPos({origin.x + std::max(0.f, (space.x - width) * .5f),
                                     origin.y + std::max(0.f, (space.y - height) * .5f)});
                // Align texel boundaries to backing pixels, including Retina displays.
                auto top = ImGui::GetCursorScreenPos();
                top.x = std::round(top.x * dpi.x) / dpi.x;
                top.y = std::round(top.y * dpi.y) / dpi.y;
                ImGui::SetCursorScreenPos(top);
                ImGui::InvisibleButton("##pan-picture", {width, height});
                auto* draw = ImGui::GetWindowDrawList();
                if (catalogPictureHasAlpha_) {
                    // Only tile the visible part, even at 8x on a large PNG.
                    const auto a = ImMax(top, draw->GetClipRectMin());
                    const auto b = ImMin(ImVec2(top.x + width, top.y + height), draw->GetClipRectMax());
                    if (a.x < b.x && a.y < b.y) {
                        constexpr float tile = 8.f;
                        ImGui::RenderColorRectWithAlphaCheckerboard(draw, a, b, 0, tile,
                            {-std::fmod(a.x - top.x, 2 * tile), -std::fmod(a.y - top.y, 2 * tile)});
                    }
                }
                draw->AddImage(static_cast<ImTextureID>(catalogPreviewTexture_), top,
                               {top.x + width, top.y + height});
                if (ImGui::GetScrollMaxX() > 0 || ImGui::GetScrollMaxY() > 0) {
                    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
                        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                        const auto drag = ImGui::GetIO().MouseDelta;
                        ImGui::SetScrollX(ImGui::GetScrollX() - drag.x);
                        ImGui::SetScrollY(ImGui::GetScrollY() - drag.y);
                    }
                }
            }
        }
        ImGui::EndChild();
    }
}

void DiskCommander_ImGui::State::CatalogPane::extractCatalogFile(int index, const std::string& destination, bool replace)
{
    const auto& file = entries()[static_cast<std::size_t>(index)];
    std::vector<uint8_t> bytes;
    catalogError_.clear();
    if (!catalog_.read(file.path, bytes, catalogError_)) return;

    std::error_code ec;
    // Replacing is for a host file: never the image being browsed nor one a
    // drive, an ADTPro server or another POM2 holds (CommanderMediaGuard.h;
    // pom2_disk extract refuses its source too).
    if (replace && (commanderMediaInUse(destination) ||
                    std::filesystem::equivalent(fsPath(destination), fsPath(catalogPath_), ec))) {
        catalogError_ = "Extraction failed: choose a file other than a disk image in use";
        return;
    }
    ec.clear();
    // A save dialog's "Replace?" answered yes was then refused ("File
    // exists"): only the typed path keeps the no-overwrite rule.
    if (!writeFileAtomic(fsPath(destination), bytes.data(), bytes.size(), ec, replace))
        catalogError_ = "Extraction failed: " + ec.message();
    else
        catalogError_ = "Extracted " + file.path;
}

void DiskCommander_ImGui::State::CatalogPane::updateCatalogRows()
{
    const auto& files = entries();
    icons_.clear();
    marks_.clear();
    rangeAnchor_ = -1;
    freeSpace_ = catalogView_ >= 0 || catalog_.viewCount() == 1
        ? catalog_.freeSpace(std::max(0, catalogView_)) : std::string{};
    catalogRows_.clear();
    catalogRows_.reserve(files.size());
    const bool pattern=commander::isPattern(catalogSearch_.data());
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& file = files[i];
        if (catalogView_ >= 0 && file.view != static_cast<size_t>(catalogView_)) continue;
        if (!catalogDirectory_.empty() && file.path.rfind(catalogDirectory_, 0) != 0) continue;
        if (catalogSearch_[0]) {
            if (pattern) {
                if (!commander::criterion(catalog_,file,catalogSearch_.data(),host())) continue;
            } else if (!ImStristr(file.path.c_str() + catalogDirectory_.size(), nullptr, catalogSearch_.data(), nullptr)) continue;
        } else if (!host() && catalog_.hierarchical(file)) {
            size_t start = catalogDirectory_.size();
            if (!start && catalog_.viewCount() > 1) start = file.path.find('/') + 1;
            if (file.path.find('/', start) != std::string::npos) continue;
        }
        catalogRows_.push_back(static_cast<int>(i));
    }
    sortRows();
}

void DiskCommander_ImGui::State::CatalogPane::prepareCatalogImport(const std::string& hostFile,
                                              const CommitCatalogImport& commitImport)
{
    catalogError_.clear();
    catalogImport_ = {};
    catalogImport_.place = catalog_.place();
    if (!catalogImport_.prepare(catalogPath_, catalog_.viewName(0), catalogDirectory_,
                                hostFile, catalogError_)) return;
    if (catalogImport_.replacesFile) ImGui::OpenPopup("Replace file##catalog");
    else finishCatalogImport(false, commitImport);
}

void DiskCommander_ImGui::State::CatalogPane::finishCatalogImport(bool replace, const CommitCatalogImport& commitImport)
{
    auto pending = std::exchange(catalogImport_, {});
    catalogError_.clear();
    if (!commitImport(pending, replace, catalogError_)) return;
    const auto notice = std::exchange(catalogError_, {});

    DiskCatalog refreshed;
    if (!catalogParents_.empty()) {
        refresh();
        refreshed = catalog_;
    } else if (!refreshed.open(catalogPath_, catalogError_)) {
        catalogError_ = "Imported " + pending.guestPath + ". " + catalogError_;
        return;
    }
    catalog_ = std::move(refreshed);
    catalogSearch_[0] = 0;
    captureReview_ = services_.captureReview ? services_.captureReview(catalogPath_) : std::string{};
    updateCatalogRows();
    const auto& files = entries();
    const auto match = std::find_if(files.begin(), files.end(), [&](const auto& file) {
        return file.path == pending.guestPath;
    });
    selectCatalogFile(match == files.end() ? -1 : static_cast<int>(match - files.begin()));
    catalogError_ = "Imported " + pending.guestPath;
    if (!pending.note.empty()) catalogError_ += " · " + pending.note;
    if (!notice.empty()) catalogError_ += "\n" + notice;
}

void DiskCommander_ImGui::State::CatalogPane::renderCatalogImport(const CommitCatalogImport& commitImport)
{
    // Into the image itself or one of its partitions: a disk or archive opened
    // inside it is a copy.
    const bool supported = commitImport && writableImage();
    constexpr const char* enterPath = "Import file##catalog";
    std::string path;
    ImGui::BeginDisabled(!supported);
    if (ImGui::Button("Import file…")) {
#ifdef __EMSCRIPTEN__
        if (services_.beginUpload && services_.beginUpload()) {
            catalogUploadImage_ = catalogPath_;
            catalogUploadDirectory_ = catalogDirectory_;
        } else {
            catalogError_ = "The browser file picker is busy";
        }
#else
        const auto picked = services_.pick(DiskCommanderHost::Dialog::Open, "Import file into disk", {}, {}, path);
        if (picked == DiskCommanderHost::Choice::Unavailable) {
            catalogInput_[0] = 0;
            ImGui::OpenPopup(enterPath);
        }
#endif
    }
    ImGui::EndDisabled();
    if (!supported && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip(flatWritable() ? "Open a host folder in the other panel and copy with F5."
            : "Import is available for raw and 2IMG disks with one DOS 3.3 or ProDOS filesystem.");

    constexpr auto flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(enterPath, nullptr, flags)) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 28);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputTextWithHint("##catalog-input", "Enter the host file path",
            catalogInput_.data(), catalogInput_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::BeginDisabled(catalogInput_[0] == 0);
        const bool import = ImGui::Button("Import");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ImGui::CloseCurrentPopup();
        } else if ((enter || import) && catalogInput_[0]) {
            path = catalogInput_.data();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!path.empty()) prepareCatalogImport(path, commitImport);
#ifdef __EMSCRIPTEN__
    if (!catalogUpload_.empty()) {
        const auto upload = std::exchange(catalogUpload_, {});
        if (supported && catalogPath_ == catalogUploadImage_ && catalogDirectory_ == catalogUploadDirectory_)
            prepareCatalogImport(upload, commitImport);
        else
            catalogError_ = "The selected disk or directory changed. Choose the file again.";
        std::error_code ec;
        std::filesystem::remove(fsPath(upload), ec);
    }
#endif
    if (ImGui::BeginPopupModal("Replace file##catalog", nullptr, flags)) {
        ImGui::TextWrapped("A file named %s already exists on this disk.", catalogImport_.guestPath.c_str());
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            catalogImport_ = {};
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Replace")) {
            finishCatalogImport(true, commitImport);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

#ifdef __EMSCRIPTEN__
void DiskCommander_ImGui::State::receiveCatalogImport(std::string path, std::string error)
{
    if (!catalogOpen_ && !path.empty()) {
        std::error_code ec;
        std::filesystem::remove(fsPath(path), ec);
        return;
    }
    if (!error.empty()) panes_[activePane_].catalogError_ = std::move(error);
    panes_[activePane_].catalogUpload_ = std::move(path);
}
#endif

void DiskCommander_ImGui::State::CatalogPane::renderExpanded()
{
    const bool keyboard = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                          !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive();
    if (ImGui::Button("Back to catalog") || (keyboard && ImGui::IsKeyPressed(ImGuiKey_Escape)))
        catalogExpanded_ = false;
    int target = -1;
    for (int direction : {-1, 1}) {
        const int index = adjacentCatalogFile(direction);
        ImGui::SameLine();
        ImGui::BeginDisabled(index < 0);
        const auto key = direction < 0 ? ImGuiKey_LeftArrow : ImGuiKey_RightArrow;
        if (ImGui::Button(direction < 0 ? "Previous file" : "Next file") ||
            (index >= 0 && keyboard && ImGui::IsKeyPressed(key)))
            target = index;
        ImGui::EndDisabled();
    }
    if (target >= 0) selectCatalogFile(target);
    if (catalogSelection_ >= 0) {
        const auto& path = entries()[catalogSelection_].path;
        const auto name = path.substr(path.find_last_of('/') + 1);
        if (ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize(name.c_str()).x +
            ImGui::GetStyle().ItemSpacing.x) ImGui::SameLine();
        ImGui::TextUnformatted(name.c_str());
        ImGui::SetItemTooltip("%s", path.c_str());
    }
    if (catalogPreviewResetScroll_) {
        ImGui::SetNextWindowScroll({0, 0});
        catalogPreviewResetScroll_ = false;
    }
    if (ImGui::BeginChild("##expanded-preview")) renderCatalogPreview();
    ImGui::EndChild();
}

void DiskCommander_ImGui::State::CatalogPane::renderExtraction(bool requestExtract)
{
    constexpr const char* extractPopup = "Extract file##catalog";
    if (requestExtract) {
        const auto& file = entries()[static_cast<std::size_t>(catalogSelection_)];
        std::string destination, unread;
        std::vector<uint8_t> bytes;
        const bool read = file.readable && catalog_.read(file.path, bytes, unread);
        const auto picked = services_.pick(DiskCommanderHost::Dialog::Save, "Extract file", {},
                                             suggestedName(catalog_, file, read ? &bytes : nullptr), destination);
        if (picked == DiskCommanderHost::Choice::Selected) extractCatalogFile(catalogSelection_, destination, true);
        if (picked == DiskCommanderHost::Choice::Unavailable) {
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
            return;
        }
        const auto& file = entries()[static_cast<std::size_t>(catalogExtraction_)];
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
            extractCatalogFile(catalogExtraction_, catalogOutput_.data(), false);
            catalogExtraction_ = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

}

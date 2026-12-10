// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// ImageWriter_ImGui — see the header for why this panel owns GL state.

#include "FilePathPicker.h"
#include "ImageWriter_ImGui.h"
#include "Pom2Build.h"

#include "IconsFontAwesome6.h"
#include "AtomicFileReplace.h"
#include "ImageWriterPdf.h"
#include "PinchZoom_ImGui.h"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>

#include "Pom2GL.h"

// Declarations only — the single non-static stb_image_write implementation
// lives in Pom2HgrPaintHost.cpp (see the note at the top of that file).
#include "stb_image_write.h"
#include "Utf8Path.h"

namespace pom2 {

namespace {

constexpr float kZooms[] = { 0.25f, 0.5f, 0.75f, 1.0f, 2.0f };
constexpr const char* kZoomLabels =
    "Fit width\0" "25%\0" "50%\0" "75%\0" "100%\0" "200%\0";

// Page DPI choices. 144 is the reference's default; 72/96 are cheap
// previews, 216/288 are 3x/4x the 72 dpi pin pitch for print-quality PNGs.
constexpr int kDpis[] = { 72, 96, 120, 144, 216, 288 };
constexpr const char* kDpiLabels =
    "72 dpi\0" "96 dpi\0" "120 dpi\0" "144 dpi\0" "216 dpi\0" "288 dpi\0";

std::string timestampedName(const char* prefix, const char* ext)
{
    const std::time_t t = std::time(nullptr);
    // localtime_r, not localtime: the latter hands back a shared static `tm`,
    // and ClockCard converts times of its own on the CPU thread (a ProDOS
    // timestamp under stateMutex). Same split as HostClock.h's localTimeOf.
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
    return std::string(prefix) + stamp + ext;
}

/// A stem for which `dir/<stem><probeSuffix>` does not already exist.
///
/// The timestamp has ONE-SECOND resolution and the export buttons are one
/// click apart: "Save sheet as PNG" twice in the same second wrote the same
/// filename twice and the second export silently replaced the first, while
/// the status line reported both as saved. `probeSuffix` is what the caller
/// really appends — the multi-sheet save adds "-p01.png", not the bare
/// extension — so the test is on the file that will actually be written.
std::string uniqueStem(const std::string& dir, const char* prefix,
                       const char* probeSuffix)
{
    namespace fs = std::filesystem;
    const std::string base = timestampedName(prefix, "");
    std::error_code ec;
    for (int n = 0; n < 1000; ++n) {
        const std::string stem =
            n ? base + "-" + std::to_string(n) : base;
        if (!fs::exists(pom2::fsPath(dir) / pom2::fsPath(stem + probeSuffix), ec)) return stem;
    }
    return base;                       // pathological — 1000 in one second
}

// A grey note after the last item: on the same line when it fits, on a
// wrapped line of its own when the window is too narrow — never cut.
void noteAfter(const char* text)
{
    const float need = ImGui::CalcTextSize(text).x + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < need) ImGui::NewLine();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

// The paper still in the printer, as the user would see it on the desk:
// where each form begins (`ESC v`, `ESC H`, DIP SW1-4 — blue, dashed, across
// the sheet) and the print line (a red mark in the pin-feed strip).
// `sheetTopIn` is this sheet's top edge relative to the sheet under the head
// (0, or minus a sheet for the one above it).
void drawFormMarks(const ImVec2& p0, float totalW, float pxPerIn,
                   const ImageWriter::PaperView& pv, double sheetTopIn, bool head)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 kTof  = IM_COL32( 70, 120, 200, 200);
    const ImU32 kHead = IM_COL32(210,  40,  40, 230);
    if (pv.formLength > 0.0 && pv.formLength * pxPerIn >= 6.0) {
        const double first = std::ceil((sheetTopIn - pv.formTop) / pv.formLength);
        for (int k = 0; k < 400; ++k) {
            const double y = pv.formTop + (first + k) * pv.formLength - sheetTopIn;
            if (y > pv.sheetH + 1e-9) break;
            const float sy = p0.y + static_cast<float>(y) * pxPerIn;
            for (float x = 0.0f; x < totalW; x += 10.0f)
                dl->AddLine(ImVec2(p0.x + x, sy),
                            ImVec2(p0.x + std::min(totalW, x + 5.0f), sy), kTof, 1.0f);
        }
    }
    if (head && !pv.noPaper) {
        const float hy = p0.y + static_cast<float>(pv.headY - sheetTopIn) * pxPerIn;
        const float s = std::max(4.0f, 0.12f * pxPerIn);
        dl->AddTriangleFilled(ImVec2(p0.x, hy - s), ImVec2(p0.x + 1.6f * s, hy),
                              ImVec2(p0.x, hy + s), kHead);
        dl->AddTriangleFilled(ImVec2(p0.x + totalW, hy - s),
                              ImVec2(p0.x + totalW - 1.6f * s, hy),
                              ImVec2(p0.x + totalW, hy + s), kHead);
    }
}

} // namespace

ImageWriter_ImGui::~ImageWriter_ImGui() { shutdown(); }

void ImageWriter_ImGui::shutdown()
{
    if (tex_) {
        GLuint t = tex_;
        glDeleteTextures(1, &t);
        tex_ = 0;
    }
    texPage_ = -2;
    texRev_  = 0;
    texW_ = texH_ = 0;
    for (auto& t : sheetTex_) {
        if (t.id) { GLuint g = t.id; glDeleteTextures(1, &g); }
    }
    sheetTex_.clear();
}

// One texture per sheet IN VIEW. A completed sheet never changes (its key is
// its ejection serial, Page::serial); the sheet in the printer (key -1)
// re-uploads when the raster revision moves.
unsigned ImageWriter_ImGui::sheetTexture(const ImageWriter::Page& p, int key,
                                         uint32_t rev, int frame)
{
    SheetTex* slot = nullptr;
    for (auto& t : sheetTex_)
        if (t.key == key) { slot = &t; break; }
    const bool fresh = slot && slot->w == p.w && slot->h == p.h &&
                       (key >= 0 || slot->rev == rev);
    if (slot && fresh) { slot->lastFrame = frame; return slot->id; }
    if (!slot) {
        // Reuse the texture of a sheet that has left the view, else a new one.
        for (auto& t : sheetTex_)
            if (t.lastFrame < frame - 1 && (!slot || t.lastFrame < slot->lastFrame))
                slot = &t;
        if (!slot) { sheetTex_.emplace_back(); slot = &sheetTex_.back(); }
    }
    ImageWriter::pageToRgba(p, rgba_);
    if (!slot->id) {
        GLuint g = 0;
        glGenTextures(1, &g);
        glBindTexture(GL_TEXTURE_2D, g);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        slot->id = g;
        slot->w = slot->h = 0;
    }
    glBindTexture(GL_TEXTURE_2D, slot->id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (p.w != slot->w || p.h != slot->h) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, p.w, p.h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, rgba_.data());
        slot->w = p.w;
        slot->h = p.h;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, p.w, p.h,
                        GL_RGBA, GL_UNSIGNED_BYTE, rgba_.data());
    }
    slot->key = key;
    slot->rev = rev;
    slot->lastFrame = frame;
    return slot->id;
}

// Keep the textures of the sheets in view plus a couple to scroll onto.
void ImageWriter_ImGui::trimSheetTextures(int frame)
{
    constexpr std::size_t kKeep = 3;
    while (sheetTex_.size() > kKeep) {
        auto oldest = std::min_element(sheetTex_.begin(), sheetTex_.end(),
            [](const SheetTex& a, const SheetTex& b) { return a.lastFrame < b.lastFrame; });
        if (oldest->lastFrame >= frame) break;      // all of them are on screen
        if (oldest->id) { GLuint g = oldest->id; glDeleteTextures(1, &g); }
        sheetTex_.erase(oldest);
    }
}

// Two-finger pinch / Ctrl+wheel over the paper (PinchZoom.h): one rung of
// the zoom ladder per ×1.25 of gesture, about the fingers — the paper point
// under them stays put. From "Fit width" the first rung is the one next to
// the fitted scale in the gesture's direction (pinch::ladderMove). A smart
// magnify goes back to Fit width. Called
// inside the paper child, before the frame's scale is taken.
void ImageWriter_ImGui::pinchZoom(float fitScale)
{
    pinch::Gesture pg;
    const ImVec2 wmin = ImGui::GetWindowPos();
    const ImVec2 wmax(wmin.x + ImGui::GetWindowSize().x, wmin.y + ImGui::GetWindowSize().y);
    if (!pinchZoomTake(wmin, wmax, pg)) return;
    constexpr int kRungs = static_cast<int>(sizeof(kZooms) / sizeof(kZooms[0]));
    const float before = zoomMode_ == 0 ? fitScale : kZooms[zoomMode_ - 1];
    if (pg.fit) {
        zoomMode_ = 0;
    } else {
        const int steps = pinchLadder_.feed(pg.logScale);
        if (steps == 0) return;
        // Out of Fit, the first rung is the one next to the fitted scale in
        // the gesture's direction, and none that way leaves Fit alone
        // (pinch::ladderMove): a pinch never zooms the other way.
        const int rung = pinch::ladderMove(kZooms, kRungs, zoomMode_ - 1, fitScale, steps);
        if (rung < 0) return;
        zoomMode_ = rung + 1;
        follow_ = false;
        scrollToShown_ = false;
    }
    const float k = (zoomMode_ == 0 ? fitScale : kZooms[zoomMode_ - 1]) / before;
    const ImVec2 c = ImGui::GetCursorScreenPos();
    ImGui::SetScrollX(ImGui::GetScrollX() + (pg.focal.x - c.x) * (k - 1.0f));
    ImGui::SetScrollY(ImGui::GetScrollY() + (pg.focal.y - c.y) * (k - 1.0f));
}

void ImageWriter_ImGui::uploadPage(const ImageWriter::Page& p,
                                   int pageIdx, uint32_t rev)
{
    if (p.w <= 0 || p.h <= 0) return;
    // Completed sheets never change, so their revision is irrelevant; the
    // sheet in progress re-uploads whenever the printer touched a dot.
    if (tex_ && texPage_ == pageIdx && (pageIdx >= 0 || texRev_ == rev)) return;

    ImageWriter::pageToRgba(p, rgba_);

    if (!tex_) {
        GLuint t = 0;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        tex_  = t;
        texW_ = texH_ = 0;
    }
    glBindTexture(GL_TEXTURE_2D, tex_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (p.w != texW_ || p.h != texH_) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, p.w, p.h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, rgba_.data());
        texW_ = p.w;
        texH_ = p.h;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, p.w, p.h,
                        GL_RGBA, GL_UNSIGNED_BYTE, rgba_.data());
    }
    texPage_ = pageIdx;
    texRev_  = rev;
}

void ImageWriter_ImGui::uploadRgba(const std::vector<uint8_t>& rgba,
                                   int w, int h, int key)
{
    if (w <= 0 || h <= 0 ||
        rgba.size() < static_cast<size_t>(w) * h * 4) return;
    if (tex_ && texPage_ == key) return;      // already resident

    if (!tex_) {
        GLuint t = 0;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        tex_  = t;
        texW_ = texH_ = 0;
    }
    glBindTexture(GL_TEXTURE_2D, tex_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (w != texW_ || h != texH_) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        texW_ = w;
        texH_ = h;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h,
                        GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    }
    texPage_ = key;
    texRev_  = 0;
}

void ImageWriter_ImGui::runPendingSave()
{
    PendingSave job = std::move(pendingSave_);
    pendingSave_ = {};
    switch (job.kind) {
    case PendingSave::Kind::None:
        return;
    case PendingSave::Kind::Png: {
        if (job.pages.empty()) return;
        if (pickFilePath(true, "Save sheet as PNG", "png", job.path) == FileDialogResult::Cancelled) return;
        std::string err;
        status_ = savePagePng(job.pages.front(), job.path, err)
                ? "Saved " + job.path
                : "Save failed: " + err;
        return;
    }
    case PendingSave::Kind::AllPng: {
        size_t ok = 0;
        std::string err;
        for (size_t i = 0; i < job.pages.size(); ++i) {
            char suffix[16];
            std::snprintf(suffix, sizeof(suffix), "-p%02zu.png", i + 1);
            const std::string path =
                pom2::utf8(pom2::fsPath(job.dir) / pom2::fsPath(job.base + suffix));
            if (savePagePng(job.pages[i], path, err)) ++ok;
        }
        status_ = "Saved " + std::to_string(ok) + " / " +
                  std::to_string(job.pages.size()) + " sheet(s) → " + job.dir +
                  (ok == job.pages.size() ? "" : ("  (" + err + ")"));
        return;
    }
    case PendingSave::Kind::Pdf: {
        if (pickFilePath(true, "Save printer PDF", "pdf", job.path) == FileDialogResult::Cancelled) return;
        std::vector<const ImageWriter::Page*> sheets;
        for (const ImageWriter::Page& p : job.pages) sheets.push_back(&p);
        std::string err;
        status_ = writeImageWriterPdf(sheets, job.path, err)
                ? "Saved " + std::to_string(sheets.size()) + " page(s) → " + job.path
                : "PDF save failed: " + err;
        return;
    }
    }
}

bool ImageWriter_ImGui::savePagePng(const ImageWriter::Page& p,
                                    const std::string& path, std::string& err)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path out(pom2::fsPath(path));
    if (out.has_parent_path()) fs::create_directories(out.parent_path(), ec);

    std::vector<uint8_t> rgba;
    ImageWriter::pageToRgba(p, rgba);
    // Unique per process + per call — see tempSiblingPath.
    const fs::path tmp = tempSiblingPath(out);
    // The user picked `out`; this sibling name is ours by construction and got
    // none of that choice's scrutiny, while stb's fopen("wb") follows symlinks
    // like any other open. Clear the way (or refuse) before writing — the same
    // guard every other write-back path in POM2 runs. See prepareTempPath.
    std::error_code prepEc;
    if (!prepareTempPath(tmp, prepEc)) {
        err = "temp path unusable " + pom2::utf8(tmp) + ": " + prepEc.message();
        return false;
    }
    if (stbi_write_png(pom2::utf8(tmp).c_str(), p.w, p.h, 4,
                       rgba.data(), p.w * 4) == 0) {
        err = "stbi_write_png failed (is " + pom2::utf8(out) + " writable?)";
        fs::remove(tmp, ec);
        return false;
    }
    std::error_code permEc;
    const auto perms = fs::status(out, permEc).permissions();
    if (!permEc) fs::permissions(tmp, perms, ec);
    ec.clear();
    if (!replaceFileAtomic(tmp, out, ec)) {
        err = "cannot replace " + pom2::utf8(out) + ": " + ec.message();
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

void ImageWriter_ImGui::render(bool* open, ImageWriter& iw,
                               const HostInfo& host)
{
    if (!open || !*open) return;

    ImGui::SetNextWindowSize(ImVec2(760, 640), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(ICON_FA_PRINT " ImageWriter II###imageWriterPanel",
                      open)) {
        ImGui::End();
        return;
    }

    // ─── Front panel ─────────────────────────────────────────────────────
    if (ImGui::Button(ICON_FA_SCISSORS " Tear off")) {
        iw.notifyTearOff();
        iw.formFeed();
        follow_ = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Not on the printer: POM2 tears the printed paper off "
                          "and puts it on the stack\n(and in the print history); "
                          "fresh paper comes up with its top edge at the head.\n"
                          "A blank sheet is not kept. The printer's own FORM FEED "
                          "is with its buttons below.");
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_ROTATE_LEFT " Reset printer")) {
        iw.resetPrinterHard();
        status_ = "Printer reset — pitch, margins and soft switches back to defaults.";
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Power-cycle the printer: factory settings; a sheet "
                          "in progress is ejected onto the stack, not lost.");
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_TRASH " Clear all")) {
        iw.notifyTearOff();
        iw.clearAll();
        viewPage_ = -1;
        texPage_  = -2;
        status_   = "Paper tray emptied.";
    }
    // Beside the buttons when it fits, on its own wrapped line when not: a
    // narrow window cut it at "fed by Super Serial (p".
    {
        const char* src = host.haveSource ? host.sourceLabel.c_str()
                                          : "no printer interface card plugged";
        const float need = ImGui::CalcTextSize(src).x + ImGui::CalcTextSize(" | ").x +
                           2.0f * ImGui::GetStyle().ItemSpacing.x;
        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x >= need) {
            ImGui::TextDisabled("|");
            ImGui::SameLine();
            ImGui::TextDisabled("%s", src);
        } else {
            ImGui::NewLine();
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", src);
            ImGui::PopStyleColor();
        }
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The ImageWriter is the printer, not the card. "
                          "Plug a Printer or Grappler+ card in Slot Config, "
                          "then PR#n from BASIC.");
    // What the printer is doing, or why it takes nothing — always in view.
    {
        const std::string line = iw.panelStatus(host.haveSource);
        const bool trouble = !iw.selected() || iw.cableView().held;
        if (!line.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text,
                                  trouble ? ImVec4(0.95f, 0.55f, 0.20f, 1.0f)
                                          : ImVec4(0.70f, 0.75f, 0.80f, 1.0f));
            ImGui::TextWrapped("%s", line.c_str());
            ImGui::PopStyleColor();
        }
    }

    // ─── Sheet selection ─────────────────────────────────────────────────
    // Which sheet the panel is showing is DERIVED state over a vector the
    // printer owns, so it is resolved on demand and never cached across a
    // call into `iw`. Any eject invalidates it two ways:
    //
    //   * `newPage()` push_back()s into `pages_`, which reallocates — a
    //     `const Page&` taken before it dangles (ASan caught exactly that
    //     on the "Print now" path below, which calls flushPending());
    //   * at the cap `retireSheet` erases the oldest blank sheet (else the oldest) and shifts without
    //     reallocating, so no reference dangles but every index silently
    //     names a different sheet, and `shown` / `nDone` / the texture
    //     cache key stop agreeing with each other.
    //
    // Hence: mutate first, `resolve()` after, and pass `sheet(sel)` into
    // the call that needs it rather than holding it. "Form feed", "Reset
    // printer" and "Clear all" above sit before the first resolve for the
    // same reason.
    struct Selection {
        size_t nDone  = 0;   // completed sheets on the stack
        bool   prev   = false; // + the fanfold sheet above the head, still attached
        int    nTotal = 1;   // + the one under the head
        int    shown  = 0;   // 0 .. nTotal-1
    };
    auto resolve = [&]() -> Selection {
        Selection s;
        s.nDone  = iw.completedPageCount();
        s.prev   = iw.previousSheet() != nullptr;
        s.nTotal = static_cast<int>(s.nDone) + (s.prev ? 1 : 0) + 1;
        // "Follow" means "show me what is being printed". After a form feed
        // the sheet under the head is blank and the interesting one is on
        // the stack, so follow the last *inked* sheet until the new one
        // gets ink — otherwise a one-page job looks like it printed nothing
        // at all.
        if (follow_) {
            viewPage_ = (s.nTotal > 1 && iw.currentPageBlank())
                            ? s.nTotal - 2
                            : -1;
        }
        s.shown = (viewPage_ < 0) ? s.nTotal - 1 : viewPage_;
        s.shown = std::clamp(s.shown, 0, s.nTotal - 1);
        return s;
    };
    auto sheetAt = [&iw](const Selection& s, int i) -> const ImageWriter::Page& {
        if (i < static_cast<int>(s.nDone)) return iw.completedPage(static_cast<size_t>(i));
        if (s.prev && i == static_cast<int>(s.nDone)) return *iw.previousSheet();
        return iw.currentPage();
    };
    auto sheet = [&sheetAt](const Selection& s) -> const ImageWriter::Page& {
        return sheetAt(s, s.shown);
    };
    // A completed sheet's texture key is its ejection serial (Page::serial):
    // when the cap drops a sheet, every index after it renames a different
    // page, and a bare index (or droppedPageCount() plus an index, once the
    // cap dropped blank sheets first) showed another sheet's pixels under
    // this sheet's label (sheetTexture).

    Selection sel = resolve();

    // ─── Page selector ───────────────────────────────────────────────────
    ImGui::BeginDisabled(sel.shown <= 0);
    if (ImGui::Button(ICON_FA_ARROW_LEFT "##pgPrev")) {
        viewPage_ = sel.shown - 1;
        follow_   = false;
        scrollToShown_ = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(sel.shown >= sel.nTotal - 1);
    if (ImGui::Button(ICON_FA_ARROW_RIGHT "##pgNext")) {
        viewPage_ = (sel.shown + 1 >= sel.nTotal - 1) ? -1 : sel.shown + 1;
        follow_   = (sel.shown + 1 >= sel.nTotal - 1);
        scrollToShown_ = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Text("Sheet %d / %d%s", sel.shown + 1, sel.nTotal,
                (sel.shown == sel.nTotal - 1) ? "  (in the printer)" : "");
    ImGui::SameLine();
    if (ImGui::Checkbox("Follow", &follow_) && follow_) viewPage_ = -1;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Always show the sheet currently under the head.");

    ImGui::SameLine();
    ImGui::SetNextItemWidth(110);
    ImGui::Combo("##zoom", &zoomMode_, kZoomLabels);

    if (iw.droppedPageCount() > 0) {
        char dropped[64];
        std::snprintf(dropped, sizeof dropped, "(%zu older sheet%s dropped)",
                      iw.droppedPageCount(), iw.droppedPageCount() == 1 ? "" : "s");
        noteAfter(dropped);
    }

    // ─── Printer settings ────────────────────────────────────────────────
    // ─── Print history (printer plan phase E) ────────────────────────────
    if (ImGui::CollapsingHeader("Print history")) {
        if (host.history.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped(
                "Nothing stored yet. Every sheet the printer ejects is saved "
                "here and survives quitting.");
            ImGui::PopStyleColor();
            if (!host.historyDir.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("Folder: %s", host.historyDir.c_str());
                ImGui::PopStyleColor();
            }
        } else {
            ImGui::Text("%zu stored page(s)", host.history.size());
            ImGui::SameLine();
            if (viewHistory_ >= 0 && ImGui::SmallButton("Back to the platen")) {
                viewHistory_ = -1;
                historyFile_.clear();
                texPage_ = -2;          // force the live sheet to re-upload
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear all") && host.onClearHistory) {
                host.onClearHistory();
                viewHistory_ = -1;
                historyFile_.clear();
                texPage_ = -2;
            }
            if (!host.historyDir.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("Deletes every stored page from %s",
                                  host.historyDir.c_str());

            if (ImGui::BeginTable("##iwHistory", 5,
                                  ImGuiTableFlags_Borders |
                                  ImGuiTableFlags_RowBg |
                                  ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingStretchProp,
                                  ImVec2(0, 160))) {
                ImGui::TableSetupColumn("When");
                ImGui::TableSetupColumn("Printer");
                ImGui::TableSetupColumn("Ribbon", ImGuiTableColumnFlags_WidthFixed, 70);
                ImGui::TableSetupColumn("Paper",  ImGuiTableColumnFlags_WidthFixed, 90);
                ImGui::TableSetupColumn("",       ImGuiTableColumnFlags_WidthFixed, 110);
                ImGui::TableHeadersRow();

                std::string deleteFile;
                for (size_t i = 0; i < host.history.size(); ++i) {
                    const auto& r = host.history[i];
                    ImGui::TableNextRow();
                    ImGui::PushID(static_cast<int>(i));

                    ImGui::TableNextColumn();
                    const bool sel2 = (viewHistory_ == static_cast<int>(i));
                    if (ImGui::Selectable(r.savedAt.c_str(), sel2,
                                          ImGuiSelectableFlags_SpanAllColumns)) {
                        viewHistory_ = sel2 ? -1 : static_cast<int>(i);
                        if (viewHistory_ < 0) { historyFile_.clear(); texPage_ = -2; }
                    }
                    ImGui::TableNextColumn(); ImGui::TextUnformatted(r.printer.c_str());
                    ImGui::TableNextColumn(); ImGui::TextUnformatted(r.ribbon.c_str());
                    ImGui::TableNextColumn();
                    ImGui::Text("%.2f x %.2f\"", r.paperW, r.paperL);
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("Delete")) deleteFile = r.file;

                    ImGui::PopID();
                }
                ImGui::EndTable();

                // Applied after the loop: deleting inside it would invalidate
                // the very vector being iterated.
                if (!deleteFile.empty() && host.onDeleteHistoryPage) {
                    host.onDeleteHistoryPage(deleteFile);
                    viewHistory_ = -1;
                    historyFile_.clear();
                    texPage_ = -2;
                }
            }
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped(
                "Click a row to put that sheet back on the canvas. The PNGs "
                "are in %s and can be opened directly.",
                host.historyDir.empty() ? "the printouts folder"
                                        : host.historyDir.c_str());
            ImGui::PopStyleColor();
        }
    }

    if (ImGui::CollapsingHeader("Printer settings")) {
        int paperIdx = static_cast<int>(iw.paperSize());
        ImGui::SetNextItemWidth(240);
        // A size set with the inch fields below is no named format any more.
        if (ImGui::BeginCombo("Paper", iw.paperIsCustom() ? "Custom"
                                       : ImageWriter::paperSizeName(iw.paperSize()))) {
            for (int i = 0; i < static_cast<int>(
                                    ImageWriter::PaperSize::Count); ++i) {
                const auto s = static_cast<ImageWriter::PaperSize>(i);
                if (ImGui::Selectable(ImageWriter::paperSizeName(s),
                                      i == paperIdx && !iw.paperIsCustom())) {
                    iw.setPaperSize(s);
                    texPage_ = -2;
                }
            }
            ImGui::EndCombo();
        }

        // Only a head whose wire is known prints round dots (wireDiameterIn:
        // the ImageWriter II's 0.30 mm, the ImageWriter I's 0.35 mm); the
        // others print square cells whatever this says, so it is not shown.
        if (const double wire = iw.wireDiameterIn(); wire > 0.0) {
            int shape = static_cast<int>(iw.dotShape());
            ImGui::SetNextItemWidth(240);
            if (ImGui::Combo("Dots", &shape, "Round (the real pin)\0Square (sharper on screen)\0")) {
                iw.setDotShape(static_cast<ImageWriter::DotShape>(shape));
                texPage_ = -2;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Round: each pin strikes a dot of this head's %.2f mm wire, as "
                                  "on paper.\nSquare: each dot fills its whole cell, POM2's look "
                                  "before; sharper text on screen.\nApplies to what prints from "
                                  "now on.", wire * 25.4);
        }

        int dpiIdx = 3;
        for (int i = 0; i < static_cast<int>(sizeof(kDpis) / sizeof(kDpis[0])); ++i)
            if (kDpis[i] == iw.dpi()) dpiIdx = i;
        ImGui::SetNextItemWidth(240);
        if (ImGui::Combo("Page resolution", &dpiIdx, kDpiLabels)) {
            iw.setDpi(kDpis[dpiIdx]);
            texPage_ = -2;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Raster density of the rendered page. The "
                              "printer's own dot densities (72-320 dpi) are "
                              "set by the guest and unaffected.\n"
                              "Changing this restarts the sheet in progress.");

        // ── Which head (printer plan phase C) ─────────────────────────
        {
            int mi = static_cast<int>(iw.model());
            const char* labels[static_cast<int>(pom2::IwModel::Count)];
            for (int i = 0; i < static_cast<int>(pom2::IwModel::Count); ++i)
                labels[i] = ImageWriter::modelName(static_cast<pom2::IwModel>(i));
            ImGui::SetNextItemWidth(200);
            if (ImGui::Combo("Printer", &mi, labels,
                             static_cast<int>(pom2::IwModel::Count))) {
                iw.setModel(static_cast<pom2::IwModel>(mi));
                texPage_ = -2;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "All three speak the C. Itoh 8510 command set; the "
                    "ImageWriter II is the superset.\n"
                    "The I and the DMP have no colour ribbon and no draft/NLQ "
                    "tiers, and the DMP powers up at Pica 10 cpi.\n"
                    "Switching is a power cycle — the faces and the pitch "
                    "change, so the sheet cannot carry over.");
        }

        // ── Front panel (printer plan phase D) ───────────────────────
        {
            bool pw = iw.powered();
            if (ImGui::Checkbox("Power", &pw)) iw.setPowered(pw);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "Switched off, the printer takes nothing the Apple II "
                    "sends, and KEEPS THE PAPER.\n"
                    "Switched on, it comes up selected with its settings back "
                    "to the power-on defaults; the sheet stays.\n"
                    "Reset printer is a power cycle that also ejects a printed "
                    "sheet onto the stack.");

            ImGui::SameLine();
            // Ticked only when the printer takes data: deselected by the
            // Apple II (DC3) shows unticked, and ticking reselects it.
            bool on = iw.selected();
            ImGui::BeginDisabled(!iw.powered() || iw.dipError());
            if (ImGui::Checkbox("Select (online)", &on)) iw.setOnline(on);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(
                    "The front-panel SELECT. Deselected, the printer is on but "
                    "takes nothing: with \"Make the Apple II wait\" on\n"
                    "a serial card holds the Apple II until Select is back; "
                    "otherwise what it sends is lost.\n"
                    "Also reselects a printer the Apple II deselected with DC3.");

            // POWER with a button held: the self-test and the data dump
            // (ImageWriter_Panel.cpp, Owner's Manual p. 23, TR p. 17).
            if (!iw.powered()) {
                if (ImGui::SmallButton("On, holding FORM FEED (self-test)"))
                    iw.powerOn(ImageWriter::PowerOnHold::FormFeed);
                ImGui::SameLine();
                if (ImGui::SmallButton("On, holding SELECT (hex dump)"))
                    iw.powerOn(ImageWriter::PowerOnHold::Select);
            } else if (iw.hexDump()) {
                ImGui::TextColored(ImVec4(0.95f, 0.65f, 0.20f, 1.0f),
                                   "hex dump: every byte prints as two digits "
                                   "until the printer is switched off");
            }

            // PRINT QUALITY and LINE FEED: the printer's own buttons, live only
            // while deselected (ImageWriter_Panel.cpp, Owner's Manual p. 42).
            {
                ImGui::BeginGroup();
                ImGui::BeginDisabled(iw.selected() || !iw.powered());
                if (iw.modelProfile().qualityTiers) {
                    const ImageWriter::Quality pq = iw.panelQuality();
                    const char* pqName = pq == ImageWriter::Quality::NLQ ? "NLQ"
                                       : pq == ImageWriter::Quality::Draft ? "Draft"
                                                                           : "Standard";
                    if (ImGui::Button((std::string("Print quality: ") + pqName +
                                       "##pq").c_str()))
                        iw.pressPrintQuality();
                    ImGui::SameLine();
                }
                // LINE FEED: a line on the press; held, a line every half
                // second up to four, then a form feed (Owner's Manual p. 43;
                // [F] the repeat interval is not in the manual).
                ImGui::Button("Line feed##panelLf");
                if (ImGui::IsItemActivated()) {
                    lfHeldFeeds_ = iw.pressLineFeed() ? 1 : 0;
                } else if (ImGui::IsItemActive() && lfHeldFeeds_ > 0 && lfHeldFeeds_ <= 4) {
                    const float held = ImGui::GetIO().MouseDownDuration[ImGuiMouseButton_Left];
                    if (held >= 0.5f * static_cast<float>(lfHeldFeeds_)) {
                        if (lfHeldFeeds_ < 4) iw.pressLineFeed();
                        else                  { iw.pressFormFeed(); follow_ = true; }
                        ++lfHeldFeeds_;
                    }
                } else if (!ImGui::IsItemActive()) {
                    lfHeldFeeds_ = 0;
                }
                ImGui::SameLine();
                // The printer's own FORM FEED: to the next top of form, only
                // while deselected (Owner's Manual p. 42).
                if (ImGui::Button("Form feed##panelFf")) { iw.pressFormFeed(); follow_ = true; }
                ImGui::EndDisabled();
                ImGui::EndGroup();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(
                        "The printer's own buttons. As on the real panel they "
                        "work only with Select off.\n"
                        "Print quality walks Draft, Standard, NLQ; a program's "
                        "ESC a overrides it, ESC c comes back to it.");
            }

            // The DIP switches (ImageWriterDip.h): read at power-on, as on
            // the real printer — set them, then power-cycle.
            if (iw.model() == pom2::IwModel::ImageWriterII &&
                ImGui::TreeNode("DIP switches")) {
                pom2::ImageWriterDip d = iw.dip();
                bool changed = false;
                static const char* kLang[8] = { "American", "Italian", "Danish",
                    "British", "German", "Swedish", "French", "Spanish" };
                int lang = d.language();
                ImGui::SetNextItemWidth(120);
                if (ImGui::Combo("SW1-1..3 language", &lang, kLang, 8)) {
                    d.sw1 = static_cast<uint8_t>((d.sw1 & ~0x07) | lang);
                    changed = true;
                }
                static const char* kPitch[4] = { "10 cpi (Pica)", "12 cpi (Elite)",
                    "17 cpi (Ultracondensed)", "160 dpi (Elite proportional)" };
                int pitch = static_cast<int>(d.pitch());
                ImGui::SetNextItemWidth(200);
                if (ImGui::Combo("SW1-6/7 pitch", &pitch, kPitch, 4)) {
                    d.sw1 = static_cast<uint8_t>((d.sw1 & ~0x60) | (pitch << 5));
                    changed = true;
                }
                bool form12 = d.form12(), perf = d.perfSkip();
                if (ImGui::Checkbox("SW1-4 12-inch form", &form12)) {
                    d.sw1 = static_cast<uint8_t>(form12 ? (d.sw1 | 0x08) : (d.sw1 & ~0x08));
                    changed = true;
                }
                ImGui::SameLine();
                bool follow = iw.formFollowsPaper();
                if (ImGui::Checkbox("form follows the paper (POM2)", &follow))
                    iw.setFormFollowsPaper(follow);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("On (the default), the page is as long as the "
                                      "paper set above and SW1-4 is not used:\n"
                                      "an A4 or Legal sheet is not cut at 11 in.");
                if (ImGui::Checkbox("SW1-5 perforation skip", &perf)) {
                    d.sw1 = static_cast<uint8_t>(perf ? (d.sw1 | 0x10) : (d.sw1 & ~0x10));
                    changed = true;
                }
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("SW1-8 line feed after CR: the \"Line feed "
                                   "after CR\" setting (Auto is POM2's).");
                ImGui::PopStyleColor();
                static const char* kBaud[4] = { "300", "1200", "2400", "9600" };
                int baud = d.sw2 & 0x03;
                ImGui::SetNextItemWidth(90);
                if (ImGui::Combo("SW2-1/2 baud", &baud, kBaud, 4)) {
                    d.sw2 = static_cast<uint8_t>((d.sw2 & ~0x03) | baud);
                    changed = true;
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("The line's rate is the serial card's: POM2 "
                                      "takes the card's programmed rate,\nand a "
                                      "mismatch is not modelled.");
                bool xon = d.xonXoff(), opt = d.optionCard();
                if (ImGui::Checkbox("SW2-3 XON/XOFF (open: hardware handshake)", &xon)) {
                    d.sw2 = static_cast<uint8_t>(xon ? (d.sw2 | 0x04) : (d.sw2 & ~0x04));
                    changed = true;
                }
                if (ImGui::Checkbox("SW2-4 option card enabled", &opt)) {
                    d.sw2 = static_cast<uint8_t>(opt ? (d.sw2 | 0x08) : (d.sw2 & ~0x08));
                    changed = true;
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("No option card (32K memory, AppleTalk) is "
                                      "modelled: closed with none fitted,\nthe "
                                      "Error light blinks and the printer takes "
                                      "nothing (Owner's Manual p. 41).");
                if (changed) iw.setDip(d);
                if (ImGui::SmallButton("Factory settings")) iw.setDip(pom2::ImageWriterDip{});
                if (iw.dip().sw1 != iw.activeDip().sw1 || iw.dip().sw2 != iw.activeDip().sw2) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.95f, 0.65f, 0.20f, 1.0f),
                                       "read at the next power-on");
                }
                if (iw.dipError())
                    ImGui::TextColored(ImVec4(0.95f, 0.30f, 0.20f, 1.0f),
                                       "Error light blinking: SW2-4 is closed and "
                                       "no option card is fitted");
                ImGui::TreePop();
            }

            // Paper size, in the quarter-inch steps a tractor is adjusted in.
            float wIn = static_cast<float>(iw.paperWidthIn());
            float lIn = static_cast<float>(iw.paperLengthIn());
            ImGui::SetNextItemWidth(110);
            const bool wCh = ImGui::DragFloat("##paperW", &wIn, 0.25f,
                                              static_cast<float>(ImageWriter::kMinPaperWidthIn),
                                              static_cast<float>(ImageWriter::kMaxPaperWidthIn),
                                              "%.2f\" wide");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110);
            // "Paper##paperL", not "Paper": the size combo above already owns
            // the ID "Paper" under this same CollapsingHeader, and ImGui 1.92
            // paints a "Programmer error" tooltip on a duplicate ID by default
            // (ConfigDebugHighlightIdConflicts).
            const bool lCh = ImGui::DragFloat("Paper##paperL", &lIn, 0.25f,
                                              static_cast<float>(ImageWriter::kMinPaperLengthIn),
                                              static_cast<float>(ImageWriter::kMaxPaperLengthIn),
                                              "%.2f\" long");
            if (wCh || lCh) {
                // The printer clamps and snaps; take back what it committed
                // so the widget cannot disagree with the paper.
                double cw = 0, cl = 0;
                iw.setPaperDimensions(wIn, lIn, &cw, &cl);
                texPage_ = -2;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "The paper, in 1/4\" steps: a sheet is what the tray, the PNG, "
                    "the PDF and the history hold.\nThe FORM is the program's "
                    "(ESC H, ESC v, DIP SW1-4) and may be shorter or longer;\n"
                    "changing the paper restarts the sheet in progress.");
        }

        // Fanfold or cut sheets, and how much of it (ImageWriter_Paper.cpp).
        {
            int kind = static_cast<int>(iw.paperKind());
            int stack = iw.stackSheets();
            bool finite = stack > 0;
            ImGui::SetNextItemWidth(240);
            bool ch = ImGui::Combo("Paper kind", &kind,
                                   "Fanfold (pin-fed, sheets joined)\0"
                                   "Cut sheets (one at a time)\0");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "Fanfold: the sheet above stays attached, so a reverse line "
                    "feed can go back onto it.\nCut sheets: each sheet ends on "
                    "its own; past its bottom edge the paper-out sensor stops "
                    "the printer\n(Load paper, then Select). ESC O turns the "
                    "sensor off: the head then prints on the bare platen.");
            if (kind == 0) {
                ch |= ImGui::Checkbox("Stack of", &finite);
                ImGui::SameLine();
                ImGui::BeginDisabled(!finite);
                ImGui::SetNextItemWidth(110);
                int n = std::max(1, stack);
                // Taken on Return or the +/- buttons, not on each key: every
                // change tears the printed sheet off and starts a new stack.
                if (ImGui::InputInt("sheets##iwStack", &n, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue)) {
                    stack = std::clamp(n, 1, 9999);
                    ch = true;
                }
                ImGui::EndDisabled();
                if (!finite) stack = 0;
                else if (stack == 0) stack = 100;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Unticked: the paper never runs out (the "
                                      "default). Ticked: when the stack ends the "
                                      "Error light comes on.");
            }
            if (ch) {
                iw.setPaperKind(static_cast<ImageWriter::PaperKind>(kind), stack);
                texPage_ = -2;
            }
            ImGui::SameLine();
            if (ImGui::Button("Load paper")) { iw.loadPaper(); texPage_ = -2; }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Put a new stack in, its top edge at the "
                                  "print line, or a new sheet, its first line "
                                  "1/6 inch down (ImageWriter II).\nAfter paper out, "
                                  "press Select to go on: nothing was lost.");
        }

        ImGui::Separator();

        // The real handshake, for every card that honours it (CableView):
        // the host's own control when it gave one, else the window's.
        {
            const auto& cv = iw.cableView();
            const bool own = static_cast<bool>(handshakeSet_);
            if ((own && cv.handshakes) || host.onBackPressureChanged) {
                bool bp = own ? handshakeGet_() : host.backPressure;
                if (ImGui::Checkbox("Make the Apple II wait for the printer", &bp)) {
                    if (own) handshakeSet_(bp);
                    else     host.onBackPressureChanged(bp);
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(cv.serial
                        ? "The real serial handshake: the printer drops DTR "
                          "when its 2 KB buffer has room for less than 30\n"
                          "characters, and raises it at 100 (or sends XOFF / "
                          "XON with SW2-3). The card's firmware waits.\n"
                          "Faithful, but an Apple II held for minutes looks "
                          "like a hang: off by default. Off, nothing waits\n"
                          "and nothing is lost. The paper builds up at the "
                          "same speed either way."
                        : "The real parallel handshake: once the printer's "
                          "2 KB buffer is full it holds BUSY / ACK, and the\n"
                          "card's firmware waits until the paper catches up.\n"
                          "Faithful, but an Apple II held for minutes looks "
                          "like a hang: off by default. The paper builds\n"
                          "up at the same speed either way.");
            }
        }

        ImGui::SetNextItemWidth(240);
        if (ImGui::BeginCombo("Ribbon", ImageWriter::ribbonName(iw.ribbon()))) {
            for (int i = 0; i < static_cast<int>(ImageWriter::Ribbon::Count);
                 ++i) {
                const auto rb = static_cast<ImageWriter::Ribbon>(i);
                if (ImGui::Selectable(ImageWriter::ribbonName(rb),
                                      rb == iw.ribbon()))
                    iw.setRibbon(rb);
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Which cartridge is in the printer. There is no colour "
                "\"mode\" on an ImageWriter II —\ncolour is the four-band "
                "ribbon, and the software picks a band with ESC K.\n"
                "So the guest has to ask for it: in Print Shop that means "
                "Setup → Printer →\n\"Apple Imagewriter II (C)\". The (M) "
                "driver never sends colour, whatever is fitted.");

        ImGui::SetNextItemWidth(240);
        if (ImGui::BeginCombo("Line feed after CR",
                              ImageWriter::autoFeedName(iw.autoFeedMode()))) {
            for (int i = 0; i < static_cast<int>(ImageWriter::AutoFeed::Count);
                 ++i) {
                const auto m = static_cast<ImageWriter::AutoFeed>(i);
                if (ImGui::Selectable(ImageWriter::autoFeedName(m),
                                      m == iw.autoFeedMode()))
                    iw.setAutoFeedMode(m);
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "The printer's SW A-8 switch.\n"
                "A bare PR#n : PRINT sends CR only, so the printer has to "
                "supply the feed.\nReal drivers send CR+LF themselves "
                "(double-spaced if the printer adds one too), and colour\n"
                "drivers put a bare CR between passes so they overprint — "
                "feed there and the colours\nstagger down the page.\n"
                "Auto watches the stream and settles it: no wrong answer "
                "to pick.");
        if (iw.autoFeedMode() == ImageWriter::AutoFeed::Auto) {
            noteAfter(iw.autoFeedLatchedOff() ? "(guest feeds its own lines)"
                                              : "(printer is feeding)");
        }
        if (iw.guestA8() >= 0) {
            // ESC D / ESC Z with bit 7 changed switch A-8 (DEV § ImageWriter
            // II printer): obeyed with On / Off, recorded in Auto.
            ImGui::TextColored(ImVec4(0.95f, 0.65f, 0.20f, 1.0f),
                "A-8 changed by the Apple II (ESC D / ESC Z): %s%s",
                iw.guestA8() == 1 ? "line feed after CR" : "no line feed after CR",
                iw.autoFeedMode() == ImageWriter::AutoFeed::Auto
                    ? " — not obeyed in Auto" : " — choose a value above to take it back");
        }

        // ─── Interface-card DIP (Grappler+ S1 printer type) ──────────────
        if (!host.cardDipOptions.empty() && host.onCardDipChanged) {
            const char* cur = "(unknown)";
            for (const auto& o : host.cardDipOptions)
                if (o.value == host.cardDipValue) cur = o.label;
            ImGui::SetNextItemWidth(240);
            if (ImGui::BeginCombo("Card emulates", cur)) {
                for (const auto& o : host.cardDipOptions) {
                    if (ImGui::Selectable(o.label, o.value == host.cardDipValue))
                        host.onCardDipChanged(o.value);
                    if (o.value == host.cardDipRecommended) {
                        ImGui::SameLine();
                        ImGui::TextDisabled("(matches this printer)");
                    }
                }
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "The interface card's DIP switches tell its firmware "
                    "which printer is on the cable.\nSet to anything but "
                    "the ImageWriter family, the card sends another "
                    "printer's escape codes\n(Epson graphics, for one) and "
                    "this printer renders them as garbage characters.");
            if (host.cardDipRecommended >= 0 &&
                host.cardDipValue != host.cardDipRecommended) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.4f, 1.0f),
                                   ICON_FA_TRIANGLE_EXCLAMATION
                                   " not an ImageWriter dialect");
            }
        }

        // ─── Trace log ───────────────────────────────────────────────────
        bool tracing = iw.tracing();
        if (ImGui::Checkbox("Log the printer stream to a file", &tracing)) {
            if (tracing) {
                namespace fs = std::filesystem;
                const std::string path =
                    pom2::utf8(pom2::fsPath(host.saveDir) / "imagewriter_trace.log");
                std::string err;
                status_ = iw.startTrace(path, err)
                        ? "Tracing to " + path
                        : "Cannot start trace: " + err;
            } else {
                iw.stopTrace();
                status_ = "Trace stopped.";
            }
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Writes every byte the printer receives, decoded (escape "
                "sequences, graphics setup, page ejects),\nto "
                "the per-user printouts folder. Turn this on when a "
                "printout comes out wrong —\nthe log says whether the guest "
                "is speaking this printer's language.");
        if (iw.tracing()) {
            noteAfter(("→ " + iw.tracePath()).c_str());
        }

        // The trace has to be armed before the job; this doesn't — the
        // last 256 KB the printer received is always kept, so a printout
        // that already came out wrong can still be handed over verbatim.
        ImGui::BeginDisabled(iw.rawStream().empty() || !host.canSaveFiles);
        if (ImGui::Button(ICON_FA_FLOPPY_DISK " Save raw stream…")) {
            namespace fs = std::filesystem;
            std::error_code ec;
            fs::create_directories(pom2::fsPath(host.saveDir), ec);
            const std::string path =
                pom2::utf8(pom2::fsPath(host.saveDir) /
                 pom2::fsPath(uniqueStem(host.saveDir, "imagewriter-stream-", ".bin") +
                  ".bin"));
            std::ofstream f(pom2::fsPath(path), std::ios::binary);
            const auto& raw = iw.rawStream();
            f.write(reinterpret_cast<const char*>(raw.data()),
                    static_cast<std::streamsize>(raw.size()));
            status_ = f ? "Wrote " + std::to_string(raw.size()) +
                              " bytes → " + path
                        : "Cannot write " + path;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Dump the exact bytes this printer received (the last "
                "256 KB), no matter when they arrived.\nThat file is what "
                "settles \"is the printout wrong, or is the guest sending "
                "something else?\".");
        {
            char held[48];
            std::snprintf(held, sizeof held, "(%zu B held)", iw.rawStream().size());
            noteAfter(held);
        }

        ImGui::SetNextItemWidth(240);
        if (ImGui::BeginCombo("Print speed",
                              ImageWriter::speedName(iw.speed()))) {
            for (int i = 0; i < static_cast<int>(ImageWriter::Speed::Count); ++i) {
                const auto s = static_cast<ImageWriter::Speed>(i);
                if (ImGui::Selectable(ImageWriter::speedName(s), s == iw.speed()))
                    iw.setSpeed(s);
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "How fast the mechanism prints what the card sends it.\n"
                "Real speed: the rate of the font the printer is using — "
                "draft 250, standard 180, NLQ 45\ncharacters a second, half "
                "in bold (Owner's Manual). A page builds up line by line.\n"
                "Slow motion: that rate x 0.18. Instant: everything prints "
                "the moment it arrives.\n"
                "The Apple II waits for the printer only with \"Make the "
                "Apple II wait\" ticked.");
    }

    // Paper size, page DPI and Instant speed all reach `resetPrinter()` /
    // `flushPending()`, which eject whatever was on the platen — so the
    // selection resolved for the page selector above may be a sheet out of
    // date by here (see Selection).
    sel = resolve();

    // ─── Save ────────────────────────────────────────────────────────────
    if (!host.canSaveFiles) {
        ImGui::BeginDisabled();
        ImGui::Button(ICON_FA_FLOPPY_DISK " Save sheet as PNG");
        ImGui::SameLine();
        ImGui::Button("Save all sheets");
        ImGui::SameLine();
        ImGui::Button("Save PDF");
        ImGui::EndDisabled();
#ifdef __EMSCRIPTEN__
        ImGui::SameLine();
        ImGui::TextDisabled("(unavailable in the browser build)");
#endif
    } else {
        namespace fs = std::filesystem;
        // Each button copies what it saves and leaves the dialog and the
        // file work to runPendingSave, after the printer's lock is released.
        if (ImGui::Button(ICON_FA_FLOPPY_DISK " Save sheet as PNG")) {
            pendingSave_ = {};
            pendingSave_.kind = PendingSave::Kind::Png;
            pendingSave_.pages.push_back(sheet(sel));
            pendingSave_.path =
                pom2::utf8(pom2::fsPath(host.saveDir) /
                 pom2::fsPath(uniqueStem(host.saveDir, "imagewriter-", ".png") +
                  ".png"));
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(sel.nDone == 0);
        if (ImGui::Button("Save all sheets")) {
            pendingSave_ = {};
            pendingSave_.kind = PendingSave::Kind::AllPng;
            for (size_t i = 0; i < sel.nDone; ++i) pendingSave_.pages.push_back(iw.completedPage(i));
            pendingSave_.dir = host.saveDir;
            pendingSave_.base = uniqueStem(host.saveDir, "imagewriter-", "-p01.png");
        }
        ImGui::EndDisabled();

        // Whole job as one multi-page PDF: every completed sheet plus the
        // sheet in progress if anything is on it.
        ImGui::SameLine();
        if (ImGui::Button("Save PDF")) {
            std::vector<const ImageWriter::Page*> sheets;
            for (size_t i = 0; i < sel.nDone; ++i)
                sheets.push_back(&iw.completedPage(i));
            if (const ImageWriter::Page* above = iw.previousSheet()) {
                if (std::any_of(above->pix.begin(), above->pix.end(),
                                [](uint8_t v) { return v != 0; }))
                    sheets.push_back(above);
            }
            if (!iw.currentPageBlank())
                sheets.push_back(&iw.currentPage());
            if (sheets.empty()) {
                status_ = "Nothing to export — the paper is blank.";
            } else {
                pendingSave_ = {};
                pendingSave_.kind = PendingSave::Kind::Pdf;
                for (const ImageWriter::Page* p : sheets) pendingSave_.pages.push_back(*p);
                pendingSave_.path =
                    pom2::utf8(pom2::fsPath(host.saveDir) /
                     pom2::fsPath(uniqueStem(host.saveDir, "imagewriter-", ".pdf") +
                      ".pdf"));
            }
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("All completed sheets (plus the one in the\n"
                              "platen, if printed on) as one PDF file.");
    }

    // ─── Status line ─────────────────────────────────────────────────────
    // The head, wrapped to the window; then what the printer is doing, in
    // the same words as the line under the buttons (panelActivity /
    // panelStatus) — they used to disagree ("Error light: out of paper" up
    // there, "printing… 171 B queued" down here).
    const ImageWriter::Status st = iw.status();
    ImGui::Separator();
    {
        char head[200];
        std::snprintf(head, sizeof head,
            "%llu byte%s  |  head %.2f\" x %.2f\"  |  %.1f cpi  |  %d dpi gfx"
            "  |  ribbon %s  |  %s%s",
            static_cast<unsigned long long>(iw.bytesReceived()),
            iw.bytesReceived() == 1 ? "" : "s",
            st.headX, st.headY, st.cpi, st.graphicsDpi, st.colorName,
            st.styleText.c_str(), st.inGraphics ? "  |  bit-image" : "");
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", head);
        ImGui::PopStyleColor();
    }
    {
        const bool trouble = !iw.selected() || iw.cableView().held;
        ImGui::PushStyleColor(ImGuiCol_Text, trouble ? ImVec4(0.95f, 0.55f, 0.20f, 1.0f)
                                                     : ImVec4(1.0f, 0.72f, 0.2f, 1.0f));
        ImGui::TextWrapped(ICON_FA_PRINT " %s", iw.panelActivity().c_str());
        ImGui::PopStyleColor();
        // The impatient way out (the real printer has no such button) —
        // only while the head CAN print what is owed.
        if (iw.busy() && iw.selected()) {
            if (ImGui::SmallButton("Print now")) {
                // Prints the whole queue, so it can eject: re-resolve before
                // anything downstream touches the stack again (see Selection).
                iw.flushPending();
                sel = resolve();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Skip the mechanism delay for what is still "
                                  "queued.");
        }
    }
    if (!status_.empty()) ImGui::TextDisabled("%s", status_.c_str());

    // ─── Page view ───────────────────────────────────────────────────────
    // A stored page takes over the canvas while the user is browsing the
    // history; leaving it drops straight back to whatever sheet they were on.
    bool showingHistory = false;
    if (viewHistory_ >= 0 &&
        viewHistory_ < static_cast<int>(host.history.size()) &&
        host.loadHistoryPage) {
        const auto& row = host.history[static_cast<size_t>(viewHistory_)];
        if (historyFile_ != row.file) {
            std::vector<uint8_t> px;
            int hw = 0, hh = 0;
            if (host.loadHistoryPage(row.file, px, hw, hh)) {
                // Reaching here means the FILE under this row changed, so the
                // cached texture is stale by definition — invalidate before
                // uploading. The key alone cannot say so: it is derived from
                // viewHistory_, and archiving a new sheet pushes it onto the
                // front of the newest-first list, changing the file under a
                // FIXED index. That left the previously viewed page's pixels
                // (and its paper decoration) on screen under the new page's
                // label, permanently. Same lesson the live-page key learned by
                // folding droppedPageCount() into its own key.
                texPage_ = -2;
                // Negative keys: a stored page can never collide with a live
                // page index in the texture cache.
                uploadRgba(px, hw, hh, -1000 - viewHistory_);
                historyFile_ = row.file;
                showingHistory = true;
            } else if (hw == -1) {
                // Not decoded yet (the host decodes with the printer's lock
                // released): the live sheet this frame, the stored one next.
            } else {
                viewHistory_ = -1;      // vanished under us
                historyFile_.clear();
            }
        } else {
            showingHistory = true;
        }
    } else {
        viewHistory_ = -1;
        historyFile_.clear();
    }

    // A request to re-upload (texPage_ = -2, set wherever the stack changed
    // under the same indices) also empties the fanfold's texture cache.
    if (texPage_ == -2) {
        for (auto& t : sheetTex_) t.key = kNoSheetKey;
        if (!showingHistory) texPage_ = -4;      // seen; no live key is -4
    }

    ImGui::BeginChild("##iwPaper", ImVec2(0, 0), true,
                      ImGuiWindowFlags_HorizontalScrollbar);
    if (iw.bytesReceived() == 0 && sel.nDone == 0 && iw.selected()) {
        // Only when the printer is ready: otherwise the status line above
        // names the real cause (off, deselected, the Error light).
        ImGui::TextDisabled(host.haveSource
            ? "Nothing printed yet. From BASIC:   PR#1 : PRINT \"HELLO\" : PR#0"
            : "Nothing printed yet. Plug a Printer or Grappler+ card in\n"
              "Slot Config, then from BASIC:   PR#1 : PRINT \"HELLO\" : PR#0");
        ImGui::Separator();
    }

    // An ImageWriter II is fed continuous fanfold stock, not cut sheets:
    // 9.5" wide paper = the 8.5" printable body plus a 0.5" pin-feed
    // strip each side, each strip perforated off along a vertical line
    // of holes on 0.5" centres, and one sheet joined to the next by a
    // horizontal perforation. Drawing only the printable raster made
    // POM2's paper look like an inkjet A4 sheet. The strips are paper,
    // not ink — they're decoration around the raster, so the page
    // bitmap and the "Save sheet as PNG" export stay pure printable
    // area. (Apple, *ImageWriter II Owner's Manual*, "Paper".)
    // Cut sheets have no pin-feed strips: the same margins, bare paper.
    const bool pinFeed = iw.paperKind() == ImageWriter::PaperKind::Fanfold;
    auto drawSheet = [pinFeed](const ImVec2& p0, int w, int h, int dpi, float scale,
                               unsigned texId) {
        const float stripPx  = 0.5f  * dpi;     // pin-feed strip
        const float holeR    = 0.078f * dpi;    // ⌀ ~4 mm
        const float holePitch= 0.5f  * dpi;     // holes on 1/2" centres
        const float totalW   = w + 2.0f * stripPx;
        const ImVec2 p1(p0.x + totalW * scale, p0.y + h * scale);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        const ImU32 kPaper = IM_COL32(250, 249, 244, 255);
        const ImU32 kHole  = IM_COL32( 42,  42,  46, 255);
        const ImU32 kPerf  = IM_COL32(196, 192, 182, 255);

        dl->AddRectFilled(pinFeed ? p0 : ImVec2(p0.x + stripPx * scale, p0.y),
                          pinFeed ? p1 : ImVec2(p1.x - stripPx * scale, p1.y), kPaper);

        // Sprocket holes down both strips.
        for (float y = holePitch * 0.5f; pinFeed && y < h; y += holePitch) {
            const float cy = p0.y + y * scale;
            for (int side = 0; side < 2; ++side) {
                const float cx = p0.x + (side ? totalW - stripPx * 0.5f
                                              : stripPx * 0.5f) * scale;
                dl->AddCircleFilled(ImVec2(cx, cy), holeR * scale, kHole, 12);
            }
        }
        // Tear-off perforations: vertical between each strip and the body,
        // horizontal where this sheet joins the next.
        auto dottedV = [&](float x) {
            const float sx = p0.x + x * scale;
            for (float y = 0; y < h; y += 0.06f * dpi)
                dl->AddLine(ImVec2(sx, p0.y + y * scale),
                            ImVec2(sx, p0.y + (y + 0.03f * dpi) * scale),
                            kPerf, 1.0f);
        };
        auto dottedH = [&](float y) {
            const float sy = p0.y + y * scale;
            for (float x = 0; x < totalW; x += 0.06f * dpi)
                dl->AddLine(ImVec2(p0.x + x * scale, sy),
                            ImVec2(p0.x + (x + 0.03f * dpi) * scale, sy),
                            kPerf, 1.0f);
        };
        if (pinFeed) {
            dottedV(stripPx);
            dottedV(stripPx + w);
            dottedH(0.0f);
            dottedH(static_cast<float>(h));
        }

        if (texId)
            dl->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(texId)),
                         ImVec2(p0.x + stripPx * scale, p0.y),
                         ImVec2(p0.x + (stripPx + w) * scale, p1.y));
    };

    if (showingHistory) {
        // A stored page: one sheet, on its own.
        if (tex_ && texW_ > 0) {
            const int   dpi    = iw.dpi();
            const float totalW = texW_ + 1.0f * dpi;
            const float avail  = ImGui::GetContentRegionAvail().x;
            pinchZoom(std::max(0.05f, avail / totalW));
            const float scale  = (zoomMode_ == 0)
                               ? std::max(0.05f, avail / totalW)
                               : kZooms[zoomMode_ - 1];
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            drawSheet(p0, texW_, texH_, dpi, scale, tex_);
            ImGui::Dummy(ImVec2(totalW * scale, texH_ * scale));
        } else {
            ImGui::TextDisabled("(no page)");
        }
    } else {
        // ── The fanfold: every sheet on the stack, then the one in the
        // printer, joined top to bottom as the paper is. The scrollbar on
        // the right pulls the earlier pages back into view — until
        // 2026-11-18 the panel showed ONE sheet and the bar only moved
        // within it. Only the sheets in view hold a texture (a 32-sheet
        // stack at 288 dpi would be a gigabyte of them).
        const int   dpi     = iw.dpi();
        const float stripPx = 0.5f * dpi;
        const ImageWriter::Page& live = iw.currentPage();
        const float fitW  = std::max(1.0f, live.w + 2.0f * stripPx);
        const float avail = ImGui::GetContentRegionAvail().x;
        const float viewH = ImGui::GetWindowHeight();
        pinchZoom(std::max(0.05f, avail / fitW));
        const float scale = (zoomMode_ == 0)
                          ? std::max(0.05f, avail / fitW)
                          : kZooms[zoomMode_ - 1];

        // The user took the paper in hand: wheel, or the scrollbar itself.
        const ImGuiIO& io = ImGui::GetIO();
        const ImVec2 wPos = ImGui::GetWindowPos();
        const ImVec2 wSize = ImGui::GetWindowSize();
        const bool hovered = ImGui::IsWindowHovered(
            ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        const bool onBar = io.MousePos.x >= wPos.x + wSize.x - ImGui::GetStyle().ScrollbarSize &&
                           io.MousePos.x <  wPos.x + wSize.x &&
                           io.MousePos.y >= wPos.y && io.MousePos.y < wPos.y + wSize.y;
        const bool userScrolled =
            (hovered && io.MouseWheel != 0.0f && !io.KeyCtrl) ||
            (onBar && ImGui::IsMouseDown(ImGuiMouseButton_Left));
        if (userScrolled) { follow_ = false; scrollToShown_ = false; }

        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        const int frame = ImGui::GetFrameCount();
        std::vector<float> tops(static_cast<size_t>(sel.nTotal) + 1, 0.0f);
        const ImageWriter::PaperView pv = iw.paperView();
        const int liveIdx = sel.nTotal - 1;
        for (int i = 0; i < sel.nTotal; ++i) {
            const bool done = i < static_cast<int>(sel.nDone);
            const bool above = !done && i < liveIdx;     // the attached sheet
            const ImageWriter::Page& pg = sheetAt(sel, i);
            const float w = (pg.w + 2.0f * stripPx) * scale;
            const float h = pg.h * scale;
            tops[static_cast<size_t>(i)] = ImGui::GetCursorPosY();
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            if (i == liveIdx && pv.noPaper) {
                // Past the end of the paper: the bare platen.
                ImDrawList* dl = ImGui::GetWindowDrawList();
                dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(40, 40, 44, 255));
                dl->AddText(ImVec2(p0.x + 12.0f, p0.y + 12.0f), IM_COL32(230, 140, 60, 255),
                            "No paper in the printer: Load paper, then Select");
            } else if (pg.w > 0 && pg.h > 0 &&
                ImGui::IsRectVisible(p0, ImVec2(p0.x + w, p0.y + h))) {
                const int key = done ? static_cast<int>(pg.serial & 0x3FFFFFFFu)
                              : above ? -3 : -1;
                drawSheet(p0, pg.w, pg.h, dpi, scale,
                          sheetTexture(pg, key, iw.revision(), frame));
                // The sheets still in the printer: where each form begins
                // (blue, dashed) and the print head (red, in the margin).
                if (i == liveIdx || above)
                    drawFormMarks(p0, w, scale * dpi, pv, above ? -pv.sheetH : 0.0,
                                  i == liveIdx);
            }
            ImGui::Dummy(ImVec2(w, h));
        }
        tops[static_cast<size_t>(sel.nTotal)] = ImGui::GetCursorPosY();
        ImGui::PopStyleVar();
        trimSheetTextures(frame);

        if (follow_ || scrollToShown_) {
            // Follow keeps the print head in view on the sheet in the
            // printer (the paper climbs as it prints); a sheet picked with
            // the arrows comes to the top.
            const size_t f = static_cast<size_t>(sel.shown);
            float target = tops[f];
            if (follow_ && sel.shown == sel.nTotal - 1) {
                const float head = static_cast<float>(iw.status().headY) * dpi * scale;
                target = std::max(tops[f], tops[f] + head - viewH * 0.6f);
            }
            ImGui::SetScrollY(target);
            scrollToShown_ = false;
        } else {
            // Not following: the sheet named above ("Sheet n / N", Save
            // sheet) is the one the view is on.
            const float probe = ImGui::GetScrollY() + viewH * 0.4f;
            int on = sel.nTotal - 1;
            for (int i = 0; i < sel.nTotal; ++i)
                if (probe < tops[static_cast<size_t>(i) + 1]) { on = i; break; }
            viewPage_ = (on >= sel.nTotal - 1) ? -1 : on;
        }
    }
    ImGui::EndChild();

    ImGui::End();
}

} // namespace pom2

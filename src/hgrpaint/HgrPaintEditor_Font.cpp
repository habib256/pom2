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

// HgrPaintEditor_Font.cpp — the Text tool's font: the list (built-in, the
// machine's characters, the recent fonts, the host's own, a file, the
// system's fonts searched by name), its settings, a sample line, the
// Characters grid, and reading a font file. The fonts are PaintFont.h's;
// where they are found, and how a choice is remembered, FontLibrary.h's.
//
// Portable (shared with POM1): ImGui and the host seam only.

#include "HgrPaintEditor.h"
#include "FontLibrary.h"
#include "HgrConvert.h"          // decodeImageFile (a sheet of characters)
#include "PaintFont.h"
#include "TrueTypeFace.h"
#include "PaintLayout.h"
#include "TextToolPolicy.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using hgrpaint::FontSettings;
using hgrpaint::FontSource;
using hgrpaint::PaintFont;
using hgrpaint::layout::Flow;
using hgrpaint::layout::buttonWidth;

namespace {

constexpr const char* kSampleText = "AaBb 123";
constexpr const char* kSearchPopup = "System fonts##fontsearch";
constexpr const char* kCharsPopup = "Characters##fontchars";
constexpr std::uintmax_t kMaxSampleBytes = 8u * 1024u * 1024u;   // the search's sample: cheap or none
constexpr int kLightThreshold = 40, kBoldThreshold = 16;          // the Weight presets

// A font file, read whole and checked: what loadTextFont adopts, and what
// the search's sample is drawn from.
struct FileFont {
    enum class Kind { TrueType, Bdf, Sheet } kind = Kind::TrueType;
    std::shared_ptr<const hgrpaint::TrueTypeFace> face;
    PaintFont bdf;
    std::string note;   // said under the list, the font loaded all the same
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
    hgrpaint::SheetLayout guess;
};

bool readFontFile(const std::string& path, FileFont& out, std::string& err,
                  std::uintmax_t maxBytes)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path file = pom2::fsPath(path);
    if (!fs::exists(file, ec)) { err = "not found: " + path; return false; }
    const auto size = fs::file_size(file, ec);
    if (ec) { err = "cannot open " + path; return false; }
    if (size > maxBytes) {
        err = size > PaintFont::kMaxFileBytes ? "larger than 32 MiB" : "too large for a sample";
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    if (!in && bytes.empty()) { err = "cannot read " + path; return false; }

    const auto starts = [&](const char* sig, size_t n) {
        return bytes.size() >= n && std::memcmp(bytes.data(), sig, n) == 0;
    };
    std::string ext = pom2::utf8(file.extension());
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    const bool picture = starts("\x89PNG", 4) || starts("BM", 2) || starts("GIF8", 4) ||
                         starts("\xFF\xD8", 2) || ext == ".tga";
    if (picture) {
        FileFont f;
        f.kind = FileFont::Kind::Sheet;
        if (!hgrpaint::decodeImageFile(path, f.w, f.h, f.rgba, err)) return false;
        f.guess = hgrpaint::guessSheetLayout(f.w, f.h);
        PaintFont probe;
        if (!PaintFont::fromSheet(f.rgba, f.w, f.h, f.guess, probe, err)) return false;
        out = std::move(f);
    } else if (starts("STARTFONT", 9)) {
        FileFont f;
        f.kind = FileFont::Kind::Bdf;
        if (!PaintFont::fromBdf(std::string(bytes.begin(), bytes.end()), f.bdf, err, &f.note)) return false;
        out = std::move(f);
    } else {
        auto face = PaintFont::parseTrueType(std::move(bytes), err);
        if (!face) return false;
        FileFont f;
        f.kind = FileFont::Kind::TrueType;
        f.face = std::move(face);
        out = std::move(f);
    }
    return true;
}

// Lit points as rectangles, one per run in a row, at `scale` screen pixels a
// point from `at`; at most `maxRuns` of them.
void drawRuns(ImDrawList* dl, const std::vector<uint8_t>& lit, int w, int h, ImVec2 at,
              float scale, ImU32 col, int maxRuns = 4000)
{
    int runs = 0;
    for (int y = 0; y < h && runs < maxRuns; ++y) {
        const uint8_t* row = &lit[static_cast<size_t>(y) * static_cast<size_t>(w)];
        for (int x = 0; x < w && runs < maxRuns;) {
            if (!row[x]) { ++x; continue; }
            int e = x;
            while (e < w && row[e]) ++e;
            dl->AddRectFilled(ImVec2(at.x + static_cast<float>(x) * scale,
                                     at.y + static_cast<float>(y) * scale),
                              ImVec2(at.x + static_cast<float>(e) * scale,
                                     at.y + static_cast<float>(y + 1) * scale), col);
            ++runs;
            x = e;
        }
    }
}

// A scale that keeps points square and, from one up, whole.
float pointScale(float avail, int size)
{
    if (size <= 0) return 1.0f;
    const float s = avail / static_cast<float>(size);
    return s >= 1.0f ? std::floor(s) : s;
}

// `text` in font `f`, on one line, fitted to maxW x maxH at the cursor.
void drawFontLine(const PaintFont& f, const char* text, float maxW, float maxH)
{
    constexpr int kLong = 4096;
    const int lineH = std::max(1, std::min(f.lineHeight(), 400));
    std::vector<std::pair<int, int>> pts;
    int right = 0;
    hgrpaint::layoutText(f, text, 0, 0, 0, kLong, lineH, [&](int x, int y) {
        pts.emplace_back(x, y);
        right = std::max(right, x + 1);
    });
    const float lineH1 = ImGui::GetTextLineHeight();
    if (right <= 0) { ImGui::Dummy(ImVec2(std::max(1.0f, maxW), lineH1)); return; }
    std::vector<uint8_t> lit(static_cast<size_t>(right) * static_cast<size_t>(lineH), 0);
    for (const auto& [x, y] : pts) lit[static_cast<size_t>(y) * static_cast<size_t>(right) + static_cast<size_t>(x)] = 1;
    const float scale = std::min({pointScale(maxW, right), pointScale(maxH, lineH), 4.0f});
    const ImVec2 at = ImGui::GetCursorScreenPos();
    drawRuns(ImGui::GetWindowDrawList(), lit, right, lineH, at, scale,
             ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::Dummy(ImVec2(std::max(1.0f, static_cast<float>(right) * scale),
                        std::max(1.0f, static_cast<float>(lineH) * scale)));
}

// One glyph in a cell, at the font's `scale` and on its line: a comma stays
// small beside a capital. Centred on its advance; what overflows is clipped.
void drawGlyphIn(ImDrawList* dl, const hgrpaint::FontGlyph& g, ImVec2 min, float cell,
                 int lineH, float scale, ImU32 col)
{
    if (g.w <= 0 || g.h <= 0) return;
    const float adv = static_cast<float>(std::max(g.advance, g.x + g.w));
    const ImVec2 pen(min.x + (cell - adv * scale) * 0.5f,
                     min.y + (cell - static_cast<float>(lineH) * scale) * 0.5f);
    const ImVec2 at(pen.x + static_cast<float>(g.x) * scale, pen.y + static_cast<float>(g.y) * scale);
    dl->PushClipRect(min, ImVec2(min.x + cell, min.y + cell), true);
    drawRuns(dl, g.px, g.w, g.h, at, scale, col, 600);
    dl->PopClipRect();
}

std::string fileNameOf(const std::string& path)
{
    return pom2::utf8(pom2::fsPath(path).filename());
}

// Two spellings of one file (a relative resource path, an absolute one).
bool samePath(const std::string& a, const std::string& b)
{
    if (a == b) return true;
    if (a.empty() || b.empty()) return false;
    std::error_code ea, eb;   // either failing: not proven the same file
    const auto ca = std::filesystem::weakly_canonical(pom2::fsPath(a), ea);
    const auto cb = std::filesystem::weakly_canonical(pom2::fsPath(b), eb);
    return !ea && !eb && ca == cb;
}

bool fileThere(const std::string& path)
{
    std::error_code ec;
    return !path.empty() && std::filesystem::is_regular_file(pom2::fsPath(path), ec);
}

} // namespace

// ── Reading, choosing, remembering ────────────────────────────────────────

bool hgrpaint::HgrPaintEditor::loadTextFont(const std::string& path, std::string& err)
{
    FileFont f;
    // Nothing of the current font changes until the new one is whole.
    if (!readFontFile(path, f, err, PaintFont::kMaxFileBytes)) return false;
    switch (f.kind) {
    case FileFont::Kind::Sheet:
        fontPicture.w = f.w; fontPicture.h = f.h; fontPicture.rgba = std::move(f.rgba);
        fontSheet = f.guess;
        fontKind = FontKind::Sheet;
        break;
    case FileFont::Kind::Bdf:
        loadedFont = std::move(f.bdf);
        fontKind = FontKind::Bdf;
        break;
    case FileFont::Kind::TrueType:
        fontFace = std::move(f.face);
        fontKind = FontKind::TrueType;
        break;
    }
    if (fontKind != FontKind::Sheet)    fontPicture = {};
    if (fontKind != FontKind::TrueType) fontFace.reset();
    if (fontKind != FontKind::Bdf)      loadedFont = PaintFont();
    textFontPath = path;
    textFontName = fileNameOf(path);
    fontPending = false;
    fontChoice = FontSource::File;
    fontError = f.note.empty() ? std::string() : textFontName + ": " + f.note;
    applyTextFont();
    rememberFont();
    return true;
}

int64_t hgrpaint::HgrPaintEditor::singleTextMark() const
{
    const std::string text(textBuf);
    size_t index = 0;
    const auto cp = text.empty() ? 0u : nextCodePoint(text, index);
    return cp && index == text.size() ? textFont.resolvedCodePoint(cp) : -1;
}

bool hgrpaint::HgrPaintEditor::fitTextToPage(uint32_t mark)
{
    int lo = PaintFont::kMinPx, hi = PaintFont::kMaxPx;
    bool found = false;
    while (lo <= hi) {
        const int size = (lo + hi) / 2;
        const auto glyph = fontFace->render(mark, size, fontThreshold,
                                            logicalW(), kHiresHeight);
        if (!glyph.w || !glyph.h) {
            hi = size - 1;
            continue;
        }
        lo = size + 1;
        if (std::find(glyph.px.begin(), glyph.px.end(), 1) == glyph.px.end()) continue;
        fontPx = size;
        textX = textHomeX = (logicalW() - glyph.w) / 2 - glyph.x;
        textY = (kHiresHeight - glyph.h) / 2 - glyph.y;
        textPlaced = found = true;
    }
    if (!found) {
        status = "No visible glyph to fit";
        return false;
    }
    applyTextFont();
    fittedText_ = textBuf;
    return true;
}

void hgrpaint::HgrPaintEditor::applyTextFont()
{
    fittedText_.clear();
    switch (fontChoice) {
    case FontSource::AppleII:
        textFont = appleFont;
        return;
    case FontSource::File: {
        std::string err;
        switch (fontKind) {
        case FontKind::TrueType:
            textFont = PaintFont::fromTrueType(fontFace, fontPx, fontThreshold);
            if (fontPx > 128)
                fontPreview = PaintFont::fromTrueType(fontFace, 128, fontThreshold);
            return;
        case FontKind::Bdf:
            textFont = loadedFont;
            return;
        case FontKind::Sheet:
            // A cell that does not fit keeps the last one that did.
            if (!PaintFont::fromSheet(fontPicture.rgba, fontPicture.w, fontPicture.h,
                                      fontSheet, textFont, err))
                fontError = "This cell size: " + err;
            else if (fontError.rfind("This cell size: ", 0) == 0)
                fontError.clear();
            return;
        case FontKind::None:
            break;
        }
        break;
    }
    case FontSource::Builtin:
        break;
    }
    textFont = PaintFont::builtin();
}

FontSettings hgrpaint::HgrPaintEditor::currentFontSettings() const
{
    FontSettings f;
    f.source = fontChoice;
    f.px = fontPx;
    f.threshold = fontThreshold;
    f.sheet = fontSheet;
    if (fontChoice == FontSource::File) f.path = textFontPath;
    return f;
}

void hgrpaint::HgrPaintEditor::rememberFont()
{
    if (fontChoice == FontSource::File && !fontPending) pushRecentFont(recentFonts, currentFontSettings());
}

bool hgrpaint::HgrPaintEditor::buildAppleFont(std::string& err)
{
    IHgrPaintHost::CharSetGlyphs g;
    if (!host || host->characterSets().empty() || !host->characterSetGlyphs(0, false, g)) {
        err = "The machine's characters could not be read.";
        return false;
    }
    appleFont = PaintFont::fromAppleCharset(g.rows, g.lowercase);
    return true;
}

bool hgrpaint::HgrPaintEditor::chooseFont(const FontSettings& f)
{
    fontError.clear();
    switch (f.source) {
    case FontSource::Builtin:
        fontChoice = FontSource::Builtin;
        fontPending = false;
        applyTextFont();
        return true;
    case FontSource::AppleII: {
        std::string err;
        if (!buildAppleFont(err)) { fontError = err; return false; }
        fontChoice = FontSource::AppleII;
        fontPending = false;
        applyTextFont();
        return true;
    }
    case FontSource::File:
        break;
    }
    const std::string name = fileNameOf(f.path);
    if (!fileThere(f.path)) {
        // A recent font whose file has gone: out of the list, and said so.
        dropRecentFont(recentFonts, f.path);
        fontError = name + " was not found (moved or deleted?): removed from the recent fonts.";
        return false;
    }
    std::string err;
    if (!loadTextFont(f.path, err)) {
        fontError = name + ": " + err;
        status = "Font not loaded: " + err;
        return false;
    }
    fontPx = f.px;
    fontThreshold = f.threshold;
    if (fontKind == FontKind::Sheet) fontSheet = f.sheet;
    applyTextFont();
    rememberFont();
    status = "Font: " + name;
    return true;
}

bool hgrpaint::HgrPaintEditor::chooseFontFile(const std::string& path)
{
    // A font used before comes back with its settings.
    for (const FontSettings& r : recentFonts)
        if (r.path == path) {
            const FontSettings again = r;   // chooseFont reorders the list
            return chooseFont(again);
        }
    std::string err;
    const std::string name = fileNameOf(path);
    if (!loadTextFont(path, err)) {
        fontError = name + ": " + err;
        status = "Font not loaded: " + err;
        return false;
    }
    status = "Font: " + name;
    return true;
}

bool hgrpaint::HgrPaintEditor::offerFontFile(const std::string& path)
{
    if (tool != Tool::Text) { prevTool = tool; tool = Tool::Text; }
    return chooseFontFile(path);
}

bool hgrpaint::HgrPaintEditor::takesFontPictureDrop(bool atPointer, float x, float y) const
{
    if (lastFrame_ != ImGui::GetFrameCount() || tool != Tool::Text) return false;
    return atPointer ? (x >= winX0_ && x < winX1_ && y >= winY0_ && y < winY1_) : winFocused_;
}

// The font of the last session, read at the tool's first use. A file that has
// gone is said ONCE, under the list, and forgotten (issue #28).
void hgrpaint::HgrPaintEditor::resolvePendingFont()
{
    if (!fontPending) return;
    fontPending = false;
    if (fontChoice == FontSource::AppleII) {
        std::string err;
        if (!buildAppleFont(err)) {
            fontChoice = FontSource::Builtin;
            fontError = err + " Back to the built-in font.";
        }
        applyTextFont();
        return;
    }
    if (fontChoice != FontSource::File) { applyTextFont(); return; }
    const FontSettings want = currentFontSettings();
    const std::string name = textFontName;
    std::string err;
    const bool there = fileThere(textFontPath);
    if (!there || !loadTextFont(textFontPath, err)) {
        fontError = there ? "The font " + name + " could not be read (" + err +
                                "): back to the built-in font."
                          : "The font " + name + " was not found (moved or deleted?): "
                                "back to the built-in font.";
        textFontPath.clear();
        textFontName.clear();
        fontChoice = FontSource::Builtin;
        fontKind = FontKind::None;
        applyTextFont();
        return;
    }
    fontPx = want.px;
    fontThreshold = want.threshold;
    if (fontKind == FontKind::Sheet) fontSheet = want.sheet;
    applyTextFont();
    rememberFont();
}

std::string hgrpaint::HgrPaintEditor::textFontSession() const
{
    return formatFontSettings(currentFontSettings());
}

void hgrpaint::HgrPaintEditor::restoreTextFont(const std::string& saved)
{
    FontSettings f;
    if (!parseFontSettings(saved, f)) return;
    fontPx = f.px;
    fontThreshold = f.threshold;
    fontSheet = f.sheet;
    if (f.source == FontSource::Builtin) {
        // A settings string in the 2026-12-03 format keeps a file loaded beside the
        // built-in font: it goes to the recent ones.
        if (!f.path.empty() && recentFonts.size() < kMaxRecentFonts &&
            std::none_of(recentFonts.begin(), recentFonts.end(),
                         [&](const FontSettings& r) { return r.path == f.path; })) {
            FontSettings r = f;
            r.source = FontSource::File;
            recentFonts.push_back(r);
        }
        fontChoice = FontSource::Builtin;
        return;
    }
    fontChoice = f.source;
    if (f.source == FontSource::File) {
        textFontPath = f.path;
        textFontName = fileNameOf(f.path);
    }
    fontPending = true;
}

// ── The panel ─────────────────────────────────────────────────────────────

void hgrpaint::HgrPaintEditor::renderFontOptions()
{
    resolvePendingFont();
    renderFontList();

    const float full = ImGui::GetContentRegionAvail().x;
    // One line in the font as it is set, so a choice shows before a stamp.
    drawFontLine(previewFont(), kSampleText, full, ImGui::GetFrameHeight() * 1.6f);
    if (!fontError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(240, 140, 110, 255));
        ImGui::TextWrapped("%s", fontError.c_str());
        ImGui::PopStyleColor();
    }

    Flow row;
    row.next(buttonWidth("Load font..."));
    if (ImGui::Button("Load font...")) { fontError.clear(); openFileBrowser(false, kFontFile); }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A TrueType font (TTF, TTC, or an OTF with TrueType outlines),\n"
                          "a BDF bitmap font, or a picture (PNG, BMP, GIF) holding a\n"
                          "grid of characters. You can also drop one on the window.");
#ifndef __EMSCRIPTEN__
    row.next(buttonWidth("System fonts..."));
    if (ImGui::Button("System fonts...")) { fontError.clear(); openFontSearch = true; }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Search the fonts installed on this computer by name.");
#endif
    row.next(buttonWidth("Characters..."));
    if (ImGui::Button("Characters...")) openFontChars = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("What this font holds: click a character to add it to the text.");

    renderFontControls();

    if (openFontSearch) { ImGui::OpenPopup(kSearchPopup); openFontSearch = false; }
    if (openFontChars)  { ImGui::OpenPopup(kCharsPopup);  openFontChars = false; }
    renderFontSearchPopup();
    renderFontCharsPopup();
}

void hgrpaint::HgrPaintEditor::renderFontList()
{
    const float full = ImGui::GetContentRegionAvail().x;
    ImGui::TextDisabled("Font");
    const std::string current = fontChoice == FontSource::Builtin ? std::string("Built-in 8x8")
                              : fontChoice == FontSource::AppleII ? std::string("Apple II characters")
                              : textFontName;
    bool wantLoad = false, wantSearch = false;
    const FontSettings* pick = nullptr;
    FontSettings picked;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##font", layout::elideMiddle(current,
                              full - ImGui::GetFrameHeight() * 1.5f).c_str(),
                          ImGuiComboFlags_HeightLarge)) {
        if (ImGui::IsWindowAppearing()) {
            // Looked at when the list opens, not every frame.
            recentFound.clear();
            for (const FontSettings& r : recentFonts) recentFound.push_back(fileThere(r.path) ? 1 : 0);
            appleCharsOffered = host && !host->characterSets().empty();
            bundledFonts_ = host ? host->bundledFonts() : std::vector<IHgrPaintHost::BundledFont>{};
        }
        // The list may be wider than the panel's combo (it grows to its
        // names, up to this): a file name is elided past it, whole in a tooltip.
        const float w = ImGui::GetFontSize() * 20.0f;
        if (ImGui::Selectable("Built-in 8x8", fontChoice == FontSource::Builtin)) {
            picked.source = FontSource::Builtin; pick = &picked;
        }
        if (appleCharsOffered) {
            if (ImGui::Selectable("Apple II characters", fontChoice == FontSource::AppleII)) {
                picked.source = FontSource::AppleII; pick = &picked;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The running machine's own character generator, 7 x 8.");
        }
        const auto isBundled = [&](const std::string& path) {
            return std::any_of(bundledFonts_.begin(), bundledFonts_.end(),
                               [&](const IHgrPaintHost::BundledFont& b) { return samePath(b.path, path); });
        };
        bool header = false;
        for (size_t i = 0; i < recentFonts.size(); ++i) {
            const FontSettings& r = recentFonts[i];
            if (isBundled(r.path)) continue;          // listed below, once
            if (!header) { ImGui::SeparatorText("Recent"); header = true; }
            const bool found = i >= recentFound.size() || recentFound[i];
            const std::string label = fileNameOf(r.path) + (found ? "" : " (not found)");
            ImGui::PushID(static_cast<int>(i));
            if (!found) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            const bool chosen = fontChoice == FontSource::File && r.path == textFontPath;
            if (ImGui::Selectable(layout::elideMiddle(label, w).c_str(), chosen)) {
                picked = r; pick = &picked;
            }
            if (!found) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s%s", r.path.c_str(),
                                  found ? "" : "\nNot found: choosing it removes it from the list.");
            ImGui::PopID();
        }
        if (!bundledFonts_.empty()) {
            ImGui::SeparatorText("With POM2");
            for (const IHgrPaintHost::BundledFont& b : bundledFonts_) {
                const bool chosen = fontChoice == FontSource::File && samePath(b.path, textFontPath);
                if (ImGui::Selectable(layout::elideMiddle(b.name, w).c_str(), chosen)) {
                    picked = FontSettings{};
                    picked.source = FontSource::File;
                    picked.path = b.path;
                    picked.px = fontPx;
                    picked.threshold = fontThreshold;
                    for (const FontSettings& r : recentFonts) if (samePath(r.path, b.path)) picked = r;
                    pick = &picked;
                }
            }
        }
        ImGui::Separator();
        if (ImGui::Selectable("Load font file...")) wantLoad = true;
#ifndef __EMSCRIPTEN__
        if (ImGui::Selectable("System fonts...")) wantSearch = true;
#endif
        ImGui::EndCombo();
    }
    if (pick) (void)chooseFont(*pick);
    if (wantLoad) { fontError.clear(); openFileBrowser(false, kFontFile); }
    if (wantSearch) { fontError.clear(); openFontSearch = true; }
}

void hgrpaint::HgrPaintEditor::renderFontControls()
{
    if (fontChoice != FontSource::File) return;
    bool changed = false;
    if (fontKind == FontKind::TrueType) {
        ImGui::TextDisabled("Size");
        {
            Flow presets;
            for (int n : {8, 12, 16, 24, 32}) {
                char label[16];
                std::snprintf(label, sizeof label, "%d##px%d", n, n);
                presets.next(buttonWidth(std::to_string(n).c_str()));
                if (ImGui::Button(label)) { fontPx = n; changed = true; }
                if (ImGui::IsItemHovered()) {
                    // Measured, not guessed: the capital as this size draws it.
                    const PaintFont probe = PaintFont::fromTrueType(fontFace, n, fontThreshold);
                    const FontGlyph* h = probe.glyph('H');
                    ImGui::SetTooltip("Size %d: capitals %d points high on the page", n,
                                      h ? h->h : 0);
                }
            }
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        changed |= ImGui::DragInt("##fontpx", &fontPx, 1.0f, PaintFont::kMinPx, PaintFont::kMaxPx,
                                  "%d px", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Drag or Ctrl-click to type a size. Fit to page scales a single glyph.");
        // Fit the ink of one character, including its bearings. An em can
        // be much taller than the glyph and put its baseline off the page.
        const auto mark = singleTextMark();
        if (fontFace && mark >= 0 && textToolUsable() && ImGui::Button("Fit to page")) {
            if (fitTextToPage(static_cast<uint32_t>(mark))) {
                focusTextInput = true;
                rememberFont();
                changed = false;
            }
        }
        ImGui::TextDisabled("Weight");
        {
            Flow presets;
            const std::pair<const char*, int> weights[] = {
                {"Light", kLightThreshold}, {"Regular", PaintFont::kDefaultThreshold},
                {"Bold", kBoldThreshold}};
            for (const auto& [name, threshold] : weights) {
                presets.next(buttonWidth(name));
                if (ImGui::Button(name)) { fontThreshold = threshold; changed = true; }
            }
        }
        // Shown as weight: a lower threshold lights more points.
        int weight = PaintFont::kCoverage + 1 - fontThreshold;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::SliderInt("##fontweight", &weight, 1, PaintFont::kCoverage, "%d",
                             ImGuiSliderFlags_AlwaysClamp)) {
            fontThreshold = PaintFont::kCoverage + 1 - weight;
            changed = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("How much of a point the letter must cover to light it.\n"
                              "Raise it when thin strokes break up.");
    } else if (fontKind == FontKind::Sheet) {
        ImGui::TextDisabled("%d x %d picture", fontPicture.w, fontPicture.h);
        ImGui::TextDisabled("Cell width");
        ImGui::SetNextItemWidth(-FLT_MIN);
        changed |= ImGui::DragInt("##cellw", &fontSheet.cellW, 0.1f, 1, 128, "%d",
                                  ImGuiSliderFlags_AlwaysClamp);
        ImGui::TextDisabled("Cell height");
        ImGui::SetNextItemWidth(-FLT_MIN);
        changed |= ImGui::DragInt("##cellh", &fontSheet.cellH, 0.1f, 1, 128, "%d",
                                  ImGuiSliderFlags_AlwaysClamp);
        ImGui::TextDisabled("First character");
        // Shown as `65 'A'`: the code, and the character it stands for.
        char fmt[32];
        std::string ch;
        const uint32_t cp = sheetCodePoint(fontSheet.firstCode, fontSheet.codePage);
        if (cp == '%')
            std::snprintf(fmt, sizeof fmt, "%%d '%%%%'");
        else if (texttool::appendTypedUtf8(ch, cp, 8))
            std::snprintf(fmt, sizeof fmt, "%%d '%s'", ch.c_str());
        else
            std::snprintf(fmt, sizeof fmt, "%%d");
        ImGui::SetNextItemWidth(-FLT_MIN);
        changed |= ImGui::DragInt("##fontfirst", &fontSheet.firstCode, 0.2f, 0, 255, fmt,
                                  ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The code of the top-left character: 32 = space, 65 = A");
        ImGui::TextDisabled("Code page");
        const char* const pages[] = {"Latin-1", "CP437 (PC)"};
        int page = static_cast<int>(fontSheet.codePage);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##codepage", &page, pages, 2)) {
            fontSheet.codePage = static_cast<SheetCodePage>(page);
            changed = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("What the codes above 127 are: Latin-1 (accented letters at\n"
                              "their Unicode place) or the IBM PC's code page 437, the\n"
                              "built-in font's (box drawing, Greek, accented letters).");
        changed |= ImGui::Checkbox("Invert", &fontSheet.invert);
        changed |= ImGui::Checkbox("Proportional", &fontSheet.proportional);
    } else if (fontKind == FontKind::Bdf) {
        ImGui::TextDisabled("A bitmap font: drawn at its own size.");
    }
    if (changed) { applyTextFont(); rememberFont(); }
}

// ── System fonts... ───────────────────────────────────────────────────────

int hgrpaint::HgrPaintEditor::fontSearchCallback(ImGuiInputTextCallbackData* d)
{
    auto* fs = static_cast<FontSearch*>(d->UserData);
    if (!fs) return 0;
    if (d->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        fs->sel += d->EventKey == ImGuiKey_UpArrow ? -1 : 1;
        fs->moved = true;
    } else if (d->EventFlag == ImGuiInputTextFlags_CallbackAlways && fs->toEnd) {
        // Refocused: ImGui would select the query, and the next letter replace it.
        d->CursorPos = d->SelectionStart = d->SelectionEnd = d->BufTextLen;
        fs->toEnd = false;
    }
    return 0;
}

void hgrpaint::HgrPaintEditor::renderFontSearchPopup()
{
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    // A popup sizes itself to what it holds (AlwaysAutoResize): the list is
    // given its size, from the screen's, so the whole fits on the screen.
    if (!ImGui::BeginPopup(kSearchPopup)) return;
    fontPopupShown_ = true;
    FontSearch& fs = fontSearch;
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec2 box = layout::dialogSize(30.0f, 26.0f, 0.85f);
    const float wrap = box.x - 2.0f * st.WindowPadding.x;
    if (ImGui::IsWindowAppearing()) {
        // File names only, once a time the popup opens: no font is opened
        // to read its name (hundreds of files on the UI thread).
        bool truncated = false;
        fs.all = scanFontFolders(hostFontFolders(), &truncated);
        fs.truncated = truncated;
        fs.outline.assign(fs.all.size(), 0);
        fs.query[0] = '\0';
        fs.lastQuery = "\x01";       // filter on the first frame
        fs.sel = 0;
        fs.sampleFor = -1;
        fs.sampleOk = false;
        fs.refocus = true;
        fs.toEnd = false;
    }
    char head[96];
    if (fs.all.empty())
        std::snprintf(head, sizeof head, "No font file found in this computer's font folders.");
    else
        std::snprintf(head, sizeof head, "%d font files%s. Type part of a name:",
                      static_cast<int>(fs.all.size()), fs.truncated ? " (the first ones)" : "");
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
    ImGui::TextDisabled("%s", head);
    ImGui::PopTextWrapPos();

    if (fs.refocus) { ImGui::SetKeyboardFocusHere(); fs.refocus = false; }
    ImGui::SetNextItemWidth(wrap);
    bool load = ImGui::InputTextWithHint("##fontq", "Search, e.g. mono bold", fs.query,
                                         sizeof fs.query,
                                         ImGuiInputTextFlags_EnterReturnsTrue |
                                         ImGuiInputTextFlags_CallbackHistory |
                                         ImGuiInputTextFlags_CallbackAlways,
                                         &HgrPaintEditor::fontSearchCallback, &fs);
    const bool queryActive = ImGui::IsItemActive();
    // Typed after a click in the list: the letters join the query, and the
    // field takes the keys back.
    ImGuiIO& io = ImGui::GetIO();
    if (!queryActive && io.InputQueueCharacters.Size > 0) {
        std::string q(fs.query);
        for (const ImWchar c : io.InputQueueCharacters)
            (void)texttool::appendTypedUtf8(q, static_cast<uint32_t>(c), sizeof fs.query - 1);
        io.InputQueueCharacters.resize(0);
        std::snprintf(fs.query, sizeof fs.query, "%s", q.c_str());
        fs.refocus = fs.toEnd = true;
    }
    if (fs.lastQuery != fs.query) {
        fs.shown = filterFontEntries(fs.all, fs.query);
        fs.lastQuery = fs.query;
        fs.sel = 0;
        fs.moved = true;
    }
    if (!queryActive) {
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))   { --fs.sel; fs.moved = true; }
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) { ++fs.sel; fs.moved = true; }
        if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))
            load = true;
    }
    const int count = static_cast<int>(fs.shown.size());
    fs.sel = count ? std::clamp(fs.sel, 0, count - 1) : 0;
    int loadAt = fs.sel;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }

    // The sample of the selected font, and the last error, under the list.
    const float sampleH = ImGui::GetFrameHeight() * 1.6f;
    const float errorH = fontError.empty() ? 0.0f
        : ImGui::CalcTextSize(fontError.c_str(), nullptr, false, wrap).y + st.ItemSpacing.y;
    const float listH = std::max(ImGui::GetFrameHeight() * 4.0f,
        box.y - 2.0f * st.WindowPadding.y - 2.0f * ImGui::GetTextLineHeightWithSpacing() -
        ImGui::GetFrameHeightWithSpacing() - sampleH - errorH - st.ItemSpacing.y * 3.0f);
    ImGui::BeginChild("##fontlist", ImVec2(wrap, listH), ImGuiChildFlags_Borders);
    if (count == 0)
        ImGui::TextDisabled("%s", fs.all.empty() ? "Nothing to show." : "No font name has all these words.");
    const char* const kinds[2] = {"System", "Your fonts"};
    const float kindW = ImGui::CalcTextSize(kinds[1]).x;
    ImGuiListClipper clipper;
    clipper.Begin(count);
    if (fs.moved && count) clipper.IncludeItemByIndex(fs.sel);
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const int e = fs.shown[static_cast<size_t>(i)];
            const FontFileEntry& entry = fs.all[static_cast<size_t>(e)];
            // Read 4 bytes for a row on screen, once: a CFF font is marked.
            uint8_t& state = fs.outline[static_cast<size_t>(e)];
            if (state == 0) state = static_cast<uint8_t>(1 + static_cast<int>(peekFontOutline(entry.path)));
            const bool cff = state == 1 + static_cast<int>(FontOutline::PostScript);
            ImGui::PushID(e);
            if (cff) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            const float rowRight = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            const float nameW = std::max(ImGui::GetFontSize() * 4.0f,
                                         ImGui::GetContentRegionAvail().x - kindW - st.ItemSpacing.x * 2.0f);
            const std::string name = layout::elideMiddle(entry.display, nameW);
            if (ImGui::Selectable(name.c_str(), i == fs.sel, ImGuiSelectableFlags_AllowDoubleClick)) {
                fs.sel = i;
                loadAt = i;
                load = true;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s%s", cff ? "PostScript outlines: not read\n" : "", entry.path.c_str());
            const char* kind = kinds[entry.user ? 1 : 0];
            ImGui::SameLine(rowRight - ImGui::CalcTextSize(kind).x);
            ImGui::TextDisabled("%s", kind);
            if (cff) ImGui::PopStyleColor();
            if (i == fs.sel && fs.moved) ImGui::SetScrollHereY();
            ImGui::PopID();
        }
    }
    fs.moved = false;
    ImGui::EndChild();

    // The sample: read when the selection changes, never on a hover, and
    // only for a file small enough to read at once. A file that does not
    // load shows no sample.
    if (count) {
        const int e = fs.shown[static_cast<size_t>(fs.sel)];
        if (fs.sampleFor != e) {
            fs.sampleFor = e;
            fs.sampleOk = false;
            const bool cff = fs.outline[static_cast<size_t>(e)] ==
                             1 + static_cast<int>(FontOutline::PostScript);
            FileFont f;
            std::string err;
            if (!cff && readFontFile(fs.all[static_cast<size_t>(e)].path, f, err, kMaxSampleBytes)) {
                switch (f.kind) {
                case FileFont::Kind::TrueType:
                    fs.sample = PaintFont::fromTrueType(f.face, 16, PaintFont::kDefaultThreshold);
                    fs.sampleOk = true;
                    break;
                case FileFont::Kind::Bdf:
                    fs.sample = std::move(f.bdf);
                    fs.sampleOk = true;
                    break;
                case FileFont::Kind::Sheet:
                    fs.sampleOk = PaintFont::fromSheet(f.rgba, f.w, f.h, f.guess, fs.sample, err);
                    break;
                }
            }
        }
    }
    if (count && fs.sampleOk) drawFontLine(fs.sample, kSampleText, wrap, sampleH);
    else                      ImGui::Dummy(ImVec2(1.0f, sampleH));
    if (!fontError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(240, 140, 110, 255));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
        ImGui::TextUnformatted(fontError.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }

    if (load && count) {
        const std::string path = fs.all[static_cast<size_t>(fs.shown[static_cast<size_t>(loadAt)])].path;
        if (chooseFontFile(path)) ImGui::CloseCurrentPopup();   // a failure stays, with its reason
    }
    ImGui::EndPopup();
}

// ── Characters... ─────────────────────────────────────────────────────────

void hgrpaint::HgrPaintEditor::renderFontCharsPopup()
{
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopup(kCharsPopup)) return;   // sized by what it holds: the grid's size is set
    fontPopupShown_ = true;
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec2 box = layout::dialogSize(26.0f, 22.0f, 0.85f);
    const float wrap = box.x - 2.0f * st.WindowPadding.x;
    if (ImGui::IsWindowAppearing()) {
        fontCharCodes.clear();
        for (const uint32_t cp : textFont.codePoints())
            if (cp >= 0x20 && !(cp >= 0x7F && cp < 0xA0)) fontCharCodes.push_back(cp);
    }
    char head[128];
    std::snprintf(head, sizeof head, "%d characters%s. Click one to add it to the text.",
                  static_cast<int>(fontCharCodes.size()),
                  fontChoice == FontSource::File && fontKind == FontKind::TrueType
                      ? " (the Latin ones)" : "");
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
    ImGui::TextDisabled("%s", head);
    ImGui::PopTextWrapPos();

    const float gridH = std::max(ImGui::GetFrameHeight() * 4.0f,
        box.y - 2.0f * st.WindowPadding.y - 2.0f * ImGui::GetTextLineHeightWithSpacing() -
        ImGui::GetFrameHeightWithSpacing() - st.ItemSpacing.y * 2.0f);
    ImGui::BeginChild("##fontcharsgrid", ImVec2(wrap, gridH), ImGuiChildFlags_Borders);
    const float cell = std::round(ImGui::GetFrameHeight() * 1.6f);
    const float gap = std::max(1.0f, std::round(st.ItemSpacing.x * 0.5f));
    const int n = static_cast<int>(fontCharCodes.size());
    const int cols = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap) / (cell + gap)));
    const int rows = (n + cols - 1) / cols;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // One scale for the whole font, from its line height.
    const int lineH = std::max(1, previewFont().lineHeight());
    const float glyphScale = std::min(pointScale(cell * 0.85f, lineH), 4.0f);
    ImGuiListClipper clipper;
    clipper.Begin(rows, cell + gap);
    while (clipper.Step()) {
        for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
            for (int c = 0; c < cols; ++c) {
                const int i = r * cols + c;
                if (i >= n) break;
                if (c > 0) ImGui::SameLine();
                const uint32_t cp = fontCharCodes[static_cast<size_t>(i)];
                ImGui::PushID(i);
                if (ImGui::InvisibleButton("##ch", ImVec2(cell, cell))) appendToText(cp);
                const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                dl->AddRectFilled(a, b, ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered
                                                                                 : ImGuiCol_FrameBg));
                if (const FontGlyph* g = previewFont().glyph(cp))
                    drawGlyphIn(dl, *g, a, cell, lineH, glyphScale, ImGui::GetColorU32(ImGuiCol_Text));
                if (ImGui::IsItemHovered()) {
                    std::string s;
                    texttool::appendTypedUtf8(s, cp, 8);
                    ImGui::SetTooltip("U+%04X  %s", static_cast<unsigned>(cp), s.c_str());
                }
                ImGui::PopID();
            }
        }
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

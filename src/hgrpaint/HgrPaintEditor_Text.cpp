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

// HgrPaintEditor_Text.cpp — the Text tool: its options (the string, the font
// and its settings), the ghost of what Stamp will draw, and the stamp itself.
// The fonts are PaintFont.h's; this file only chooses one and reads its file.
//
// Portable (shared with POM1): ImGui and the host seam only.

#include "HgrPaintEditor.h"
#include "HgrConvert.h"          // decodeImageFile (a sheet of characters)
#include "PaintFont.h"
#include "PaintLayout.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>
#include <utility>

using hgrpaint::HgrColor;
using hgrpaint::layout::Flow;
using hgrpaint::layout::buttonWidth;

namespace {

// The column parity a chromatic HGR colour lives on; -1 = every column.
int colourParity(HgrColor c, bool dhgr)
{
    if (dhgr) return -1;
    if (c == HgrColor::Violet || c == HgrColor::Blue)  return 0;
    if (c == HgrColor::Green  || c == HgrColor::Orange) return 1;
    return -1;
}

} // namespace

void hgrpaint::HgrPaintEditor::stampText(const char* text, HgrColor c)
{
    if (grMode || dlgrMode) return;   // lo-res blocks are too coarse for glyphs
    if (!textPlaced || !text || !*text) return;
    // HGR: chromatic colours occupy a single column parity (Violet/Blue even,
    // Green/Orange odd); light only the glyph pixels on that parity so the text
    // renders as one clean artifact colour instead of double-stamping snapped
    // columns. White/Black light every pixel. DHGR has no parity: glyphs stamp
    // as fat 140-px colour pixels. One undo step per stamp.
    const int parity = colourParity(c, dhgrMode);
    beginStroke(true);
    const int nextY = layoutText(textFont, text, textX, textY, textHomeX,
                                 logicalW(), kHiresHeight, [&](int px, int py) {
        if (parity >= 0 && (px & 1) != parity) return;
        applyPlotRaw(px, py, c);   // region op: no mirror
    });
    commitStroke();
    // Drop the caret to the next line so repeated Enter presses stack text.
    textY = std::min(nextY, kHiresHeight - 1);
    textX = textHomeX;
}

void hgrpaint::HgrPaintEditor::drawTextPreview(ImDrawList* dl, const ImVec2& origin,
                                               float xs, float ys) const
{
    // The typed text, as Stamp would draw it. Runs of points become one
    // rectangle; the cap keeps a page of text inside one draw list (16-bit
    // indices), and only the ghost is cut short there, never the stamp.
    if (textBuf[0] && !grMode && !dlgrMode) {
        constexpr int kMaxRuns = 6000;
        const int parity = colourParity(color, dhgrMode);
        int runs = 0, rx = 0, ry = -1, rw = 0;
        const auto flush = [&] {
            if (rw > 0 && runs++ < kMaxRuns)
                dl->AddRectFilled(ImVec2(origin.x + static_cast<float>(rx) * xs,
                                         origin.y + static_cast<float>(ry) * ys),
                                  ImVec2(origin.x + static_cast<float>(rx + rw) * xs,
                                         origin.y + static_cast<float>(ry + 1) * ys),
                                  IM_COL32(255, 220, 60, 120));
            rw = 0;
        };
        layoutText(textFont, textBuf, textX, textY, textHomeX, logicalW(), kHiresHeight,
                   [&](int px, int py) {
            if (parity >= 0 && (px & 1) != parity) return;
            if (rw > 0 && py == ry && px == rx + rw) { ++rw; return; }
            flush();
            rx = px; ry = py; rw = 1;
        });
        flush();
    }
    // The caret: one line high at the stamp origin.
    const bool phase = (static_cast<int>(ImGui::GetTime() * 2.0) & 1) != 0;
    const FontGlyph* m = textFont.glyph('M');
    const int caretW = m && m->w > 0 ? m->w : textFont.missingAdvance();
    const ImVec2 a(origin.x + static_cast<float>(textX) * xs,
                   origin.y + static_cast<float>(textY) * ys);
    dl->AddRect(a, ImVec2(a.x + static_cast<float>(caretW) * xs,
                          a.y + static_cast<float>(textFont.lineHeight()) * ys),
                phase ? IM_COL32(255, 220, 60, 235) : IM_COL32(255, 220, 60, 110));
}

void hgrpaint::HgrPaintEditor::renderTextOptions()
{
    ImGui::TextWrapped("%s", textPlaced
        ? "Type, Enter to stamp in the current colour. Click to move the caret."
        : "Click the canvas to place the text caret.");
    ImGui::SetNextItemWidth(-FLT_MIN);
    // A freshly placed caret pulls focus here so keystrokes go to this box
    // (making WantTextInput true) rather than the emulated keyboard.
    if (focusTextInput) { ImGui::SetKeyboardFocusHere(); focusTextInput = false; }
    const bool enter = ImGui::InputText("##textbuf", textBuf, sizeof(textBuf),
                                        ImGuiInputTextFlags_EnterReturnsTrue);
    Flow row;
    row.next(buttonWidth("Stamp"));
    const bool stamp = ImGui::Button("Stamp") || enter;
    if (stamp && textPlaced && textBuf[0]) {
        stampText(textBuf, color); textBuf[0] = '\0';
        // Enter deactivates the InputText (EnterReturnsTrue), which would leak
        // the next keystrokes to the emulated keyboard. Re-arm focus so the
        // caret (advanced by stampText) stays hot for continuous typing.
        // Only for the Enter path — a mouse Stamp click shouldn't steal focus.
        if (enter) focusTextInput = true;
    }
    char at[32];
    if (textPlaced) std::snprintf(at, sizeof at, "@ %d,%d", textX, textY);
    else            std::snprintf(at, sizeof at, "(no caret)");
    row.next(ImGui::CalcTextSize(at).x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", at);
    renderFontOptions();
}

void hgrpaint::HgrPaintEditor::renderFontOptions()
{
    if (fontPending) {               // the font of the last session
        fontPending = false;
        const bool wantBuiltin = fontBuiltin;
        const SheetLayout sheet = fontSheet;
        const std::string path = textFontPath;
        std::string err;
        if (loadTextFont(path, err)) {
            fontSheet = sheet;
            fontBuiltin = wantBuiltin;
        } else {
            status = "Font not loaded: " + err;
            fontBuiltin = true;
        }
        applyTextFont();
    }

    const float full = ImGui::GetContentRegionAvail().x;
    ImGui::TextDisabled("Font");
    const std::string current = fontBuiltin ? std::string("Built-in 8x8") : textFontName;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##font", layout::elideMiddle(current,
                              full - ImGui::GetFrameHeight() * 1.5f).c_str())) {
        if (ImGui::Selectable("Built-in 8x8", fontBuiltin)) { fontBuiltin = true; applyTextFont(); }
        if (fontKind != FontKind::None &&
            ImGui::Selectable((textFontName + "##loaded").c_str(), !fontBuiltin)) {
            fontBuiltin = false;
            applyTextFont();
        }
        ImGui::EndCombo();
    }
    Flow row;
    row.next(buttonWidth("Load font..."));
    if (ImGui::Button("Load font...")) openFileBrowser(false, kFontFile);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A TrueType font (TTF), a BDF bitmap font, or a picture\n"
                          "(PNG, BMP, GIF) holding a grid of characters.");
    if (fontBuiltin) return;

    bool changed = false;
    if (fontKind == FontKind::TrueType) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        changed |= ImGui::SliderInt("##fontpx", &fontPx, PaintFont::kMinPx, PaintFont::kMaxPx,
                                    "%d px", ImGuiSliderFlags_AlwaysClamp);
        // Shown as weight: a lower threshold lights more points.
        int weight = PaintFont::kCoverage + 1 - fontThreshold;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::SliderInt("##fontweight", &weight, 1, PaintFont::kCoverage, "Weight %d",
                             ImGuiSliderFlags_AlwaysClamp)) {
            fontThreshold = PaintFont::kCoverage + 1 - weight;
            changed = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("How much of a point the letter must cover to light it.\n"
                              "Raise it when thin strokes break up.");
    } else if (fontKind == FontKind::Sheet) {
        ImGui::TextDisabled("%d x %d picture", fontPicture.w, fontPicture.h);
        int cell[2] = {fontSheet.cellW, fontSheet.cellH};
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::DragInt2("##fontcell", cell, 0.1f, 1, 128, "%d",
                            ImGuiSliderFlags_AlwaysClamp)) {
            fontSheet.cellW = cell[0]; fontSheet.cellH = cell[1];
            changed = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cell width and height, in points");
        ImGui::SetNextItemWidth(-FLT_MIN);
        changed |= ImGui::DragInt("##fontfirst", &fontSheet.firstCode, 0.2f, 0, 255,
                                  "First %d", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Code of the top-left character: 32 = space, 65 = A");
        changed |= ImGui::Checkbox("Invert", &fontSheet.invert);
        changed |= ImGui::Checkbox("Proportional", &fontSheet.proportional);
    }
    if (changed) applyTextFont();
}

bool hgrpaint::HgrPaintEditor::loadTextFont(const std::string& path, std::string& err)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path file = pom2::fsPath(path);
    const auto size = fs::file_size(file, ec);
    if (ec || size > PaintFont::kMaxFileBytes) {
        err = ec ? "cannot open " + path : std::string("larger than 32 MiB");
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

    // Nothing of the current font changes until the new one is whole.
    if (picture) {
        SheetPicture p;
        if (!decodeImageFile(path, p.w, p.h, p.rgba, err)) return false;
        const SheetLayout guess = guessSheetLayout(p.w, p.h);
        PaintFont probe;
        if (!PaintFont::fromSheet(p.rgba, p.w, p.h, guess, probe, err)) return false;
        fontPicture = std::move(p);
        fontSheet = guess;
        fontKind = FontKind::Sheet;
    } else if (starts("STARTFONT", 9)) {
        PaintFont f;
        if (!PaintFont::fromBdf(std::string(bytes.begin(), bytes.end()), f, err)) return false;
        loadedFont = std::move(f);
        fontKind = FontKind::Bdf;
    } else {
        auto face = PaintFont::parseTrueType(std::move(bytes), err);
        if (!face) return false;
        fontFace = std::move(face);
        fontKind = FontKind::TrueType;
    }
    if (fontKind != FontKind::Sheet)    fontPicture = {};
    if (fontKind != FontKind::TrueType) fontFace.reset();
    if (fontKind != FontKind::Bdf)      loadedFont = PaintFont();
    textFontPath = path;
    textFontName = pom2::utf8(file.filename());
    fontPending = false;
    fontBuiltin = false;
    applyTextFont();
    return true;
}

void hgrpaint::HgrPaintEditor::applyTextFont()
{
    if (!fontBuiltin) {
        std::string err;
        switch (fontKind) {
        case FontKind::TrueType:
            textFont = PaintFont::fromTrueType(fontFace, fontPx, fontThreshold);
            return;
        case FontKind::Bdf:
            textFont = loadedFont;
            return;
        case FontKind::Sheet:
            // A cell that does not fit keeps the last one that did.
            if (!PaintFont::fromSheet(fontPicture.rgba, fontPicture.w, fontPicture.h,
                                      fontSheet, textFont, err))
                status = "Font: " + err;
            return;
        case FontKind::None:
            break;
        }
    }
    textFont = PaintFont::builtin();
}

// "px threshold cellW cellH first invert proportional builtin path"; empty
// when no font was ever loaded.
std::string hgrpaint::HgrPaintEditor::textFontSession() const
{
    if (textFontPath.empty()) return {};
    std::ostringstream o;
    o << fontPx << ' ' << fontThreshold << ' ' << fontSheet.cellW << ' ' << fontSheet.cellH
      << ' ' << fontSheet.firstCode << ' ' << fontSheet.invert << ' '
      << fontSheet.proportional << ' ' << fontBuiltin << ' ' << textFontPath;
    return o.str();
}

void hgrpaint::HgrPaintEditor::restoreTextFont(const std::string& saved)
{
    std::istringstream in(saved);
    int px = 0, threshold = 0;
    SheetLayout sheet;
    bool builtin = true;
    std::string path;
    if (!(in >> px >> threshold >> sheet.cellW >> sheet.cellH >> sheet.firstCode >>
          sheet.invert >> sheet.proportional >> builtin) || in.get() != ' ' ||
        !std::getline(in, path) || path.empty())
        return;
    fontPx = std::clamp(px, PaintFont::kMinPx, PaintFont::kMaxPx);
    fontThreshold = std::clamp(threshold, 1, PaintFont::kCoverage);
    sheet.cellW = std::clamp(sheet.cellW, 1, 128);
    sheet.cellH = std::clamp(sheet.cellH, 1, 128);
    sheet.firstCode = std::clamp(sheet.firstCode, 0, 255);
    fontSheet = sheet;
    fontBuiltin = builtin;
    textFontPath = path;
    textFontName = pom2::utf8(pom2::fsPath(path).filename());
    fontPending = true;
}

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

// TextEditor_Import.cpp — Import a picture as text: the front end of
// TextArt (POM1's Image to Apple-1 Text, ported).
//
//   ┌ Character set [running machine's ▾]  — what the conversion matches ─┐
//   │ (a plain warning when it is not what the running machine shows)     │
//   │ ┌ original, the 40 x 24 frame over it ┐ ┌ the page, in that set ┐   │
//   │ │ drag = move, wheel = zoom,           │ │ exactly as that        │   │
//   │ │ click outside = recentre             │ │ machine would draw it  │   │
//   │ └──────────────────────────────────────┘ └────────────────────────┘   │
//   │ shape / density · dither · invert · 4:3 · brightness contrast gamma │
//   │ inverse · upper case only · ALTCHARSET · MouseText                  │
//   │ [x] on Apply, switch the machine's ALTCHARSET to match              │
//   │ [Apply to page] [Copy as text] [Cancel]                              │
//   └──────────────────────────────────────────────────────────────────────┘
//
// The character set is one of the host's (IHgrPaintHost::characterSets: the
// machine's own, then every catalogued generator, absent ones greyed), and
// the codes the matcher may use come from TextPageModel.h's allowedCodes on
// THAT set: a ][+ has no lower case, flashing codes always stay out,
// MouseText only under ALTCHARSET and on request. Apply writes screen codes
// — one undo step — which the running machine draws with its own glyphs.

#include "TextEditor.h"

#include "hgrpaint/HgrConvert.h"     // decodeImageFile: the Paint editor's picture loader
#include "hgrpaint/PaintLayout.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <string>
#include <vector>

namespace textpaint {

namespace {
const char* const kPopup = "Picture to text##tximport";
} // namespace

void TextEditor::openImport(const std::string& path)
{
    cursorOn = typingRun = false;   // the dialog takes the keys: typing ends
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    std::string err;
    if (!hgrpaint::decodeImageFile(path, w, h, px, err)) {
        status = "Import failed: " + err;
        return;
    }
    closeImport();
    imp.name = pom2::utf8(pom2::fsPath(path).filename());
    imp.grey = art::greyFromRgba(px.data(), w, h);
    imp.shown = art::shrinkToFit(px.data(), w, h, 1024);   // some GPUs stop at 2048
    imp.srcDirty = true;
    imp.params = art::Params{};
    imp.params.cols = cols();
    imp.sets = host ? host->characterSets() : std::vector<hgrpaint::IHgrPaintHost::CharSetInfo>{};
    imp.set = 0;                     // the running machine's own
    imp.alt = altChar;               // and its ALTCHARSET
    imp.switchAlt = true;            // Apply sets ALTCHARSET to match (owner, 2026-12-02)
    imp.redraw = true;
    imp.glyphSet = -1;
    imp.dirty = true;
    imp.openNext = true;
}

void TextEditor::closeImport()
{
    if (host) {
        if (imp.srcTex) host->destroyTexture(imp.srcTex);
        if (imp.previewTex) host->destroyTexture(imp.previewTex);
    }
    imp.srcTex = imp.previewTex = nullptr;
    imp.grey = art::Grey{};
    imp.shown = art::Rgba{};
    std::vector<uint32_t>().swap(imp.previewRgba);
    imp.dragging = false;
}

void TextEditor::importOriginal(float w, float h)
{
    const art::Grey& g = imp.grey;
    art::Framing& f = imp.params.framing;
    const art::FrameRect fr = art::frameRect(g.w, g.h, f);
    const art::View v = imp.dragging ? imp.dragView : art::fitView(g.w, g.h, fr, w, h, 6.0);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##txorig", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(p0.x + w, p0.y + h);
    dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 255));
    dl->PushClipRect(p0, p1, true);
    if (imp.srcTex)
        dl->AddImage(host->textureToImTexture(imp.srcTex),
                     ImVec2(p0.x + static_cast<float>(v.toPanelX(0)), p0.y + static_cast<float>(v.toPanelY(0))),
                     ImVec2(p0.x + static_cast<float>(v.toPanelX(g.w)), p0.y + static_cast<float>(v.toPanelY(g.h))));
    const ImVec2 a(p0.x + static_cast<float>(v.toPanelX(fr.x)), p0.y + static_cast<float>(v.toPanelY(fr.y)));
    const ImVec2 b(p0.x + static_cast<float>(v.toPanelX(fr.x + fr.w)), p0.y + static_cast<float>(v.toPanelY(fr.y + fr.h)));
    dl->AddRect(a, b, IM_COL32(0, 0, 0, 200), 0, 0, 3.0f);
    dl->AddRect(a, b, IM_COL32(255, 220, 60, 255), 0, 0, 1.5f);
    dl->PopClipRect();

    const ImVec2 m = ImGui::GetIO().MousePos;
    const double mx = v.toPictureX(m.x - p0.x), my = v.toPictureY(m.y - p0.y);
    if (hovered && ImGui::GetIO().MouseWheel != 0.0f) {
        f = art::zoomFrameAbout(g.w, g.h, f, ImGui::GetIO().MouseWheel > 0 ? 1.25 : 0.8, mx, my);
        imp.dirty = true;
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (m.x >= a.x && m.x <= b.x && m.y >= a.y && m.y <= b.y) {
            imp.dragging = true;
            imp.dragView = v;
            imp.dragStart = f;
            imp.dragX = mx;
            imp.dragY = my;
        } else {
            f = art::centreFrameOn(g.w, g.h, f, mx, my);
            imp.dirty = true;
        }
    }
    if (imp.dragging) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const art::Framing moved = art::panFrame(g.w, g.h, imp.dragStart, mx - imp.dragX, my - imp.dragY);
            if (moved.centerX != f.centerX || moved.centerY != f.centerY) { f = moved; imp.dirty = true; }
        } else {
            imp.dragging = false;
        }
    }
    if (hovered && !imp.dragging)
        ImGui::SetTooltip("Drag the frame to move it, wheel to zoom, click outside to recentre.");
}

void TextEditor::importPreview(float w)
{
    const float h = w * static_cast<float>(kRows * kCellH) / static_cast<float>(kCols * kCellW);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(0, 0, 0, 255));
    if (imp.previewTex)
        dl->AddImage(host->textureToImTexture(imp.previewTex), p0, ImVec2(p0.x + w, p0.y + h));
}

void TextEditor::importOptions()
{
    using hgrpaint::layout::Flow;
    using hgrpaint::layout::checkboxWidth;
    art::Params& p = imp.params;
    auto tip = [](const char* t) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", t);
    };
    {
        Flow row;
        int mode = p.mode == art::Mode::Shape ? 0 : 1;
        row.next(checkboxWidth("Shape"));
        imp.dirty |= ImGui::RadioButton("Shape", &mode, 0);
        tip("Each cell takes the glyph whose SHAPE is closest: line art, logos.");
        row.next(checkboxWidth("Density"));
        imp.dirty |= ImGui::RadioButton("Density", &mode, 1);
        tip("Each cell takes the glyph whose lit-dot count matches its brightness: photographs.");
        p.mode = mode == 0 ? art::Mode::Shape : art::Mode::Density;
        row.next(checkboxWidth("Dither"));
        imp.dirty |= ImGui::Checkbox("Dither", &p.dither);
        tip("Floyd-Steinberg over the cells: what a cell cannot show goes to its neighbours.");
        row.next(checkboxWidth("Invert"));
        imp.dirty |= ImGui::Checkbox("Invert", &p.invert);
        bool keep43 = p.framing.aspect > 0.0f;
        row.next(checkboxWidth("4:3"));
        if (ImGui::Checkbox("4:3", &keep43)) {
            p.framing.aspect = keep43 ? 4.0f / 3.0f : 0.0f;
            imp.dirty = true;
        }
        tip("Keep the picture's proportions on a 4:3 monitor; off = stretch it over the screen.");
        const float bw = hgrpaint::layout::buttonWidth("Whole picture");
        row.next(bw);
        if (ImGui::Button("Whole picture")) {
            p.framing = art::fitWholePicture(imp.grey.w, imp.grey.h, p.framing);
            imp.dirty = true;
        }
        row.next(hgrpaint::layout::buttonWidth("Reset"));
        if (ImGui::Button("Reset")) {
            const float aspect = p.framing.aspect;
            p.framing = art::Framing{};
            p.framing.aspect = aspect;
            imp.dirty = true;
        }
    }
    {
        const float sw = ImGui::GetFontSize() * 9.0f;
        Flow row;
        row.next(sw);
        ImGui::SetNextItemWidth(sw);
        imp.dirty |= ImGui::SliderFloat("##bright", &p.brightness, -1.0f, 1.0f, "Brightness %.2f",
                                        ImGuiSliderFlags_AlwaysClamp);
        row.next(sw);
        ImGui::SetNextItemWidth(sw);
        imp.dirty |= ImGui::SliderFloat("##contrast", &p.contrast, 0.0f, 3.0f, "Contrast %.2f",
                                        ImGuiSliderFlags_AlwaysClamp);
        row.next(sw);
        ImGui::SetNextItemWidth(sw);
        imp.dirty |= ImGui::SliderFloat("##gamma", &p.gamma, 0.2f, 5.0f, "Gamma %.2f",
                                        ImGuiSliderFlags_AlwaysClamp);
    }
    {   // Which screen codes the matcher may use, on this set.
        const CharSet& t = imp.traits;
        Flow row;
        row.next(checkboxWidth("Inverse glyphs"));
        imp.dirty |= ImGui::Checkbox("Inverse glyphs", &imp.filter.inverse);
        tip("Use the dark-on-lit codes too ($00-$3F): twice the shapes, and fully lit cells.");
        ImGui::BeginDisabled(!t.lowercase);
        row.next(checkboxWidth("Upper case only"));
        imp.dirty |= ImGui::Checkbox("Upper case only", &imp.filter.upperOnly);
        ImGui::EndDisabled();
        tip(t.lowercase ? "Leave out the lower-case codes."
                        : "This set has no lower case (a ][ / ][+ generator).");
        ImGui::BeginDisabled(!t.altSet);
        row.next(checkboxWidth("ALTCHARSET"));
        if (ImGui::Checkbox("ALTCHARSET", &imp.alt)) imp.dirty = true;
        ImGui::EndDisabled();
        tip(t.altSet ? "Convert for the alternate set: inverse lower case at $60-$7F and, on an\n"
                       "enhanced set, MouseText at $40-$5F; nothing flashes."
                     : "This set has no alternate half (a ][ / ][+ generator).");
        ImGui::BeginDisabled(!(imp.alt && t.mouseText));
        row.next(checkboxWidth("MouseText"));
        imp.dirty |= ImGui::Checkbox("MouseText", &imp.filter.mouseText);
        ImGui::EndDisabled();
        tip(imp.alt && t.mouseText ? "Use the MouseText glyphs ($40-$5F)."
            : imp.alt ? "This set has no MouseText (its alternate $40-$5F repeat the inverse capitals)."
                      : "MouseText exists only under ALTCHARSET.");
        // No flashing codes: one never adds a shape (its first phase is its
        // inverse or normal twin) — TextPageModel.h CodeFilter.
    }
}

void TextEditor::renderImport()
{
    // The dialog's picture and GPU textures go at the start of the frame
    // AFTER it closed — never in the frame whose draw list still uses them
    // (r5 textart 3; the Paint editor's dialog does the same).
    if (!imp.openNext && !ImGui::IsPopupOpen(kPopup) &&
        (imp.srcTex || imp.previewTex || !imp.grey.px.empty()))
        closeImport();
    if (imp.openNext) { ImGui::OpenPopup(kPopup); imp.openNext = false; }
    const ImVec2 c = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(c, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(hgrpaint::layout::dialogSize(70.0f, 44.0f), ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(hgrpaint::layout::dialogSize(26.0f, 20.0f), ImVec2(FLT_MAX, FLT_MAX));
    if (!ImGui::BeginPopupModal(kPopup, nullptr, ImGuiWindowFlags_NoCollapse)) return;

    if (imp.set < 0 || imp.set >= static_cast<int>(imp.sets.size())) imp.set = 0;
    // The chosen set's glyphs, read again when the set or ALTCHARSET changes.
    if (imp.glyphSet != imp.set || imp.glyphAlt != imp.alt) {
        imp.glyphsOk = host && host->characterSetGlyphs(imp.set, imp.alt, imp.glyphs);
        // The running machine's own set has an ALTCHARSET half only on a
        // //e-class machine — a //e ROM on a ][+ has none to select (r5
        // textart 6). Another set is the TARGET machine's: its own part.
        imp.traits.altSet = imp.glyphsOk && imp.glyphs.altSet && (imp.set != 0 || liveIie);
        imp.traits.lowercase = imp.glyphsOk && imp.glyphs.lowercase;
        if (!imp.traits.altSet) imp.alt = false;   // no alternate half to select
        imp.traits.mouseText = imp.alt && imp.traits.altSet && hasMouseText(imp.glyphs.rows);
        imp.glyphSet = imp.set;
        imp.glyphAlt = imp.alt;
        imp.dirty = true;
    }
    if (imp.params.cols != cols()) { imp.params.cols = cols(); imp.dirty = true; }
    const std::vector<uint8_t> allowed = allowedCodes(imp.traits, imp.alt, imp.filter);
    if (imp.dirty && host) {
        imp.dirty = false;
        imp.redraw = true;
        imp.result = imp.glyphsOk ? art::convert(imp.grey, imp.glyphs.rows, allowed, imp.params) : art::Art{};
        if (imp.result.codes.empty()) imp.result.codes.assign(static_cast<std::size_t>(cols()) * kRows, kBlank);
        imp.result.cols = cols();
    }
    // The preview blinks with the screen: drawn again when the phase turns.
    if (host && host->textFlashPhase() != imp.previewPhase) {
        imp.previewPhase = !imp.previewPhase;
        imp.redraw = true;
    }
    // A set that cannot be read draws nothing (and is not retried every
    // flash phase: the host remembers the failure).
    if (imp.redraw && host && !imp.glyphsOk) {
        imp.redraw = false;
        imp.previewRgba.assign(static_cast<std::size_t>(cols() * kCellW) * kRows * kCellH, 0xFF000000u);
        imp.previewTex = host->uploadTexture(imp.previewTex, imp.previewRgba.data(),
                                             cols() * kCellW, kRows * kCellH, false);
    }
    if (imp.redraw && host) {
        imp.redraw = false;
        const std::vector<uint8_t> page = art::toPage(imp.result, kBlank);
        imp.previewRgba.assign(static_cast<std::size_t>(cols() * kCellW) * kRows * kCellH, 0xFF000000u);
        // Drawn with the CHOSEN set's glyphs: what that machine would show.
        host->renderTextPageInSet(imp.set, col80 ? page.data() + kPageBytes : page.data(),
                                  col80 ? page.data() : nullptr, col80, imp.alt,
                                  imp.previewRgba.data(), false);
        imp.previewTex = host->uploadTexture(imp.previewTex, imp.previewRgba.data(),
                                             cols() * kCellW, kRows * kCellH, false);
    }
    if (imp.srcDirty && host && imp.shown.w > 0) {
        imp.srcTex = host->uploadTexture(imp.srcTex, imp.shown.px.data(), imp.shown.w, imp.shown.h, true);
        imp.srcDirty = false;
    }

    // ── The character set ─────────────────────────────────────────────────
    ImGui::TextDisabled("%s, %d x %d, to %d x %d characters", imp.name.c_str(), imp.grey.w, imp.grey.h,
                        cols(), kRows);
    if (!imp.sets.empty()) {
        auto label = [&](int i) {
            const auto& s = imp.sets[static_cast<std::size_t>(i)];
            return (i == 0 ? "The running machine's: " : "") + s.name +
                   (s.present ? "" : "  \xE2\x80\x94 not in roms/");
        };
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("Character set").x -
                                             ImGui::GetStyle().ItemInnerSpacing.x,
                                         ImGui::GetFontSize() * 30.0f));
        if (ImGui::BeginCombo("Character set", label(imp.set).c_str())) {
            for (int i = 0; i < static_cast<int>(imp.sets.size()); ++i) {
                const auto& s = imp.sets[static_cast<std::size_t>(i)];
                if (ImGui::Selectable(label(i).c_str(), i == imp.set,
                                      s.present ? 0 : ImGuiSelectableFlags_Disabled))
                    imp.set = i;
                if (!s.present && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Looked for at %s", s.file.c_str());
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The character generator the conversion matches against and the\n"
                              "preview draws with: pick the one the target machine has.");
        const ImVec4 warn(1.0f, 0.78f, 0.25f, 1.0f);
        const auto& chosen = imp.sets[static_cast<std::size_t>(imp.set)];
        // Different, unless it is the machine's own — by name, or by the very
        // same glyphs (the profile's default dump is often a catalogue file).
        const bool sameGlyphs = imp.glyphsOk && glyphsOk && imp.alt == glyphsAlt &&
                                imp.glyphs.rows == glyphs.rows;
        // Two different things, said apart. The GENERATOR (a ROM) is beyond
        // Apply's reach: a plain warning. The HALF of it (ALTCHARSET, a soft
        // switch) Apply can set: the tick below.
        auto warnLine = [&](const std::string& s) {
            ImGui::PushStyleColor(ImGuiCol_Text, warn);
            ImGui::TextWrapped("%s", s.c_str());
            ImGui::PopStyleColor();
        };
        if (!chosen.running && !sameGlyphs)
            warnLine("Another character generator: the running machine has " + imp.sets.front().name +
                     ", and Apply cannot change a ROM, so this page will look different there.");
        if (imp.traits.altSet) {
            ImGui::BeginDisabled(!liveIie);
            char tick[80];
            std::snprintf(tick, sizeof tick, "On Apply, switch the machine's ALTCHARSET %s to match###txswalt",
                          imp.alt ? "on" : "off");
            ImGui::Checkbox(tick, &imp.switchAlt);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", liveIie
                    ? "So the machine shows the half of the character set the page was\n"
                      "converted for ($C00F alternate / $C00E primary), as previewed.\n"
                      "Part of the same undo step: Undo puts the switch back too."
                    : "A ][ / ][+ has one character set: no ALTCHARSET to switch.");
            if (liveIie && imp.alt != altChar && !imp.switchAlt)
                warnLine(std::string("The machine has ALTCHARSET ") + (altChar ? "on" : "off") +
                         ": without the tick, these codes show the other half (" +
                         (altChar ? "MouseText / inverse lower case where flashing was meant"
                                  : "flashing capitals where MouseText / inverse lower case was meant") + ").");
        }
    }
    if (!imp.glyphsOk)
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "This character set cannot be read.");

    // ── Original | preview, options, buttons ──────────────────────────────
    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("##tximpbody", ImVec2(0, -footer), ImGuiChildFlags_None);
    {
        const float avail = ImGui::GetContentRegionAvail().x;
        const float sp = ImGui::GetStyle().ItemSpacing.x;
        const bool side = avail >= ImGui::GetFontSize() * 30.0f;
        const float pw = side ? (avail - sp) * 0.5f : avail;
        const float ph = pw * static_cast<float>(kRows * kCellH) / static_cast<float>(kCols * kCellW);
        importOriginal(pw, ph);
        if (side) ImGui::SameLine(0.0f, sp);
        importPreview(pw);
        importOptions();
        ImGui::TextDisabled("%zu screen codes to choose from", allowed.size());
    }
    ImGui::EndChild();

    // Nothing to apply or copy from a set that cannot be read: the page
    // would be blanked (r5 textart 2).
    ImGui::BeginDisabled(!imp.glyphsOk);
    if (ImGui::Button("Apply to page")) {
        if (editOpen) endEdit();
        typingRun = false;
        beginEdit(true);
        for (int y = 0; y < kRows; ++y)
            for (int x = 0; x < cols() && x < imp.result.cols; ++x) setCell(x, y, imp.result.at(x, y));
        // ALTCHARSET to the half the page was made for, in the same step —
        // and said only if the switch really happened (r5 textart 7).
        bool switched = false;
        if (imp.switchAlt && liveIie && imp.traits.altSet && imp.alt != altChar && host &&
            host->setAltCharSet(imp.alt)) {
            pending.push_back({kAltCharSwitch, static_cast<uint8_t>(altChar ? 1 : 0),
                               static_cast<uint8_t>(imp.alt ? 1 : 0)});
            altChar = imp.alt;
            switched = true;
        }
        endEdit();
        status = "Converted " + imp.name + (switched ? (imp.alt ? ", ALTCHARSET on" : ", ALTCHARSET off") : "") +
                 " (Undo takes it back)";
        ImGui::CloseCurrentPopup();   // the textures go next frame
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", imp.glyphsOk ? "Write the codes into the page: one undo step."
                                             : "This character set cannot be read.");
    ImGui::SameLine();
    if (ImGui::Button("Copy as text")) {
        const auto nationalSet = nationalSetFromGlyphs(imp.glyphs.rows);
        ImGui::SetClipboardText(art::toText(imp.result, imp.alt, imp.traits.lowercase,
                                          nationalSet, imp.traits.mouseText).c_str());
        status = "The converted page is on the clipboard as text";
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();   // the textures go next frame
    ImGui::EndPopup();
}

} // namespace textpaint

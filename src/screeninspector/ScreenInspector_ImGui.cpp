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

#include "ScreenInspector_ImGui.h"
#include "ScreenInspectorHost.h"
#include "ToolGraphics.h"
#include "ToolFont.h"

#include "BeamPosition.h"
#include "BurstMonitor.h"
#include "Disassembler6502.h"
#include "IconsFontAwesome6.h"
#include "PinchZoom_ImGui.h"
#include "ScreenProbe.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace pom2 {

void ScreenInspector_ImGui::releaseTexture()
{
    toolgraphics::release(texture_);
    texW_ = texH_ = 0;
}

namespace {

// One colour per video mode, shared by the gutter and its legend.
struct ModeColour { const char* mode; ImU32 colour; };
const ModeColour kModeColours[] = {
    {"TEXT",   IM_COL32(150, 150, 150, 255)},
    {"TEXT80", IM_COL32(215, 215, 215, 255)},
    {"LORES",  IM_COL32(230, 130,  40, 255)},
    {"DLORES", IM_COL32(240, 205,  60, 255)},
    {"HIRES",  IM_COL32( 70, 190,  90, 255)},
    {"DHGR",   IM_COL32( 60, 190, 220, 255)},
};
const ImU32 kPage1Colour = IM_COL32(60, 70, 110, 255);
const ImU32 kPage2Colour = IM_COL32(110, 150, 255, 255);
const ImU32 kSplitColour = IM_COL32(255, 255, 255, 255);
/// What the two edges of the picture are (the legend's tooltip, and the
/// Beam line's "top edge: line N").
const char* const kEdgesLegend =
    "Left edge: every line - its mode, its page, and a white mark when a\n"
    "switch is thrown inside the line.\n"
    "Top edge: ONE line read byte by byte - the line last under the mouse.";

/// The burst strip (beside the gutter, off by default). Drawn by SHAPE, not
/// only by colour: a line with a full burst in colour leaves it blank.
const ImU32 kStripGround   = IM_COL32( 28,  28,  28, 255);
const ImU32 kStripMissing  = IM_COL32(240, 170,  40, 255);
const ImU32 kStripKilled   = IM_COL32(205, 205, 205, 255);
const ImU32 kStripInverted = IM_COL32(230,  80, 200, 255);
const ImU32 kStripOutStep  = IM_COL32(255, 255, 255, 255);
const char* const kStripLegend =
    "Burst strip, one row per line (blank = full burst, colour as usual):\n"
    "  left bar   burst states MISSING - its width is how many (full width: none)\n"
    "  middle     the monitor: a full block = grey (killer), a half block =\n"
    "             colour reduced (fading or returning), two ticks = R-Y inverted,\n"
    "             one centre tick = R-Y cancelled\n"
    "  right tick PAL: the decoder's switch out of step with the picture";
/// What backs the monitor's answer: it is a model, graded as BurstMonitor.h.
const char* monitorModelNote(const BurstReport& r)
{
    if (!r.palCircuit)
        return "The monitor's answer is a MODEL, not a measurement of this frame.\n"
               "[D] Another emulator's colour-killer hysteresis, fitted to photographs\n"
               "of one AppleColor monitor. [F] Other NTSC monitors differ.";
    if (r.palMonitor == PalMonitor::PhilipsCm8802)
        return "The monitor's answer is a MODEL, not a measurement of this frame.\n"
               "[D] Another emulator's model of a Philips CM8802, restated here;\n"
               "not compared with a unit for POM2.";
    return "The monitor's answer is a MODEL, not a measurement of this frame.\n"
           "[A] Its behaviour was fitted to photographs of ONE PAL //e on ONE\n"
           "JVC TM-1010PN. [F] The constants inside it (thresholds, time constants)\n"
           "are fitted, not measured on the chip: another unit may differ.";
}
const char* const kBurstNote =
    "The burst states come from the TEXT switch's edges, as the renderer\n"
    "computed them for this picture ([B] Sather, Understanding the Apple IIe,\n"
    "Fig. 8.5: four states, H13-16 on a //e; the one-state lag after the switch\n"
    "access is [A] bounded by photographs, [F] not scoped). Lines of vertical\n"
    "blanking carry a burst too and count in the frame's summary.";

ImU32 modeColour(const char* mode)
{
    for (const ModeColour& m : kModeColours)
        if (std::strcmp(m.mode, mode) == 0) return m.colour;
    return IM_COL32(80, 80, 80, 255);
}

ScreenProbe probeAt(const ScreenInspectorHost::State& s, int y, double fx)
{
    return probeScreen(s.textMode, s.mixedMode, s.hiRes, s.page2,
                       s.eightyCol, s.dhgr, s.eightyStore, y, fx);
}

void legendSwatch(ImU32 colour, const char* label)
{
    const float h = ImGui::GetTextLineHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x, p.y + 2), ImVec2(p.x + h - 4, p.y + h - 2), colour);
    ImGui::Dummy(ImVec2(h - 2, h));
    ImGui::SameLine(0.0f, 2.0f);
    ImGui::TextUnformatted(label);
    ImGui::SameLine(0.0f, 14.0f);
}

// Display wraps the final two rows of this same captured frame above V0.
// Use raw H, never the painter's clamped byte column during blanking.
void drawTiming(ScreenInspectorHost& frame, bool vbl, bool fit, float zoom,
                int& targetV, int& targetH, ImU32 marker)
{
    const int rows = vbl ? frame.frameLines - 192 : 196;
    const auto line = [&](int row) {
        return vbl ? 192 + row : (row + frame.frameLines - 2) % frame.frameLines;
    };
    const ImVec2 room = ImGui::GetContentRegionAvail();
    const float label = ImGui::CalcTextSize("V 311  ").x;
    const float head = ImGui::GetTextLineHeightWithSpacing();
    const float dx = fit ? std::max(4.f, (room.x - label) / 65) : 7 * zoom;
    const float dy = fit ? std::max(2.f, (room.y - head) / rows) : 3 * zoom;
    const ImVec2 base = ImGui::GetCursorScreenPos();
    const ImVec2 start(base.x + label, base.y + head);
    const auto x = [&](int h) { return start.x + h * dx; };
    const auto y = [&](int r) { return start.y + r * dy; };
    auto* dl = ImGui::GetWindowDrawList();
    const auto ink = ImGui::GetColorU32(ImGuiCol_Text);
    dl->AddText(ImVec2(x(0), base.y), ink, vbl ? "VBL   H 0" : "HBL   0-24");
    dl->AddText(ImVec2(x(25), base.y), ink, vbl ? "H 25-64" : "Display   25-64");
    ImGui::InvisibleButton("##raster", ImVec2(label + 65 * dx, head + rows * dy),
                           ImGuiButtonFlags_MouseButtonRight);
    const auto mouse = ImGui::GetIO().MousePos;
    const int row = int((mouse.y - start.y) / dy);
    const int h = int((mouse.x - start.x) / dx);
    const bool over = ImGui::IsItemHovered() && mouse.x >= start.x && mouse.y >= start.y &&
                      row < rows && h < 65;
    const auto& edges = frame.edges;
    float nextLabel = start.y;
    for (int r = 0; r < rows; ++r) {
        const int v = line(r);
        const int begin = v * 65;
        if (y(r) >= nextLabel && (r == 0 || v % 8 == 0)) {
            char buf[12];
            std::snprintf(buf, sizeof buf, "V %d", v);
            dl->AddText(ImVec2(base.x, y(r)), ink, buf);
            nextLabel = y(r) + head;
        }
        auto it = std::lower_bound(edges.begin(), edges.end(), begin,
            [](const auto& edge, int cycle) { return edge.cycle < cycle; });
        auto state = it == edges.begin() ? frame.initial : (it - 1)->state;
        for (int a = 0; a < 65;) {
            const char* change = nullptr;
            while (it != edges.end() && it->cycle == begin + a) {
                state = it->state;
                if (it->label) change = it->label;
                ++it;
            }
            const int b = it == edges.end() ? 65 : std::min(65, it->cycle - begin);
            // During VBL report the programmed mode without MIXED's text footer.
            const auto p = probeAt(state, v < 192 ? v : 0, 0);
            const float mid = y(r) + std::floor(dy * 0.6f);
            dl->AddRectFilled(ImVec2(x(a), y(r)), ImVec2(x(b), mid), modeColour(p.mode));
            dl->AddRectFilled(ImVec2(x(a), mid), ImVec2(x(b), y(r+1)),
                              state.page2 ? kPage2Colour : kPage1Colour);
            if (change) dl->AddRectFilled(ImVec2(x(a), y(r)), ImVec2(x(a)+1, y(r+1)), kSplitColour);
            if (over && row == r && h >= a && h < b) {
                ImGui::BeginTooltip();
                ImGui::Text("V %d   H %d   %s", v, h, v >= 192 ? "VBL" : h < 25 ? "HBL" : "Display");
                ImGui::Text("%s   PAGE%d   MIXED %s   80STORE %s", p.mode, state.page2 ? 2 : 1,
                            state.mixedMode ? "on" : "off", state.eightyStore ? "on" : "off");
                if (a == h && change) ImGui::Text("Switch: %s", change);
                ImGui::EndTooltip();
            }
            a = b;
        }
        if (v == frame.beam.line && (frame.beamView || !frame.running))
            dl->AddRect(ImVec2(x(frame.beam.h)-1, y(r)-1), ImVec2(x(frame.beam.h+1)+1, y(r+1)+1), marker);
    }
    dl->AddLine(ImVec2(x(25), y(0)), ImVec2(x(25), y(rows)), IM_COL32(0,0,0,200));
    if (!vbl) for (int r : {2,194})
        dl->AddLine(ImVec2(x(0), y(r)), ImVec2(x(65), y(r)), IM_COL32(0,0,0,200));
    if (over) {
        dl->AddRect(ImVec2(x(h), y(row)), ImVec2(x(h+1), y(row+1)), ink);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            targetV = line(row);
            targetH = h;
            ImGui::OpenPopup("##timingrun");
        }
    }
    if (ImGui::BeginPopup("##timingrun")) {
        char labelText[64];
        std::snprintf(labelText, sizeof labelText, "Run to V %d, H %d", targetV, targetH);
        if (ImGui::MenuItem(labelText)) frame.runToBeam(targetV, targetH);
        ImGui::EndPopup();
    }
}

// The beam, drawn to be FOUND: a cross over the whole picture, in two tones.
// One colour is never enough here — whatever it is, an Apple II picture can
// be that colour where the beam stands (the first marker was a red-orange
// line, lost on hi-res orange). A dark edge under a bright core shows on
// both. The byte under the beam keeps a frame around it, not a fill: it is
// the byte the user wants to SEE.
void drawBeamMarker(ImDrawList* draw, ImVec2 at, ImVec2 size, const BeamPosition& beam,
                    int lines, ImU32 colour)
{
    const ImU32 edge = IM_COL32(0, 0, 0, 230);
    const auto line = [&](ImVec2 a, ImVec2 b) {
        draw->AddLine(a, b, edge, 4.0f);
        draw->AddLine(a, b, colour, 2.0f);
    };
    const auto arrow = [&](ImVec2 tip, ImVec2 b, ImVec2 c) {
        draw->AddTriangleFilled(tip, b, c, colour);
        draw->AddTriangle(tip, b, c, edge, 1.5f);
    };
    const auto label = [&](ImVec2 where, const char* text) {
        draw->AddText(ImVec2(where.x + 1.0f, where.y + 1.0f), edge, text);
        draw->AddText(where, colour, text);
    };
    char text[48];
    if (beam.vbl) {
        // Below the picture: an arrow on the bottom edge, under the cycle
        // the beam is at in its line, and how far into blanking it is.
        const float x = at.x + size.x * std::clamp(static_cast<float>(beam.h - kBeamHblCycles) + 0.5f,
                                                   0.0f, 40.0f) / 40.0f;
        const float y = at.y + size.y;
        arrow(ImVec2(x, y - 1.0f), ImVec2(x - 7.0f, y - 13.0f), ImVec2(x + 7.0f, y - 13.0f));
        std::snprintf(text, sizeof text, "VBL  V %d of %d  H %d", beam.line, lines - 1, beam.h);
        const float wide = ImGui::CalcTextSize(text).x;
        // (max first: a label wider than the picture would hand clamp a
        // high bound under its low one.)
        const float left = at.x + 2.0f;
        label(ImVec2(std::clamp(x - wide * 0.5f, left, std::max(left, at.x + size.x - wide - 2.0f)),
                     y - 15.0f - ImGui::GetTextLineHeight()), text);
        return;
    }
    const float lineH = size.y / 192.0f, byteW = size.x / 40.0f;
    const float y0 = at.y + lineH * static_cast<float>(beam.line), y1 = y0 + lineH;
    const float ym = (y0 + y1) * 0.5f;
    if (beam.column < 0) {
        // Horizontal blanking: the beam is to the LEFT of this line's first
        // byte. The line it is about to draw, and an arrow on the left edge.
        line(ImVec2(at.x, ym), ImVec2(at.x + size.x, ym));
        arrow(ImVec2(at.x + 13.0f, ym), ImVec2(at.x + 1.0f, ym - 7.0f), ImVec2(at.x + 1.0f, ym + 7.0f));
        std::snprintf(text, sizeof text, "HBL  H %d", beam.h);
        label(ImVec2(at.x + 17.0f, ym < at.y + 20.0f ? ym + 4.0f : ym - 4.0f - ImGui::GetTextLineHeight()), text);
        return;
    }
    const float x0 = at.x + byteW * static_cast<float>(beam.column), x1 = x0 + byteW;
    const float xm = (x0 + x1) * 0.5f;
    line(ImVec2(at.x, ym), ImVec2(x0 - 3.0f, ym));
    line(ImVec2(x1 + 3.0f, ym), ImVec2(at.x + size.x, ym));
    line(ImVec2(xm, at.y), ImVec2(xm, y0 - 3.0f));
    line(ImVec2(xm, y1 + 3.0f), ImVec2(xm, at.y + size.y));
    draw->AddRect(ImVec2(x0 - 3.0f, y0 - 3.0f), ImVec2(x1 + 3.0f, y1 + 3.0f), edge, 0.0f, 0, 4.0f);
    draw->AddRect(ImVec2(x0 - 3.0f, y0 - 3.0f), ImVec2(x1 + 3.0f, y1 + 3.0f), colour, 0.0f, 0, 2.0f);
}

/// "PAGE2", "TEXT", "MIXED off" — one soft-switch throw, as a programmer
/// names it. Null for the display's own band cuts, which are no switch.
} // namespace

void ScreenInspector_ImGui::render(ScreenInspectorHost& frame,
                                   bool* open, const std::function<void()>& savePng,
                                   const std::function<void()>& refreshDisplay,
                                   const std::function<void(uint16_t)>& showInListing)
{
    if (open && !*open) return;
    // Docked by the layout presets (MainWindow::applyDockLayout: the Debug
    // preset puts it on the left, beside the Debugger). This size only serves
    // a window the user has pulled out to float.
    ImGui::SetNextWindowSize(ImVec2(900, 760), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Beam Inspector###Screen Inspector", open)) { ImGui::End(); return; }

    // The display is rendered by whoever shows it first this frame; with the
    // Apple II Screen hidden behind this panel's tab, that is us. No lock
    // held here: the refresh takes the state lock itself.
    if (refreshDisplay) refreshDisplay();

    frame.capture(pixels_);
    const auto& beam = frame.beam;
    const auto& burst = frame.burst;
    const int w = frame.w, h = frame.h, frameLines = frame.frameLines;
    const bool beamView = frame.beamView, beamComposite = frame.beamComposite;
    const bool running = frame.running, cardPicture = frame.cardPicture;
    if (w <= 0 || h <= 0 || pixels_.size() / size_t(w) < size_t(h)) {
        ImGui::End();
        return;
    }
    // A card's own picture (Videoterm, VidHD, UltraTerm) is not the Apple's:
    // show it, but there is nothing to probe. The height alone does not say
    // it: an UltraTerm programmed for 24 rows of 8 lines is 192 lines too
    // (bug hunt 2026-12-09).
    const bool applePicture = !cardPicture && h == 192;

    toolgraphics::uploadRgba(texture_, pixels_.data(), w, h, false, false, w == texW_ && h == texH_);
    texW_ = w;
    texH_ = h;

    // ── Controls ─────────────────────────────────────────────────────────
    bool wantBeam = beamView;
    if (ImGui::Checkbox("Beam view", &wantBeam)) {
        frame.setBeamView(wantBeam);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The tube at THIS cycle: the frame in progress above the beam,\n"
                          "the previous frame from the beam down. Off: the last completed frame.");
    ImGui::SameLine();
    {
        ImVec4 colour = ImGui::ColorConvertU32ToFloat4(beamColour_);
        if (ImGui::ColorEdit3("##beamcolour", &colour.x,
                              ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel))
            setBeamColour(ImGui::ColorConvertFloat4ToU32(colour));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The colour of the beam's cross (it keeps a dark edge, so it shows\n"
                              "on any picture). The cross is drawn while the beam view is on,\n"
                              "and whenever the machine is stopped.");
    }
    // Every control stays on ONE row while it fits (half a window is common).
    const auto fits = [](float wide) {
        ImGui::SameLine();
        if (ImGui::GetCursorPosX() + wide > ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x)
            ImGui::NewLine();
    };
    const auto next = [&](const char* label) {
        fits(ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f);
    };
    // Zoom reads as ONE control: its label, then Fit, then the factor. With
    // Fit on the slider is greyed and shows the factor the fit chose.
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float sliderW = 100.0f;
        fits(ImGui::CalcTextSize("Zoom").x + style.ItemSpacing.x + ImGui::GetFrameHeight() +
             style.ItemInnerSpacing.x + ImGui::CalcTextSize("Fit").x + style.ItemSpacing.x + sliderW);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Zoom");
        ImGui::SameLine();
        ImGui::Checkbox("Fit", &fit_);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Size the picture to the panel, like the Apple II Screen.\nUntick to choose the zoom.");
        ImGui::SameLine();
        ImGui::BeginDisabled(fit_);
        ImGui::SetNextItemWidth(sliderW);
        ImGui::SliderFloat("##zoom", &zoom_, 1.0f, 6.0f, "x%.1f");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", fit_ ? "The factor Fit chose for this panel. Untick Fit to set your own."
                                         : "The picture's zoom (also: pinch, or Ctrl+wheel - Cmd+wheel on a Mac -\n"
                                           "over the picture).");
    }
    // Run until the beam is somewhere: the next line, the top of the next
    // frame, the start of vertical blanking. A right click on the picture
    // runs to that point.
    next("Next line");
    if (ImGui::Button("Next line")) frame.runToBeam((beam.line + 1) % frameLines, 0);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Run until the beam starts the next line (H 0), then stop.\n"
                          "Right-click the picture to run to a point of it.");
    next("Next frame");
    if (ImGui::Button("Next frame")) frame.runToBeam(0, 0);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Run until the beam is back at the top (V 0, H 0), then stop.");
    next("VBL");
    if (ImGui::Button("VBL")) frame.runToBeam(192, 0);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Run until vertical blanking starts (V 192, H 0), then stop.");
    fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("Switches").x);
    ImGui::Checkbox("Switches", &showSwitches_);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("List every video soft switch the program threw during the frame,\n"
                          "with the beam position (V, H) of each and the instruction that\n"
                          "did it. Click a row: the Debugger's listing goes to it.");
    fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("Burst").x);
    ImGui::Checkbox("Burst", &burstStrip_);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A strip beside the left edge: each line's colour burst and what the\n"
                          "monitor does with it. Blank where the burst is full and the colour as\n"
                          "usual. The readout always names the burst of the line under the mouse.\n\n%s",
                          kStripLegend);
    // The two saves, as icons at the end of the row.
    fits(2.0f * (ImGui::CalcTextSize(ICON_FA_FILE_EXPORT).x + ImGui::GetStyle().FramePadding.x * 2.0f) +
         ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::Button(ICON_FA_CAMERA "##savepng") && savePng) savePng();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Save PNG: the picture as a screenshot (F9)");
    ImGui::SameLine();
    ImGui::BeginDisabled(!applePicture);
    if (ImGui::Button(ICON_FA_FILE_EXPORT "##savefetched")) {
        status_ = frame.savePages();
        statusUntil_ = ImGui::GetTime() + 10.0;
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Save the pages as the beam fetched them (no key).\n"
                          "The video pages built from what the beam read: every byte from the\n"
                          "page its screen position displayed, with what RAM held at that moment.\n"
                          "One file per page the frame used: hi-res (8 KB), text / lo-res (1 KB),\n"
                          "and their AUX halves for 80 columns and the double modes, in the\n"
                          "screenshots folder. They open in the Paint editor and in any Apple II tool.%s%s",
                          status_.empty() ? "" : "\n\nLast save: ", status_.c_str());
    if (applePicture) {
        constexpr const char* pages[] = {"Picture", "Display + HBL", "Full VBL"};
        for (int page = 0; page < 3; ++page) {
            const char* title = pages[page];
            fits(ImGui::CalcTextSize(title).x + ImGui::GetFrameHeightWithSpacing());
            ImGui::RadioButton(title, &timingPage_, page);
        }
        ImGui::NewLine();
        const float left = ImGui::GetCursorPosX();
        auto swatch = [&](ImU32 colour, const char* name) {
            if (ImGui::GetCursorPosX() > left &&
                ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(name).x + ImGui::GetTextLineHeight())
                ImGui::NewLine();
            legendSwatch(colour, name);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n\n%s", timingPage_ == 0 ? kEdgesLegend :
                    "Raw switch cycles. Upper stripe: mode. Lower: PAGE latch. White: switch.\n"
                    "Display wraps the last two VBL lines above V0 and includes V192-193 below.\n"
                    "Hover for V/H. Right-click to run to a cycle.", kStripLegend);
        };
        for (const auto& m : kModeColours) swatch(m.colour, m.mode);
        swatch(kPage1Colour, "Page 1");
        swatch(kPage2Colour, "Page 2");
        swatch(kSplitColour, "Switch");
        ImGui::NewLine();
    }
    // What the last save did, for ten seconds (and in the button's tooltip
    // for good): a status line that stayed cost the picture a line for ever.
    if (!status_.empty() && ImGui::GetTime() < statusUntil_) ImGui::TextDisabled("%s", status_.c_str());

    const float switchesH = showSwitches_ && applePicture
        ? ImGui::GetTextLineHeightWithSpacing() * 8.0f + 8.0f : 0.0f;
    if (applePicture && timingPage_ != 0) {
        ImGui::BeginChild("##timing", ImVec2(0, -switchesH), true, ImGuiWindowFlags_HorizontalScrollbar);
        drawTiming(frame, timingPage_ == 2, fit_, zoom_, runLine_, runColumn_, beamColour_);
        ImGui::EndChild();
    } else {
    // The readout sits ABOVE the picture so it stays visible whatever the
    // window's height; it describes the picture drawn below it, so its lines
    // are reserved here and filled once the picture's geometry is known.
    // Two lines when the panel is wide enough for the Pixel and Memory
    // readouts side by side, three otherwise — decided by the WIDTH alone,
    // against the longest line either can print, so the picture never moves
    // when the mouse enters it.
    bool oneProbeLine = false;
    bool oneBurstLine = false;
    float readoutLineH = 0.0f;
    {
        ToolFont mono(frame.mono);
        const char* widest = "Pixel   X 559 of 0-559   Y 191   DLORES, page 2 (MIXED on)   "
                             "Memory  $2000 (aux) = $FF 'W'   byte 39 of the line, bit 6";
        oneProbeLine = ImGui::CalcTextSize(widest).x <= ImGui::GetContentRegionAvail().x;
        // The longest of each part (BurstMonitor.cpp: the line's number, the
        // longest monitor name and state, the "colour back" tail): the sample
        // without them was ~40 characters short, and a panel that wide cut the
        // line where colour returns (bug hunt pass 9).
        const char* widestBurst = "Burst 191   2 of 4 (H15-16), phase stepped twice, decoder OUT of step   "
                                  "Monitor NTSC killer (AppleColor IIe model): R-Y cancelled (delay line: "
                                  "in-step + out-of-step line), colour back at line 191";
        oneBurstLine = ImGui::CalcTextSize(widestBurst).x <= ImGui::GetContentRegionAvail().x;
        readoutLineH = ImGui::GetTextLineHeightWithSpacing();
    }
    const ImVec2 readoutAt = ImGui::GetCursorPos();
    // Pixel + Memory, then the line's burst + the monitor, then the frame.
    const float readoutLines = (oneProbeLine ? 2.0f : 3.0f) + (oneBurstLine ? 1.0f : 2.0f) + 1.0f;
    ImGui::Dummy(ImVec2(0.0f, readoutLineH * readoutLines - ImGui::GetStyle().ItemSpacing.y));

    // ── The picture, with the mode gutter on its left ────────────────────
    // 280 x 192 Apple pixels at zoom 1, whatever the framebuffer's width.
    // The mode gutter is 26 px; the burst strip, when on, 16 more after it.
    const float stripX = 28.0f, stripW = 16.0f;
    const float gutterW = burstStrip_ ? stripX + stripW + 4.0f : 30.0f, bandH = 30.0f;
    ImGui::BeginChild("##picture", ImVec2(0, switchesH > 0.0f ? -switchesH : 0.0f), true,
                      ImGuiWindowFlags_HorizontalScrollbar);
    if (fit_) {
        // The largest picture the panel holds, edges included.
        const ImVec2 room = ImGui::GetContentRegionAvail();
        zoom_ = std::clamp(std::min((room.x - gutterW) / 280.0f, (room.y - bandH) / 192.0f), 1.0f, 12.0f);
    }
    // Two-finger pinch / Ctrl+wheel (PinchZoom.h): leaves Fit and zooms about
    // the fingers — the point under them stays put, the child scrolls. A
    // smart magnify (two-finger double tap) goes back to Fit.
    {
        pom2::pinch::Gesture pg;
        const ImVec2 wmin = ImGui::GetWindowPos();
        const ImVec2 wmax(wmin.x + ImGui::GetWindowSize().x, wmin.y + ImGui::GetWindowSize().y);
        if (pom2::pinchZoomTake(wmin, wmax, pg)) {
            if (pg.fit) {
                fit_ = true;
            } else {
                const float before = zoom_;
                fit_  = false;
                zoom_ = std::clamp(zoom_ * pg.factor(), 1.0f, 12.0f);
                const float k = zoom_ / before;
                const ImVec2 c = ImGui::GetCursorScreenPos();
                ImGui::SetScrollX(ImGui::GetScrollX() + (pg.focal.x - (c.x + gutterW)) * (k - 1.0f));
                ImGui::SetScrollY(ImGui::GetScrollY() + (pg.focal.y - (c.y + bandH)) * (k - 1.0f));
            }
        }
    }
    const ImVec2 size(280.0f * zoom_, 192.0f * zoom_);
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    const ImVec2 origin(corner.x, corner.y + bandH);
    const ImVec2 at(origin.x + gutterW, origin.y);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (applePicture) {
        // The band on top is ONE line read byte by byte — the line under the
        // mouse, kept when the mouse leaves: mode, page, and a white mark on
        // each byte where a switch is thrown. Under it, dimmer, the bytes
        // where ANY line of the frame is split.
        // Until the mouse has chosen a line, read the first split one: that
        // is the line a newcomer to the panel wants explained.
        if (!bandChosen_) {
            bandLine_ = 0;
            for (int y = 0; y < 192; ++y)
                if (frame.splitInside(y)) { bandLine_ = y; break; }
        }
        const float byteW = size.x / 40.0f;
        const std::array<bool, 40> here = frame.splitColumns(bandLine_);
        const std::array<bool, 40> anywhere = frame.splitColumns(-1);
        for (int c = 0; c < 40; ++c) {
            const ScreenInspectorHost::State s = frame.at(bandLine_, c);
            const ScreenProbe p = probeAt(s, bandLine_, (static_cast<double>(c) + 0.5) / 40.0);
            const float x0 = at.x + byteW * static_cast<float>(c);
            draw->AddRectFilled(ImVec2(x0, corner.y), ImVec2(x0 + byteW - 1.0f, corner.y + 10.0f), modeColour(p.mode));
            draw->AddRectFilled(ImVec2(x0, corner.y + 11.0f), ImVec2(x0 + byteW - 1.0f, corner.y + 18.0f),
                                p.page2 ? kPage2Colour : kPage1Colour);
            if (here[static_cast<std::size_t>(c)])
                draw->AddRectFilled(ImVec2(x0 - 1.0f, corner.y), ImVec2(x0 + 2.0f, corner.y + 24.0f), kSplitColour);
            else if (anywhere[static_cast<std::size_t>(c)])
                draw->AddRectFilled(ImVec2(x0 - 1.0f, corner.y + 20.0f), ImVec2(x0 + 2.0f, corner.y + 24.0f),
                                    IM_COL32(150, 150, 150, 255));
        }
        // Which line the band reads: a tick in the gutter's corner side.
        const float ly = origin.y + size.y * (static_cast<float>(bandLine_) + 0.5f) / 192.0f;
        draw->AddTriangleFilled(ImVec2(at.x - 1.0f, ly), ImVec2(at.x - 5.0f, ly - 4.0f),
                                ImVec2(at.x - 5.0f, ly + 4.0f), IM_COL32(255, 255, 0, 255));
    }
    if (applePicture) {
        // Three stripes per line: the mode, the page, and a white mark where
        // a switch is thrown INSIDE the line's 40 bytes.
        const float lineH = size.y / 192.0f;
        for (int y = 0; y < 192; ++y) {
            const ScreenInspectorHost::State s = frame.at(y, 0);
            const ScreenProbe p = probeAt(s, y, 0.0);
            const float y0 = origin.y + lineH * static_cast<float>(y);
            draw->AddRectFilled(ImVec2(origin.x, y0), ImVec2(origin.x + 12.0f, y0 + lineH), modeColour(p.mode));
            draw->AddRectFilled(ImVec2(origin.x + 13.0f, y0), ImVec2(origin.x + 20.0f, y0 + lineH),
                                p.page2 ? kPage2Colour : kPage1Colour);
            if (frame.splitInside(y))
                draw->AddRectFilled(ImVec2(origin.x + 21.0f, y0), ImVec2(origin.x + 26.0f, y0 + lineH), kSplitColour);
        }
    }
    if (applePicture && burstStrip_) {
        // The burst strip: blank for a full burst in colour; otherwise shapes
        // (kStripLegend), so a reader who cannot tell the colours apart
        // still reads it. Not applicable (mono, RGB card): an X across it.
        const float lineH = size.y / 192.0f;
        const float x0 = origin.x + stripX;
        draw->AddRectFilled(ImVec2(x0, origin.y), ImVec2(x0 + stripW, origin.y + size.y), kStripGround);
        if (!burst.computed()) {
            draw->AddLine(ImVec2(x0, origin.y), ImVec2(x0 + stripW, origin.y + size.y), kStripKilled, 1.0f);
            draw->AddLine(ImVec2(x0 + stripW, origin.y), ImVec2(x0, origin.y + size.y), kStripKilled, 1.0f);
        } else {
            for (int y = 0; y < 192; ++y) {
                const auto i = static_cast<std::size_t>(y);
                const float y0 = origin.y + lineH * static_cast<float>(y), y1 = y0 + std::max(1.0f, lineH);
                const int missing = kBurstStates - burst.line(y).states();
                if (missing > 0)
                    draw->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + 7.0f * static_cast<float>(missing) / kBurstStates, y1),
                                        kStripMissing);
                const float m = x0 + 8.0f;        // the monitor's 6 px
                switch (burst.chroma[i]) {
                    case LineChroma::Normal: break;
                    case LineChroma::Killed:
                        draw->AddRectFilled(ImVec2(m, y0), ImVec2(m + 6.0f, y1), kStripKilled); break;
                    case LineChroma::Reduced:
                        draw->AddRectFilled(ImVec2(m, y0), ImVec2(m + 3.0f, y1), kStripKilled); break;
                    case LineChroma::VInverted:
                        draw->AddRectFilled(ImVec2(m, y0), ImVec2(m + 2.0f, y1), kStripInverted);
                        draw->AddRectFilled(ImVec2(m + 4.0f, y0), ImVec2(m + 6.0f, y1), kStripInverted); break;
                    case LineChroma::VCancelled:
                        draw->AddRectFilled(ImVec2(m + 2.0f, y0), ImVec2(m + 4.0f, y1), kStripInverted); break;
                }
                if (burst.palCircuit && burst.colour[i].relative < 0)
                    draw->AddRectFilled(ImVec2(x0 + 14.5f, y0), ImVec2(x0 + stripW, y1), kStripOutStep);
            }
        }
        // The strip names itself under the pointer.
        const ImVec2 mp = ImGui::GetIO().MousePos;
        if (ImGui::IsWindowHovered() && mp.x >= x0 && mp.x < x0 + stripW && mp.y >= origin.y &&
            mp.y < origin.y + size.y) {
            const int y = std::clamp(static_cast<int>((mp.y - origin.y) / lineH), 0, 191);
            char a[192], b[192];
            describeBurstLine(burst, y, a, sizeof a);
            describeMonitorLine(burst, y, b, sizeof b);
            ImGui::SetTooltip("Line %d\n%s\n%s\n\n%s", y, a, b, kStripLegend);
        }
    }
    ImGui::SetCursorScreenPos(at);
    ImGui::Image(static_cast<ImTextureID>(texture_), size);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // Where the beam is. With the beam view on the picture IS the tube at
    // this cycle; with it off the picture is the last whole frame, and the
    // cross still says where the stopped machine stands in the next one.
    if (applePicture && (beamView || !running))
        drawBeamMarker(draw, at, size, beam, frameLines, beamColour_);
    // Right click: run until the beam gets to that byte.
    if (applePicture && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && size.x > 0) {
        runLine_   = std::clamp(static_cast<int>((mouse.y - at.y) / size.y * 192.0f), 0, 191);
        runColumn_ = std::clamp(static_cast<int>((mouse.x - at.x) / size.x * 40.0f), 0, 39);
        ImGui::OpenPopup("##runtobeam");
    }
    if (ImGui::BeginPopup("##runtobeam")) {
        char item[80];
        std::snprintf(item, sizeof item, "Run until the beam is here  (V %d, H %d)",
                      runLine_, runColumn_ + kBeamHblCycles);
        if (ImGui::MenuItem(item)) frame.runToBeam(runLine_, runColumn_ + kBeamHblCycles);
        std::snprintf(item, sizeof item, "Run to the first byte of line %d  (H %d)", runLine_, kBeamHblCycles);
        if (ImGui::MenuItem(item)) frame.runToBeam(runLine_, kBeamHblCycles);
        std::snprintf(item, sizeof item, "Run to the start of line %d  (H 0, in blanking)", runLine_);
        if (ImGui::MenuItem(item)) frame.runToBeam(runLine_, 0);
        ImGui::Separator();
        ImGui::TextDisabled("Stops at the first instruction that starts at or\nafter that cycle: up to one instruction past it.");
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    const ImVec2 afterPicture = ImGui::GetCursorPos();
    ImGui::SetCursorPos(readoutAt);

    // ── Readout ──────────────────────────────────────────────────────────
    {
        ToolFont mono(frame.mono);
        // The probe first: it moves the top edge's line, which the Beam
        // line names.
        const bool probing = applePicture && hovered && size.x > 0 && size.y > 0;
        char pixelText[96] = {0}, memoryText[96] = {0};
        if (probing) {
            const double fx = std::clamp(static_cast<double>((mouse.x - at.x) / size.x), 0.0, 0.999999);
            const int y = std::clamp(static_cast<int>((mouse.y - at.y) / size.y * 192.0f), 0, 191);
            bandLine_ = y;      // the band on top reads this line from now on
            bandChosen_ = true;
            // The switches of THAT byte: a line can change mode or page inside.
            const ScreenInspectorHost::State s = frame.at(y, static_cast<int>(fx * 40.0));
            const ScreenProbe p = probeAt(s, y, fx);
            const auto value = frame.fetchedByte(y, p.address, p.aux);
            std::snprintf(pixelText, sizeof pixelText, "Pixel   X %3d of 0-%d   Y %3d   %s, page %d%s",
                          p.x, p.xMax, y, p.mode, p.page2 ? 2 : 1,
                          s.mixedMode && !s.textMode ? " (MIXED on)" : "");
            char what[48];
            if (p.bit >= 0)
                std::snprintf(what, sizeof what, "byte %d of the line, bit %d", p.byteColumn, p.bit);
            else
                std::snprintf(what, sizeof what, "row %d, column %d", p.row, p.byteColumn);
            const char printable = static_cast<char>(value & 0x7F);
            if (p.bit < 0 && std::strncmp(p.mode, "TEXT", 4) == 0 && printable >= 0x20 && printable < 0x7F)
                std::snprintf(memoryText, sizeof memoryText, "Memory  $%04X%s = $%02X '%c'   %s",
                              p.address, p.aux ? " (aux)" : "", value, printable, what);
            else
                std::snprintf(memoryText, sizeof memoryText, "Memory  $%04X%s = $%02X   %s",
                              p.address, p.aux ? " (aux)" : "", value, what);
            // Outline the byte under the mouse.
            const float bx = at.x + size.x * static_cast<float>(p.byteColumn) / 40.0f;
            const float by = at.y + size.y * static_cast<float>(y) / 192.0f;
            ImGui::GetForegroundDrawList()->AddRect(
                ImVec2(bx, by), ImVec2(bx + size.x / 40.0f, by + size.y / 192.0f),
                IM_COL32(255, 255, 0, 200));
        }
        if (beam.vbl)      ImGui::Text("Beam    V %3d  H %2d   vertical blanking", beam.line, beam.h);
        else if (beam.hbl) ImGui::Text("Beam    V %3d  H %2d   horizontal blanking", beam.line, beam.h);
        else               ImGui::Text("Beam    V %3d  H %2d   on byte %d", beam.line, beam.h, beam.column);
        // Which line the top edge reads — live, so it stays on view; what
        // the edges are is in the Legend.
        if (applePicture) {
            ImGui::SameLine();
            ImGui::TextDisabled("   top edge: line %d", bandLine_);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kEdgesLegend);
        }
        if (!applePicture) {
            ImGui::TextDisabled("A card's own picture is on screen: nothing to probe.");
            if (!oneProbeLine) ImGui::TextUnformatted("");
        } else if (probing) {
            if (oneProbeLine) {
                ImGui::Text("%s   %s", pixelText, memoryText);
            } else {
                ImGui::TextUnformatted(pixelText);
                ImGui::TextUnformatted(memoryText);
            }
        } else if (oneProbeLine) {
            ImGui::TextDisabled("Pixel, Memory   move the mouse over the picture: the byte the beam read there");
        } else {
            ImGui::TextDisabled("Pixel   move the mouse over the picture");
            ImGui::TextDisabled("Memory  the byte the beam read there, and its address");
        }
        // The line's colour burst and the monitor's answer (the renderer's
        // own record: BurstMonitor.h), then the frame's summary.
        const auto modelTip = [&] {
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n\n%s", kBurstNote, monitorModelNote(burst));
        };
        // The line: the one under the mouse, else the one the top edge reads
        // (the line last under the mouse, or the frame's first split line).
        char burstText[192] = {0}, monitorText[192] = {0}, frameText[320] = {0};
        const int burstLine = applePicture ? bandLine_ : 0;
        describeBurstLine(burst, burstLine, burstText, sizeof burstText);
        describeMonitorLine(burst, burstLine, monitorText, sizeof monitorText);
        if (applePicture) {
            // "Burst   ...": the line's number after the word.
            const std::string b = std::string(burstText).insert(5, " " + std::to_string(burstLine));
            std::snprintf(burstText, sizeof burstText, "%s", b.c_str());
        }
        if (oneBurstLine) {
            ImGui::Text("%s   %s", burstText, monitorText);
            modelTip();
        } else {
            ImGui::TextUnformatted(burstText);
            modelTip();
            ImGui::TextUnformatted(monitorText);
            modelTip();
        }
        describeBurstFrame(burst, frameText, sizeof frameText);
        ImGui::TextUnformatted(frameText);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s\n\n%s\n\n%s", frameText, kBurstNote, monitorModelNote(burst));
    }
    ImGui::SetCursorPos(afterPicture);
    ImGui::Dummy(ImVec2(0.0f, 0.0f));   // an item, so the cursor move is legal

    }

    // ── The frame's soft-switch throws ───────────────────────────────────
    // What the gutter and the band draw, as a list a program can be checked
    // against: each throw with the V and H of the access that made it, the
    // byte of the line it takes effect from — the PAINTER's own figure,
    // which differs by switch (Apple2Display::eventByteColumn) — and the
    // instruction that made it.
    if (switchesH > 0.0f) {
        Cpu6502Set isa = Cpu6502Set::Nmos6502;
        const auto thrown = frame.switches(codeScratch_, isa);
        ToolFont mono(frame.mono);
        bool openMenu = false;
        ImGui::BeginChild("##switches", ImVec2(0, 0), true);
        ImGui::TextDisabled("%s", beamComposite
            ? "Before the beam: this frame. From the beam onward: the previous frame."
            : running ? "The last complete frame."
                      : "The last COMPLETE frame - tick Beam view for the one in progress.");
        if (thrown.empty()) {
            ImGui::TextDisabled("No video soft switch was thrown.");
        } else if (ImGui::BeginTable("##switchlist", 5, ImGuiTableFlags_SizingFixedFit |
                                     ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("V");
            ImGui::TableSetupColumn("H");
            ImGui::TableSetupColumn("from byte");
            ImGui::TableSetupColumn("switch");
            ImGui::TableSetupColumn("thrown by", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            ImGuiListClipper clip;
            clip.Begin(static_cast<int>(thrown.size()));
            while (clip.Step())
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                    const auto& e = thrown[static_cast<std::size_t>(i)];
                    const int from = e.from;
                    const int eh = e.h;
                    const bool visible = e.scanline < 192;
                    const bool known = e.pc >= 0;
                    ImGui::PushID(i);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    char v[16];
                    std::snprintf(v, sizeof v, "%3d", e.scanline);
                    if (ImGui::Selectable(v, visible && e.scanline == bandLine_,
                                          ImGuiSelectableFlags_SpanAllColumns)) {
                        if (visible) { bandLine_ = e.scanline; bandChosen_ = true; }
                        if (known && showInListing) showInListing(static_cast<uint16_t>(e.pc));
                    }
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                        menuPc_ = known ? e.pc : -1;
                        menuLine_ = e.scanline;
                        menuH_ = eh;
                        openMenu = true;
                    }
                    ImGui::TableNextColumn();
                    ImGui::Text("%2d", eh);
                    ImGui::TableNextColumn();
                    if (!visible)        ImGui::TextDisabled("-");
                    else if (from <= 0)  ImGui::TextUnformatted("whole line");
                    else if (from >= 40) ImGui::TextUnformatted("next line");
                    else                 ImGui::Text("%d", from);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(e.label);
                    ImGui::TableNextColumn();
                    if (!known) {
                        ImGui::TextDisabled("-");
                    } else {
                        int len = 1;
                        const std::string text = disassemble6502(codeScratch_.data(),
                            static_cast<uint16_t>(e.pc), len, isa);
                        ImGui::Text("$%04X  %s", e.pc, text.c_str());
                    }
                    ImGui::PopID();
                }
            ImGui::EndTable();
        }
        // One menu for the list, on the throw the click chose.
        if (openMenu) ImGui::OpenPopup("##switchmenu");
        if (ImGui::BeginPopup("##switchmenu")) {
            char item[64];
            std::snprintf(item, sizeof item, "Show $%04X in the Debugger's listing",
                          menuPc_ >= 0 ? menuPc_ : 0);
            if (ImGui::MenuItem(item, nullptr, false, menuPc_ >= 0 && showInListing))
                showInListing(static_cast<uint16_t>(menuPc_));
            std::snprintf(item, sizeof item, "Run until the beam is there  (V %d, H %d)",
                          menuLine_ < 0 ? 0 : menuLine_, menuH_);
            if (ImGui::MenuItem(item, nullptr, false, menuLine_ >= 0))
                frame.runToBeam(menuLine_, menuH_);
            ImGui::EndPopup();
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

} // namespace pom2

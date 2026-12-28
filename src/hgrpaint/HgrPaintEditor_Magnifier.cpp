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

// HgrPaintEditor_Magnifier.cpp — the views that show the WHOLE page beside a
// zoomed canvas: the Navigator thumbnail of the tool panel, and the magnifier
// (2026-12-28), which splits the canvas area into the zoomed canvas, where one
// draws, and the page at a whole number of points a dot. Both show the
// canvas's own texture with the visible part framed, and a click or a drag
// there moves the canvas. Nothing is drawn on the page from here: the tools
// know one canvas.
//
// Portable (shared with POM1): ImGui and the host seam only.

#include "HgrPaintEditor.h"
#include "HgrPaintEditorTables.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr int kMagnifierRung = 5;   // kZoomLadder: 8x, where one dot is easy to hit
}

float hgrpaint::HgrPaintEditor::clampMagnifierSplit(float share)
{
    return std::isfinite(share) ? std::clamp(share, 0.25f, 0.8f) : 0.6f;
}

// The page in a w x h box at the cursor, the visible part framed; a click or a
// drag recentres the canvas (pendingScroll, applied at its next draw). Reads
// the scroll metrics the canvas left when it was last drawn.
void hgrpaint::HgrPaintEditor::pageOverview(const char* id, float w, float h)
{
    const ImVec2 lo = ImGui::GetCursorScreenPos();
    // InvisibleButton (not Dummy): it captures the mouse so a click/drag pans the
    // view instead of moving the editor window (same fix as the canvas).
    ImGui::InvisibleButton(id, ImVec2(w, h));
    const bool active = ImGui::IsItemActive();
    const ImVec2 hi(lo.x + w, lo.y + h);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(lo, hi, IM_COL32(0, 0, 0, 255));
    // A hostless editor (headless/test embedding) has no texture to show; the
    // black rect above is then the whole view rather than a null deref.
    if (host) dl->AddImage(host->textureToImTexture(texture), lo, hi);
    dl->AddRect(lo, hi, IM_COL32(160, 160, 160, 255));

    // Nothing to frame, nor to move, while the canvas shows the whole page.
    if (canvasScale <= 0.0f || (canvasScrollMaxX <= 1.0f && canvasScrollMaxY <= 1.0f)) return;
    const auto toX = [&](float lx) { return lo.x + std::clamp(lx / kHiresWidth, 0.0f, 1.0f) * w; };
    const auto toY = [&](float ly) { return lo.y + std::clamp(ly / kHiresHeight, 0.0f, 1.0f) * h; };
    dl->AddRect(ImVec2(toX(canvasScrollX / canvasScale), toY(canvasScrollY / canvasScaleY)),
                ImVec2(toX((canvasScrollX + canvasViewW) / canvasScale),
                       toY((canvasScrollY + canvasViewH) / canvasScaleY)),
                IM_COL32(255, 255, 0, 230), 0, 0, 1.5f);

    // Driven by the button's active (held) state, and clamped, so dragging past
    // the edge still pans to the page's border.
    if (active) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        centreCanvasOn(std::clamp((m.x - lo.x) / w, 0.0f, 1.0f) * kHiresWidth,
                       std::clamp((m.y - lo.y) / h, 0.0f, 1.0f) * kHiresHeight);
    }
}

void hgrpaint::HgrPaintEditor::centreCanvasOn(float x, float y)
{
    pendingScrollX = std::clamp(x * canvasScale  - canvasViewW * 0.5f, 0.0f, canvasScrollMaxX);
    pendingScrollY = std::clamp(y * canvasScaleY - canvasViewH * 0.5f, 0.0f, canvasScrollMaxY);
}

// The thumbnail in the LEFT tool panel, only when the page overflows the
// canvas, and not beside the magnifier, which shows the same thing larger.
void hgrpaint::HgrPaintEditor::renderMinimap()
{
    if (canvasScale <= 0.0f || overviewShown_) return;
    if (canvasScrollMaxX <= 1.0f && canvasScrollMaxY <= 1.0f) return;
    // As wide as the side panel (which follows the UI zoom).
    const float w = std::max(ImGui::GetContentRegionAvail().x, 32.0f);
    ImGui::TextDisabled("Navigator");
    pageOverview("##hgrminimap", w, w * static_cast<float>(kHiresHeight) / static_cast<float>(kHiresWidth));
}

// On: out of Fit, which would show the page twice, to 8x or the closer rung
// already in use, about the middle of what was visible. Off: back to Fit if it
// was on, else the zoom stays.
void hgrpaint::HgrPaintEditor::setMagnifier(bool on)
{
    if (on == magnifier_) return;
    magnifier_ = on;
    if (!on) {
        if (fitBeforeMagnifier_) wantFit = true;
        return;
    }
    fitBeforeMagnifier_ = fitToWindow;
    fitToWindow = false;
    zoomIdx = std::max(zoomIdx, kMagnifierRung);
    centreOnZoom_ = canvasScale > 0.0f;
    if (!centreOnZoom_) return;        // never drawn yet
    centreX_ = (canvasScrollX + std::min(canvasViewW, kHiresWidth * canvasScale) * 0.5f) / canvasScale;
    centreY_ = (canvasScrollY + std::min(canvasViewH, kHiresHeight * canvasScaleY) * 0.5f) / canvasScaleY;
}

// The canvas has its size at the magnifier's zoom now: centre it there, once.
void hgrpaint::HgrPaintEditor::centreAfterZoom()
{
    if (!centreOnZoom_) return;
    centreOnZoom_ = false;
    canvasScrollMaxX = std::max(0.0f, kHiresWidth * canvasScale - canvasViewW);
    canvasScrollMaxY = std::max(0.0f, kHiresHeight * canvasScaleY - canvasViewH);
    centreCanvasOn(centreX_, centreY_);
}

// The canvas area: the canvas alone, or the magnifier's two panes with a bar
// to drag between them. Side by side when there is width for it, else the
// page under the canvas; too small for two, the canvas alone.
void hgrpaint::HgrPaintEditor::renderCanvasArea()
{
    const ImVec2 area = ImGui::GetContentRegionAvail();
    const float em = ImGui::GetFontSize();
    const float bar = std::max(6.0f, std::round(em * 0.4f));
    const bool beside = area.x >= em * 40.0f;
    const float along = (beside ? area.x : area.y) - bar;
    overviewShown_ = magnifier_ && area.x >= em * 12.0f && along >= em * 16.0f;
    if (!overviewShown_) {
        renderCanvas();
        centreAfterZoom();
        return;
    }

    const float first = std::floor(along * magnifierSplit_);
    const ImVec2 at0 = ImGui::GetCursorScreenPos();
    renderCanvas(beside ? first : area.x, beside ? area.y : first);
    centreAfterZoom();

    const ImVec2 barAt(at0.x + (beside ? first : 0.0f), at0.y + (beside ? 0.0f : first));
    ImGui::SetCursorScreenPos(barAt);
    const ImVec2 barSize(beside ? bar : area.x, beside ? area.y : bar);
    ImGui::InvisibleButton("##hgrsplit", barSize);
    const bool held = ImGui::IsItemActive();
    if (held || ImGui::IsItemHovered())
        ImGui::SetMouseCursor(beside ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
    if (held) {
        // From the pointer, not its deltas: the bar stays under it at the ends.
        const ImVec2 m = ImGui::GetIO().MousePos;
        const float at = beside ? m.x - at0.x : m.y - at0.y;
        magnifierSplit_ = clampMagnifierSplit((at - bar * 0.5f) / along);
    }
    ImGui::GetWindowDrawList()->AddRectFilled(
        ImVec2(barAt.x + (beside ? bar * 0.5f - 1.0f : 0.0f), barAt.y + (beside ? 0.0f : bar * 0.5f - 1.0f)),
        ImVec2(barAt.x + (beside ? bar * 0.5f + 1.0f : barSize.x), barAt.y + (beside ? barSize.y : bar * 0.5f + 1.0f)),
        ImGui::GetColorU32(held ? ImGuiCol_SeparatorActive
                                : ImGui::IsItemHovered() ? ImGuiCol_SeparatorHovered : ImGuiCol_Separator));

    ImGui::SetCursorScreenPos(ImVec2(barAt.x + (beside ? bar : 0.0f), barAt.y + (beside ? 0.0f : bar)));
    const float paneW = beside ? along - first : area.x, paneH = beside ? area.y : along - first;
    // Drawn after the canvas, so it shows the same texture of the same frame.
    if (ImGui::BeginChild("hgroverview", ImVec2(paneW, paneH), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        const float fit = std::min(paneW / kHiresWidth, paneH / kHiresHeight);
        const float k = fit >= 1.0f ? std::floor(fit) : fit;   // even dots whenever they fit
        const float w = kHiresWidth * k, h = kHiresHeight * k;
        ImGui::SetCursorPos(ImVec2(std::floor((paneW - w) * 0.5f), std::floor((paneH - h) * 0.5f)));
        pageOverview("##hgroverviewimg", w, h);
    }
    ImGui::EndChild();
}

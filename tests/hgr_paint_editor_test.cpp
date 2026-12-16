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

// The HGR Paint editor's own strokes and canvas, without a GL context
// (ImGui runs headless: no renderer, nothing drawn) — 2026-12-16.
//
//   1. The white pen on a lone lit dot ($2000 = $88: one orange dot) turns
//      it white by lighting its pair partner; on an unlit dot it lights
//      exactly one; a dot the stroke lit itself is never thickened when the
//      drag passes over it again.
//   2. A floating paste held at the edge of a zoomed view scrolls the view,
//      as a drawing drag does, and the clip stays under the pointer.

#include "hgrpaint/HgrPaintEditor.h"
#include "hgrpaint/HgrPaintModel.h"

#include "imgui.h"

#include <cstdio>
#include <string>

namespace hgrpaint {

struct HgrPaintEditorTestAccess {
    using E = HgrPaintEditor;
    static std::vector<uint8_t>& shadow(E& e) { return e.shadow; }
    static void begin(E& e) { e.beginStroke(); }
    static void commit(E& e) { e.commitStroke(); }
    static void brush(E& e, int x, int y, HgrColor c) { e.paintBrush(x, y, c); }
    static void line(E& e, int x0, int y0, int x1, int y1, HgrColor c) { e.paintLine(x0, y0, x1, y1, c); }
    static void undo(E& e) { e.doUndo(); }
    static void pasteSetup(E& e)
    {
        e.clip = PaintClip{};
        e.clip.w = 14;
        e.clip.h = 8;
        e.clip.px.assign(14 * 8, HgrColor::White);
        e.pasting = true;
        e.pasteX = e.pasteY = 0;
        e.fitToWindow = false;
        e.zoomIdx = 5;                 // 8x: a 2240 x 1536 canvas
    }
    static void canvas(E& e) { e.renderCanvas(); }
    static float scrollX(const E& e) { return e.canvasScrollX; }
    static int pasteX(const E& e) { return e.pasteX; }
};

} // namespace hgrpaint

namespace {

int g_failures = 0;
void fail(const std::string& what) { std::printf("FAIL: %s\n", what.c_str()); ++g_failures; }

using TA = hgrpaint::HgrPaintEditorTestAccess;
using hgrpaint::HgrColor;

void testWhitePen()
{
    // $2000 = $88: dot 3 lit, palette 1 — an orange dot alone.
    {
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::shadow(e)[0] = 0x88;
        if (hgrpaint::colorAt(TA::shadow(e).data(), 3, 0) != HgrColor::Orange)
            fail("$88 does not read as one orange dot");
        TA::begin(e);
        TA::brush(e, 3, 0, HgrColor::White);
        TA::commit(e);
        if (TA::shadow(e)[0] != 0x8C)
            fail("white pen on a lone orange dot: $2000 = " +
                 std::to_string(TA::shadow(e)[0]) + " (want $8C = 140: dots 2 and 3, white)");
        TA::undo(e);
        if (TA::shadow(e)[0] != 0x88) fail("undo did not bring the orange dot back");
        // The other column of the pair: dot 2 alone (violet/blue side).
        TA::shadow(e)[0] = 0x84;
        TA::begin(e);
        TA::brush(e, 2, 0, HgrColor::White);
        TA::commit(e);
        if (TA::shadow(e)[0] != 0x8C) fail("white pen on dot 2 alone did not light dot 3");
        // Across a byte: dot 7 (bit 0 of byte 1) pairs with dot 6.
        TA::shadow(e)[0] = 0x00;
        TA::shadow(e)[1] = 0x01;
        TA::begin(e);
        TA::brush(e, 7, 0, HgrColor::White);
        TA::commit(e);
        if (TA::shadow(e)[0] != 0x40 || TA::shadow(e)[1] != 0x01)
            fail("white pen on dot 7 alone did not light dot 6 in the byte before");
    }
    // An unlit dot takes exactly one dot.
    {
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::begin(e);
        TA::brush(e, 3, 0, HgrColor::White);
        TA::commit(e);
        if (TA::shadow(e)[0] != 0x08) fail("white pen on an unlit dot did not light exactly one dot");
    }
    // A drag that comes back over its own dots does not thicken them: down
    // a column, back up it, and the pointer resting on one dot.
    {
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::begin(e);
        TA::brush(e, 3, 0, HgrColor::White);
        TA::line(e, 3, 0, 3, 5, HgrColor::White);
        TA::line(e, 3, 5, 3, 0, HgrColor::White);
        TA::line(e, 3, 0, 3, 0, HgrColor::White);
        TA::commit(e);
        for (int y = 0; y <= 5; ++y) {
            const int off = hgrpaint::hgrByteOffset(3, y);
            if (TA::shadow(e)[off] != 0x08)
                fail("the stroke thickened its own dot at row " + std::to_string(y));
        }
        // A second stroke over the same, now pre-existing, lone dots: white.
        TA::begin(e);
        TA::brush(e, 3, 2, HgrColor::White);
        TA::commit(e);
        if (TA::shadow(e)[hgrpaint::hgrByteOffset(3, 2)] != 0x0C)
            fail("a second click on a lone dot did not turn it white");
    }
    // A dot with a lit neighbour is already white or part of a run: unchanged.
    {
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::shadow(e)[0] = 0x18;           // dots 3 and 4: white
        TA::begin(e);
        TA::brush(e, 3, 0, HgrColor::White);
        TA::commit(e);
        if (TA::shadow(e)[0] != 0x18) fail("white pen on a white pair changed it");
    }
}

void frame(hgrpaint::HgrPaintEditor& e, ImVec2 mouse)
{
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(mouse.x, mouse.y);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(600, 400));
    ImGui::Begin("paint", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    TA::canvas(e);
    ImGui::End();
    ImGui::Render();
}

void testPasteEdgeScroll()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(800, 600);
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* pixels; int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);

    hgrpaint::HgrPaintEditor e(nullptr);
    TA::pasteSetup(e);
    // Settle the layout with the pointer in the middle, then hold it just
    // inside the canvas's right edge (no button: a paste rides the pointer).
    // The window is 600 wide: padding and the vertical scroll bar leave the
    // canvas visible up to about x = 578, and the edge band is 24 points.
    for (int i = 0; i < 4; ++i) frame(e, ImVec2(300, 200));
    const float before = TA::scrollX(e);
    frame(e, ImVec2(565, 200));            // the move itself carries the clip
    const int pasteBefore = TA::pasteX(e);
    for (int i = 0; i < 60; ++i) frame(e, ImVec2(565, 200));
    const float after = TA::scrollX(e);
    if (!(after > before + 50.0f))
        fail("a floating paste held at the edge did not scroll the view (scroll " +
             std::to_string(before) + " -> " + std::to_string(after) + ")");
    // The clip followed the pointer into the newly shown part of the page.
    if (!(TA::pasteX(e) > pasteBefore + 5))
        fail("the clip stayed behind while the view scrolled under the pointer (x " +
             std::to_string(pasteBefore) + " -> " + std::to_string(TA::pasteX(e)) + ")");
    // In the middle of the view, nothing scrolls.
    frame(e, ImVec2(300, 200));            // the last edge step lands here
    const float still = TA::scrollX(e);
    for (int i = 0; i < 20; ++i) frame(e, ImVec2(300, 200));
    if (TA::scrollX(e) != still) fail("the view scrolled with the pointer away from the edge");
    ImGui::DestroyContext();
}

} // namespace

int main()
{
    testWhitePen();
    testPasteEdgeScroll();
    if (g_failures) {
        std::printf("hgr_paint_editor: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("hgr_paint_editor: OK\n");
    return 0;
}

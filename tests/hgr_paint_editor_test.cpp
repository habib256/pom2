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
// (ImGui runs headless: no renderer, nothing drawn).
//
//   1. The white pen on a lone lit dot ($2000 = $88: one orange dot) turns
//      it white by lighting its pair partner; on an unlit dot it lights
//      exactly one; a dot the stroke lit itself is never thickened when the
//      drag passes over it again.
//   2. A floating paste held at the edge of a zoomed view scrolls the view,
//      as a drawing drag does, and the clip stays under the pointer.
//   3. Two-colour patterns: with the default (black) secondary every
//      pattern-gated brush plot is the single-colour gate's, byte for byte, in
//      all four modes (oldGatePlot is the oracle); a mix over whole rows writes what
//      Fill writes (the model's rule: pairs, bytes for two hue groups, white
//      taking the hue's bit 7, "none" leaving the page); undo/redo; the
//      page edges; the right button paints the secondary solid; the 16-colour
//      fills and brush take only the two colours; the session keeps them.
//   4. Rows, Greys, the shades of the primary and the recent mixes
//      (testRowsShadesRecent).
//   5. Four-ink shades (testFourInkShades): a brushed shade = the filled
//      shade for every pair, level, phase and "none"; undo; the row of six;
//      Recent and the session keep the shade; another pattern drops it.
//   6. Copy and paste of white (testWhitePaste): every run of two dots or
//      more lands dot for dot at any offset, with its bit 7; so does a lone
//      dot, which takes the hue of its new column.
//   7. A paste replaces what is under it, black included, in HGR and the
//      16-colour modes, but not under a sprite's holes (testOpaquePaste);
//      a mirrored or turned clip keeps its hue (testTurnedClip); Shift draws
//      a square on screen in every mode and at the edges (testShiftSquare);
//      the size the status bar gives (testSizeText).
//   8. The magnifier (testMagnifier): two panes, the click that moves the
//      canvas, the bar and its limits, a narrow window, the session.

#include "hgrpaint/HgrConvert.h"
#include "hgrpaint/HgrPaintEditor.h"
#include "hgrpaint/HgrPaintEditorTables.h"
#include "hgrpaint/HgrPaintModel.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace hgrpaint {

struct HgrPaintEditorTestAccess {
    static int historyCases();
    static int stampCases();
    static int typeCases();
    static int saveCases();
    using E = HgrPaintEditor;
    static std::vector<uint8_t>& shadow(E& e) { return e.shadow; }
    static void begin(E& e) { e.beginStroke(); }
    static void commit(E& e) { e.commitStroke(); }
    static void brush(E& e, int x, int y, HgrColor c) { e.paintBrush(x, y, c); }
    static void line(E& e, int x0, int y0, int x1, int y1, HgrColor c) { e.paintLine(x0, y0, x1, y1, c); }
    static void undo(E& e) { e.doUndo(); }
    static void shortcuts(E& e) { e.handleShortcuts(); }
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
    static void canvas(E& e) { e.renderCanvasArea(); }
    static void magnifier(E& e, bool on) { e.setMagnifier(on); }
    static bool overview(const E& e) { return e.overviewShown_; }
    static float scale(const E& e) { return e.canvasScale; }
    static bool fitted(const E& e) { return e.fitToWindow; }
    static float viewW(const E& e) { return e.canvasViewW; }
    static float viewH(const E& e) { return e.canvasViewH; }
    // The page point in the middle of the canvas.
    static ImVec2 middle(const E& e)
    {
        return ImVec2((e.canvasScrollX + e.canvasViewW * 0.5f) / e.canvasScale,
                      (e.canvasScrollY + e.canvasViewH * 0.5f) / e.canvasScale);
    }
    static float scrollX(const E& e) { return e.canvasScrollX; }
    static int pasteX(const E& e) { return e.pasteX; }
    static void redo(E& e) { e.doRedo(); }
    static void rect(E& e, int x0, int y0, int x1, int y1, HgrColor c) { e.paintRect(x0, y0, x1, y1, c, true); }
    static void fill(E& e, int x, int y, HgrColor c) { e.floodFill(x, y, c); }
    static void plot(E& e, int x, int y, HgrColor c, bool whitePen = true) { e.applyPlot(x, y, c, -1, false, whitePen); }
    static bool patOn(const E& e, int x, int y) { return e.patternOn(x, y); }
    static bool sixteen(const E& e) { return e.sixteenMode(); }
    static bool blocks(const E& e) { return e.grMode || e.dlgrMode; }
    static void copyPaste(E& e, int x0, int x1, int destX, int destY)
    {
        e.hasSel = true; e.selX0 = x0; e.selX1 = x1; e.selY0 = e.selY1 = 0;
        e.copySelection(false);
        e.pasting = true;
        e.pasteFloatingAt(destX, destY);
        e.pasting = false;
    }
    static void place(E& e, const PaintClip& c, int x, int y)
    {
        e.clip = c; e.pasting = true; e.pasteFloatingAt(x, y); e.pasting = false;
    }
    static std::string selectionSize(E& e, int x0, int y0, int x1, int y1)
    {
        e.tool = E::Tool::Select; e.hasSel = true;
        e.selX0 = x0; e.selY0 = y0; e.selX1 = x1; e.selY1 = y1;
        return e.sizeText(x1, y1);
    }
    static std::string clipSize(E& e)
    {
        e.copySelection(false); e.hasSel = false; e.pasting = true;
        const std::string s = e.sizeText(0, 0);
        e.pasting = false;
        return s;
    }
    static std::string shape(E& e, bool rect, int x0, int y0, int x1, int y1)
    {
        e.tool = rect ? E::Tool::Rectangle : E::Tool::Ellipse;
        e.dragging = true; e.dragStartX = x0; e.dragStartY = y0;
        const std::string s = e.sizeText(x1, y1);
        e.dragging = false;
        return s;
    }
    static const PaintClip& copied(E& e, int x0, int y0, int x1, int y1)
    {
        e.hasSel = true; e.selX0 = x0; e.selY0 = y0; e.selX1 = x1; e.selY1 = y1;
        e.copySelection(false);
        return e.clip;
    }
    static std::string idleSize(E& e) { e.hasSel = false; return e.sizeText(3, 3); }
    static void page(E& e, int mode) { e.switchPage(mode, false); }
    static void mix(E& e, int pattern, HgrColor p, HgrColor s, bool none = false, int shift = 0)
    {
        e.patternIdx = pattern; e.color = p; e.secondary_ = s; e.mixNone_ = none; e.patternShift_ = shift;
    }
    static void mix16(E& e, int p, int s) { e.grColor = p; e.secondaryIndex_ = s; }
    static void greys(E& e, bool on) { e.greys_ = on; }
    static PenMix pen(const E& e) { return e.currentPen(); }
    static void applyPen(E& e, const PenMix& p) { e.applyPen(p); }
    static std::vector<PenMix> shades(const E& e) { return e.penShades(); }
    static void remember(E& e) { e.rememberMix(); }
    static const std::vector<PenMix>& recent(const E& e) { return e.recentMixes_; }
    static void brushSize(E& e, int n) { e.brushSize = n; }
    static void mirror(E& e, bool x) { e.mirrorX = x; }
    static void mirrorY(E& e, bool y) { e.mirrorY = y; }
    static void rightButton(E& e, bool on) { e.rmbErase = on; }
    static void shade(E& e, int k) { e.shade_ = k; }
    static int activeShade(const E& e) { return e.activeShade(); }
    static std::vector<PenMix> pairShades(const E& e) { return e.pairShades(); }
    static HgrColor color(const E& e) { return e.color; }
    static void swap(E& e) { e.swapColours(); }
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

void frame(hgrpaint::HgrPaintEditor& e, ImVec2 mouse, ImVec2 size = ImVec2(600, 400))
{
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(mouse.x, mouse.y);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(size);
    ImGui::Begin("paint", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    TA::canvas(e);
    ImGui::End();
    ImGui::Render();
}

// The magnifier: the zoomed canvas and the whole page, side by side or one
// above the other; a click on the page moves the canvas and draws nothing.
void testMagnifier()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1000, 900);
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* pixels; int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);

    const ImVec2 wide(1000, 500), tall(400, 800), away(990, 5);
    hgrpaint::HgrPaintEditor e(nullptr);
    const auto page = TA::shadow(e);
    const auto near = [](float a, float b) { return std::fabs(a - b) < 2.0f; };
    for (int i = 0; i < 3; ++i) frame(e, away, wide);
    if (TA::overview(e) || !TA::fitted(e)) fail("the magnifier is on by default");
    TA::magnifier(e, true);
    for (int i = 0; i < 4; ++i) frame(e, away, wide);
    if (!TA::overview(e) || TA::scale(e) != 8.0f) fail("the magnifier does not open at 8x");
    if (!near(TA::middle(e).x, 140.0f) || !near(TA::middle(e).y, 96.0f))
        fail("the magnifier does not open on the middle of what was visible");
    if (!near(TA::viewW(e), std::floor((984.0f - 6.0f) * 0.6f))) fail("the canvas does not take its share");

    // The page is on the right, at 1x in the 391 points left: a point of it.
    const float paneX = 8.0f + TA::viewW(e) + 6.0f, paneW = 992.0f - paneX;
    const ImVec2 target(paneX + std::floor((paneW - 280.0f) * 0.5f) + 200.0f,
                        8.0f + std::floor((484.0f - 192.0f) * 0.5f) + 60.0f);
    frame(e, target, wide);
    io.AddMouseButtonEvent(0, true);
    for (int i = 0; i < 3; ++i) frame(e, target, wide);
    io.AddMouseButtonEvent(0, false);
    for (int i = 0; i < 3; ++i) frame(e, target, wide);
    if (!near(TA::middle(e).x, 200.0f) || !near(TA::middle(e).y, 60.0f))
        fail("a click on the whole page does not bring the canvas there");
    if (TA::shadow(e) != page) fail("a click on the whole page drew on it");

    // The bar: dragged left, then far past its limit.
    const ImVec2 bar(8.0f + TA::viewW(e) + 3.0f, 250);
    frame(e, bar, wide);
    io.AddMouseButtonEvent(0, true);
    frame(e, bar, wide);
    for (int i = 0; i < 3; ++i) frame(e, ImVec2(400, 250), wide);
    if (!near(TA::viewW(e), 389.0f)) fail("the bar does not follow the pointer: " + std::to_string(TA::viewW(e)));
    for (int i = 0; i < 3; ++i) frame(e, ImVec2(2, 250), wide);
    io.AddMouseButtonEvent(0, false);
    for (int i = 0; i < 2; ++i) frame(e, away, wide);
    if (!near(TA::viewW(e), 978.0f * 0.25f)) fail("the bar can close a pane");
    if (TA::shadow(e) != page) fail("dragging the bar drew on the page");

    // The session keeps both; a damaged share is put right.
    auto s = e.session();
    if (!s.magnifier || std::fabs(s.magnifierSplit - 0.25f) > 1e-6f) fail("the session loses the magnifier");
    s.magnifierSplit = 7.0f;
    hgrpaint::HgrPaintEditor back(nullptr);
    back.restoreSession(s);
    if (!back.session().magnifier || back.session().magnifierSplit != 0.8f) fail("the session is not restored");

    // No width for two: the page goes under. No height either: the canvas alone.
    for (int i = 0; i < 3; ++i) frame(e, away, tall);
    if (!TA::overview(e) || !near(TA::viewW(e), 384.0f) || !(TA::viewH(e) < 400.0f))
        fail("a narrow window does not put the page under the canvas");
    for (int i = 0; i < 3; ++i) frame(e, away, ImVec2(300, 160));
    if (TA::overview(e) || !near(TA::viewW(e), 284.0f)) fail("a tiny window is cut in two");

    TA::magnifier(e, false);
    for (int i = 0; i < 3; ++i) frame(e, away, wide);
    if (TA::overview(e) || !TA::fitted(e)) fail("closing the magnifier does not go back to Fit");

    // Opened where there is no room for two views: still on the middle.
    hgrpaint::HgrPaintEditor small(nullptr);
    const ImVec2 tiny(300, 160);
    for (int i = 0; i < 3; ++i) frame(small, away, tiny);
    const ImVec2 was = TA::middle(small);
    TA::magnifier(small, true);
    for (int i = 0; i < 4; ++i) frame(small, away, tiny);
    if (TA::overview(small) || !near(TA::middle(small).x, 140.0f) || !near(TA::middle(small).y, was.y))
        fail("the magnifier opened in a small window is not on the middle of what was visible");
    ImGui::DestroyContext();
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
    hgrpaint::HgrPaintEditor keys(nullptr);
    const auto empty = TA::shadow(keys);
    for (int x : {12, 24, 36}) {
        TA::begin(keys);
        TA::brush(keys, x, 12, HgrColor::White);
        TA::commit(keys);
    }
    const auto painted = TA::shadow(keys);
    if (painted == empty) fail("shortcut fixture has no strokes");
    io.AddKeyEvent(io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl, true);
    for (ImGuiKey key : {ImGuiKey_Z, ImGuiKey_Y}) {
        io.AddKeyEvent(key, true);
        for (int tick = 0; tick < 40; ++tick) {
            ImGui::NewFrame();
            ImGui::SetNextWindowFocus();
            ImGui::Begin("paint keys");
            TA::shortcuts(keys);
            ImGui::End();
            ImGui::Render();
        }
        if (TA::shadow(keys) != (key == ImGuiKey_Z ? empty : painted))
            fail("held Ctrl+Z/Y did not traverse the undo history");
        io.AddKeyEvent(key, false);
    }
    ImGui::DestroyContext();
}


// ── 3. Two-colour patterns ────────────────────────────────────────────────

void randomise(std::vector<uint8_t>& page, uint32_t seed)
{
    for (auto& b : page) { seed = seed * 1664525u + 1013904223u; b = static_cast<uint8_t>(seed >> 24); }
}

const HgrColor kAll[6] = {HgrColor::Black, HgrColor::White, HgrColor::Violet,
                          HgrColor::Green, HgrColor::Blue, HgrColor::Orange};

// The single-colour pattern gate, the oracle: a clear bit paints black; black
// bypasses the pattern; a HGR hue reads it once a pair, GR / DLGR once a block;
// a white cell is one dot, without the white pen's partner (testHunt20261217).
void oldGatePlot(hgrpaint::HgrPaintEditor& e, int x, int y, HgrColor c)
{
    const bool pair = !TA::sixteen(e) && hgrpaint::isPairHue(c);
    const int cx = TA::blocks(e) ? x / 7 : pair ? x >> 1 : x, cy = TA::blocks(e) ? y / 4 : y;
    if (c != HgrColor::Black && !TA::patOn(e, cx, cy)) c = HgrColor::Black;
    TA::plot(e, x, y, c, /*whitePen=*/false);
}

void testDefaultIsTheOldOutput()
{
    int cases = 0, bad = 0;
    for (int mode = 0; mode <= 3; ++mode)
        for (int pat = 1; pat < 8; ++pat)
            for (HgrColor c : kAll)
                for (int mir = 0; mir <= 1; ++mir) {
                    hgrpaint::HgrPaintEditor a(nullptr), b(nullptr);
                    TA::page(a, mode); TA::page(b, mode);
                    if (mode) { TA::mix16(a, 9, 0); TA::mix16(b, 9, 0); }
                    randomise(TA::shadow(a), 1234u + static_cast<uint32_t>(pat));
                    TA::shadow(b) = TA::shadow(a);
                    const auto start = TA::shadow(a);
                    TA::mix(a, pat, c, HgrColor::Black);   // the default secondary
                    TA::mix(b, pat, c, HgrColor::Black);   // b only reads the table bit
                    TA::mirror(a, mir); TA::mirror(b, mir);
                    const int w = mode == 2 ? 140 : mode == 3 ? 560 : 280;
                    // A filled rectangle over the page's edges, then a size-3 brush.
                    TA::begin(a);
                    TA::rect(a, 0, 0, w - 1, 9, c);
                    TA::rect(a, w / 3, 100, w - 1, 191, c);
                    TA::brushSize(a, 3);
                    TA::brush(a, 40, 50, c);
                    TA::commit(a);
                    TA::begin(b);
                    for (int y = 0; y <= 9; ++y) for (int x = 0; x < w; ++x) oldGatePlot(b, x, y, c);
                    for (int y = 100; y <= 191; ++y) for (int x = w / 3; x < w; ++x) oldGatePlot(b, x, y, c);
                    for (int dy = -2; dy <= 2; ++dy) for (int dx = -2; dx <= 2; ++dx) oldGatePlot(b, 40 + dx, 50 + dy, c);
                    TA::commit(b);
                    ++cases;
                    if (TA::shadow(a) != TA::shadow(b)) {
                        if (bad++ < 5)
                            fail("mode " + std::to_string(mode) + " pattern " + std::to_string(pat) +
                                 " colour " + std::to_string(static_cast<int>(c)) +
                                 " mirror " + std::to_string(mir) + ": not the old output");
                    }
                    TA::undo(a);
                    if (TA::shadow(a) != start && bad++ < 5) fail("undo did not restore the page");
                }
    std::printf("  default secondary = the old brush output, %d cases: %s\n", cases, bad ? "FAIL" : "OK");
}

// A mix brushed over WHOLE rows writes what Fill writes (hgrSetDot, dot by
// dot): every pair or byte is covered, so the brush's pair snapping lands
// inside the cell. Only the Solid white pen keeps its own rule (a lone dot
// lit before the stroke gets its partner: testWhitePen); a pattern's white
// cell is the one dot.
void testBrushMatchesFill()
{
    int cases = 0, bad = 0;
    for (int pat = 0; pat < 9; ++pat)
        for (HgrColor p : kAll)
            for (int si = 0; si <= 6; ++si)
                for (int shift = 0; shift <= 1; ++shift)
                for (int gr = 0; gr <= 1; ++gr) {
                    const bool none = si == 6;
                    const HgrColor sc = none ? HgrColor::Black : kAll[si];
                    // Greys: black/white mixes only (a hue is read by pairs anyway).
                    if (gr && (hgrpaint::isPairHue(p) || (!none && hgrpaint::isPairHue(sc)))) continue;
                    hgrpaint::HgrMix m;
                    m.primary = p; m.secondary = sc; m.secondaryNone = none; m.shift = shift;
                    m.pairCells = gr != 0;
                    if (pat == 0) m.secondaryNone = true;   // Solid: the primary alone
                    // Solid white is the white pen: not Fill's rule.
                    if (pat == 0 && p == HgrColor::White) continue;
                    hgrpaint::HgrPaintEditor e(nullptr);
                    randomise(TA::shadow(e), 99u + static_cast<uint32_t>(pat * 7 + si));
                    const auto start = TA::shadow(e);
                    TA::mix(e, pat, p, sc, none, shift);
                    TA::greys(e, gr != 0);
                    TA::begin(e);
                    TA::rect(e, 0, 0, 279, 7, p);
                    TA::rect(e, 0, 184, 279, 191, p);
                    TA::commit(e);
                    std::vector<uint8_t> want = start;
                    const auto pattern = [pat](int x, int y) {
                        static const uint8_t rows[9][8] = {
                            {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF}, {0xAA,0x55,0xAA,0x55,0xAA,0x55,0xAA,0x55},
                            {0x88,0x00,0x22,0x00,0x88,0x00,0x22,0x00}, {0x77,0xFF,0xDD,0xFF,0x77,0xFF,0xDD,0xFF},
                            {0xFF,0x00,0x00,0x00,0xFF,0x00,0x00,0x00}, {0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11},
                            {0x11,0x22,0x44,0x88,0x11,0x22,0x44,0x88}, {0xFF,0x08,0x08,0x08,0xFF,0x80,0x80,0x80},
                            {0xFF,0x00,0xFF,0x00,0xFF,0x00,0xFF,0x00}};
                        return ((rows[pat][y & 7] >> (x & 7)) & 1) != 0;
                    };
                    for (int y : {0, 1, 2, 3, 4, 5, 6, 7, 184, 185, 186, 187, 188, 189, 190, 191})
                        for (int x = 0; x < 280; ++x) {
                            HgrColor col;
                            if (!hgrpaint::hgrMixAt(m, pattern, x, y, col)) continue;
                            if (hgrpaint::hgrMixYields(m, pattern, x, y)) col = HgrColor::Black;
                            hgrpaint::hgrSetDot(want.data(), x, y, col, hgrpaint::hgrMixWhiteGroup(m));
                        }
                    ++cases;
                    if (TA::shadow(e) != want && bad++ < 5)
                        fail("brush mix " + std::to_string(static_cast<int>(p)) + "/" +
                             (none ? std::string("none") : std::to_string(si)) + " pattern " +
                             std::to_string(pat) + " shift " + std::to_string(shift) +
                             (gr ? " greys" : "") +
                             " is not what Fill writes");
                    TA::undo(e);
                    if (TA::shadow(e) != start && bad++ < 5) fail("undo of a mix did not restore the page");
                    TA::redo(e);
                    if (TA::shadow(e) != want && bad++ < 5) fail("redo of a mix differs");
                }
    std::printf("  a brushed mix = the filled mix, %d cases (undo/redo): %s\n", cases, bad ? "FAIL" : "OK");
}

// A Greys tick left over from a black/white mix is not part of a hue mix's
// pen (its box is hidden there): it would make a second, identical Recent entry.
void testHiddenGreysIsNotThePen()
{
    hgrpaint::HgrPaintEditor e(nullptr);
    TA::mix(e, 1, HgrColor::White, HgrColor::Black);
    TA::greys(e, true);
    const bool shownThere = TA::pen(e).greys;
    TA::mix(e, 1, HgrColor::Green, HgrColor::Black);
    if (!shownThere || TA::pen(e).greys)
        fail("Greys: part of a white/black pen, not of a green one");
    std::printf("  a hidden Greys tick is not part of the pen: OK\n");
}

// A mirrored stroke of a byte-cell mix or of Rows takes the cell where each
// mirrored dot LANDS, as the shades do (applyShadePlot). With the source dot's
// colour a mirrored hue goes into a byte of the other group (two bit 7s in one
// byte: a blue dot and a white sliver out of violet and orange), and Mirror Y
// on a full screen leaves the secondary on the even lines of the top half
// (bug hunt 2026-12-17, pass 9).
void testMirroredMixIsAnchored()
{
    int bad = 0;
    const std::pair<HgrColor, HgrColor> mixes[] = {
        {HgrColor::Violet, HgrColor::Orange}, {HgrColor::Orange, HgrColor::Violet},
        {HgrColor::Green, HgrColor::Blue}};
    for (int axis = 0; axis < 2; ++axis)
        for (int pat : {1, 8})
            for (const auto& [p, sc] : mixes) {
                hgrpaint::HgrPaintEditor e(nullptr);
                randomise(TA::shadow(e), 7u + static_cast<uint32_t>(pat));
                std::vector<uint8_t> want = TA::shadow(e);
                TA::mix(e, pat, p, sc);
                if (axis == 0) TA::mirror(e, true); else TA::mirrorY(e, true);
                const int y1 = axis == 0 ? 7 : 191;
                TA::begin(e);
                TA::rect(e, 0, 0, 279, y1, p);
                TA::commit(e);
                hgrpaint::HgrMix m;
                m.primary = p; m.secondary = sc;
                const auto pattern = [&e](int x, int y) { return TA::patOn(e, x, y); };
                for (int y = 0; y <= y1; ++y)
                    for (int x = 0; x < 280; ++x) {
                        HgrColor col;
                        if (!hgrpaint::hgrMixAt(m, pattern, x, y, col)) continue;
                        if (hgrpaint::hgrMixYields(m, pattern, x, y)) col = HgrColor::Black;
                        hgrpaint::hgrSetDot(want.data(), x, y, col, hgrpaint::hgrMixWhiteGroup(m));
                    }
                if (TA::shadow(e) != want && bad++ < 5)
                    fail(std::string(axis ? "Mirror Y" : "Mirror X") + ": pattern " + std::to_string(pat) +
                         " " + std::to_string(static_cast<int>(p)) + "/" + std::to_string(static_cast<int>(sc)) +
                         " is not the mix anchored to the screen");
            }
    std::printf("  a mirrored byte-cell mix or Rows is anchored to the screen: %s\n", bad ? "FAIL" : "OK");
}

void testRightButtonAndFill()
{
    // The right button paints the secondary SOLID, whatever the pattern.
    {
        hgrpaint::HgrPaintEditor a(nullptr), b(nullptr);
        TA::mix(a, 2, HgrColor::White, HgrColor::Orange);
        TA::mix(b, 0, HgrColor::Orange, HgrColor::Black);
        TA::rightButton(a, true);
        TA::begin(a); TA::rect(a, 10, 10, 60, 20, HgrColor::Orange); TA::commit(a);
        TA::begin(b); TA::rect(b, 10, 10, 60, 20, HgrColor::Orange); TA::commit(b);
        if (TA::shadow(a) != TA::shadow(b)) fail("the right button did not paint its colour solid");
    }
    // Fill with a two-hue mix: the editor's Fill is the model's.
    {
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::mix(e, 1, HgrColor::Violet, HgrColor::Orange);
        TA::begin(e); TA::fill(e, 140, 96, HgrColor::Violet); TA::commit(e);
        std::vector<uint8_t> want(hgrpaint::kHiresSize, 0);
        hgrpaint::HgrMix m;
        m.primary = HgrColor::Violet; m.secondary = HgrColor::Orange;
        hgrpaint::fillRegionMix(want.data(), 140, 96, m, hgrpaint::hgrRenderPageRgb,
                                [](int x, int y) { return ((x + y) & 1) != 0; });   // 50 %: $AA/$55
        if (TA::shadow(e) != want) fail("the editor's two-hue Fill is not the model's");
        // Every lit dot of it reads violet or orange, and none touches another.
        for (int y = 0; y < 192; ++y)
            for (int x = 0; x < 280; ++x) {
                if (!hgrpaint::pixelOn(want.data(), x, y)) continue;
                const HgrColor got = hgrpaint::colorAt(want.data(), x, y);
                if ((got != HgrColor::Violet && got != HgrColor::Orange) ||
                    hgrpaint::pixelOn(want.data(), x + 1, y)) {
                    fail("the violet/orange Fill has a third colour at " + std::to_string(x) + "," +
                         std::to_string(y));
                    y = 192; break;
                }
            }
        TA::undo(e);
        if (TA::shadow(e) != std::vector<uint8_t>(hgrpaint::kHiresSize, 0)) fail("undo of a mixed Fill");
    }
    // 16 colours: Fill and the brush take the two colours only; none leaves the page.
    for (int mode = 1; mode <= 3; ++mode)
        for (int none = 0; none <= 1; ++none) {
            hgrpaint::HgrPaintEditor e(nullptr);
            TA::page(e, mode);
            TA::mix(e, 2, HgrColor::White, HgrColor::Black, none, 1);
            TA::mix16(e, 13, 6);
            const int w = mode == 2 ? 140 : mode == 3 ? 560 : 280;
            if (none) {   // a page of colour 3 first
                TA::mix(e, 0, HgrColor::White, HgrColor::Black);
                TA::mix16(e, 3, 6);
                TA::begin(e); TA::fill(e, 0, 0, HgrColor::White); TA::commit(e);
                TA::mix(e, 2, HgrColor::White, HgrColor::Black, true, 1);
                TA::mix16(e, 13, 6);
            }
            TA::begin(e); TA::fill(e, 0, 0, HgrColor::White); TA::commit(e);
            const auto colourAt = [&](int x, int y) {
                return mode == 1 ? hgrpaint::grBlockColorAt(TA::shadow(e).data(), x / 7, y / 4)
                     : mode == 2 ? hgrpaint::dhgrColorAt(TA::shadow(e).data(), x, y)
                                 : hgrpaint::dlgrBlockColorAt(TA::shadow(e).data(), x / 7, y / 4);
            };
            int seenP = 0, seenS = 0;
            for (int y = 0; y < 192; ++y)
                for (int x = 0; x < w; ++x) {
                    const int got = colourAt(x, y);
                    const int cx = mode == 2 ? x : x / 7, cy = mode == 2 ? y : y / 4;
                    const int want = TA::patOn(e, cx + 1, cy) ? 13 : (none ? 3 : 6);
                    if (got != want) {
                        fail("16-colour fill, mode " + std::to_string(mode) + " none " + std::to_string(none) +
                             ": " + std::to_string(got) + " at " + std::to_string(x) + "," + std::to_string(y));
                        y = 192; break;
                    }
                    (got == 13 ? seenP : seenS)++;
                }
            if (!seenP || !seenS) fail("16-colour fill did not mix two colours");
            // The brush: only the two colours (or the page) inside the rectangle.
            TA::begin(e); TA::rect(e, 0, 0, w - 1, 191, HgrColor::White); TA::commit(e);
            for (int y = 0; y < 192; ++y)
                for (int x = 0; x < w; ++x) {
                    const int got = colourAt(x, y);
                    if (got != 13 && got != (none ? 3 : 6)) {
                        fail("16-colour brush mix, mode " + std::to_string(mode) + ": colour " + std::to_string(got));
                        y = 192; break;
                    }
                }
        }
    // The session keeps the pens and the pattern.
    {
        hgrpaint::HgrPaintEditor a(nullptr), b(nullptr);
        TA::mix(a, 5, HgrColor::Blue, HgrColor::Green, true, 1);
        TA::mix16(a, 11, 4);
        b.restoreSession(a.session());
        const auto s = b.session();
        if (s.pattern != 5 || s.color != static_cast<int>(HgrColor::Blue) ||
            s.secondary != static_cast<int>(HgrColor::Green) || !s.patternNone ||
            s.patternShift != 1 || s.color16 != 11 || s.secondary16 != 4)
            fail("the session did not keep the pens and the pattern");
    }
    std::printf("  right button solid, Fill = model, 16 colours, session: done\n");
}

// 4. Rows, shades and recent mixes (inspired by Blazing Paddles, POM2's
//    own rules): the table's Rows entry is one line each and sits next to
//    50 % in the panel; a Rows mix of two opposite hues brushed over a box
//    leaves one colour a line, the primary on the even lines; the shades of
//    a hue are white 25/50/75 % then black 75/50/25 %, of white or black
//    three greys; a shade keeps the primary and the shift; a mix painted
//    with goes to the front of Recent (not a solid colour), and the session
//    keeps the recent mixes and Greys.
void testRowsShadesRecent()
{
    using hgrpaint::PenMix;
    namespace tb = hgrpaint::tables;
    const auto& rowsPat = tb::kPatterns[tb::kPatternRows];
    if (std::string(rowsPat.name) != "Rows") fail("kPatterns[kPatternRows] is not Rows");
    for (int y = 0; y < 8; ++y)
        if (rowsPat.rows[y] != ((y & 1) ? 0x00 : 0xFF)) fail("Rows is not one line each");
    {
        int seen[tb::kPatternCount] = {};
        for (int i : tb::kPatternOrder) if (i >= 0 && i < tb::kPatternCount) ++seen[i];
        for (int i = 0; i < tb::kPatternCount; ++i) if (seen[i] != 1) fail("kPatternOrder misses a pattern");
        if (tb::kPatternOrder[2] != tb::kPatternRows) fail("Rows is not next to 50 %");
    }
    // Violet over orange, both orders: one colour a line, no third colour.
    for (int swap = 0; swap <= 1; ++swap) {
        const HgrColor p = swap ? HgrColor::Orange : HgrColor::Violet;
        const HgrColor q = swap ? HgrColor::Violet : HgrColor::Orange;
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::mix(e, tb::kPatternRows, p, q);
        TA::begin(e);
        TA::rect(e, 21, 30, 160, 61, p);
        TA::commit(e);
        const auto& page = TA::shadow(e);
        for (int y = 30; y <= 61; ++y)
            for (int x = 22; x < 160; ++x) {
                const HgrColor want = (y & 1) ? q : p;
                const bool lit = hgrpaint::pixelOn(page.data(), x, y);
                const bool should = (x & 1) == ((want == HgrColor::Violet || want == HgrColor::Blue) ? 0 : 1);
                if (lit != should || (lit && hgrpaint::colorAt(page.data(), x, y) != want)) {
                    fail("Rows violet/orange: dot " + std::to_string(x) + "," + std::to_string(y));
                    y = 99; break;
                }
            }
    }
    // Shades.
    {
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::mix(e, 5, HgrColor::Green, HgrColor::Orange, true, 1);
        const auto sh = TA::shades(e);
        const int pats[6] = {2, 1, 3, 3, 1, 2};
        if (sh.size() != 6) fail("a hue has not six shades");
        else
            for (int k = 0; k < 6; ++k) {
                const HgrColor ink = k < 3 ? HgrColor::White : HgrColor::Black;
                if (sh[k].primary != static_cast<int>(HgrColor::Green) ||
                    sh[k].secondary != static_cast<int>(ink) || sh[k].pattern != pats[k] ||
                    sh[k].none || sh[k].shift != 1 || sh[k].greys || sh[k].sixteen)
                    fail("hue shade " + std::to_string(k));
            }
        if (!sh.empty()) {
            TA::applyPen(e, sh[1]);
            if (TA::pen(e) != sh[1]) fail("a shade was not taken whole");
        }
        TA::mix(e, 1, HgrColor::White, HgrColor::Green);
        const auto gw = TA::shades(e);
        if (gw.size() != 3 || !gw[0].greys || gw[0].secondary != static_cast<int>(HgrColor::Black) ||
            gw[0].pattern != 3 || gw[2].pattern != 2)
            fail("white has not three greys, light to dark");
        TA::page(e, 1);   // GR: the 16 colours, white = 15, black = 0
        TA::mix16(e, 9, 2);
        const auto g16 = TA::shades(e);
        if (g16.size() != 6 || !g16[0].sixteen || g16[0].secondary != 15 || g16[5].secondary != 0 ||
            g16[0].primary != 9 || g16[0].greys)
            fail("16-colour shades");
    }
    // Recent mixes and the session.
    {
        hgrpaint::HgrPaintEditor a(nullptr), b(nullptr);
        TA::mix(a, 0, HgrColor::Blue, HgrColor::Black);
        TA::remember(a);
        if (!TA::recent(a).empty()) fail("a solid colour went to Recent");
        TA::mix(a, tb::kPatternRows, HgrColor::Violet, HgrColor::Orange);
        TA::remember(a);
        TA::mix(a, 1, HgrColor::White, HgrColor::Black);
        TA::greys(a, true);
        TA::remember(a);
        TA::mix(a, tb::kPatternRows, HgrColor::Violet, HgrColor::Orange);
        TA::greys(a, false);
        TA::remember(a);
        if (TA::recent(a).size() != 2 || TA::recent(a)[0] != TA::pen(a)) fail("Recent order");
        const PenMix greyPen = TA::recent(a)[1];
        b.restoreSession(a.session());
        if (TA::recent(b) != TA::recent(a)) fail("the session did not keep the recent mixes");
        TA::applyPen(b, greyPen);
        if (!b.session().patternGreys || b.session().pattern != 1) fail("a recent mix did not come back whole");
        for (int i = 0; i < 12; ++i) { TA::mix(a, 1 + i % 8, HgrColor::Green, HgrColor::Black, false, i / 8); TA::remember(a); }
        if (TA::recent(a).size() != 8) fail("Recent is not capped at eight");
    }
    std::printf("  Rows, shades, recent mixes, session: done\n");
}

void testFourInkShades()
{
    using hgrpaint::PenMix;
    namespace tb = hgrpaint::tables;
    int cases = 0, bad = 0;
    for (HgrColor p : kAll)
        for (int si = 0; si <= 6; ++si)
            for (int level = 1; level <= hgrpaint::kShadeLevels; ++level)
                for (int shift = 0; shift <= 1; ++shift) {
                    const bool none = si == 6;
                    if (none && shift) continue;
                    const HgrColor sc = none ? HgrColor::Black : kAll[si];
                    hgrpaint::HgrPaintEditor e(nullptr);
                    TA::mix(e, tb::kPatternRows, p, sc, none, shift);
                    TA::shade(e, level);
                    randomise(TA::shadow(e), 7u + static_cast<uint32_t>(level * 13 + si));
                    const auto start = TA::shadow(e);
                    TA::begin(e);
                    TA::rect(e, 0, 0, 279, 7, p);
                    TA::rect(e, 0, 181, 279, 191, p);   // an odd first line too
                    TA::commit(e);
                    // Fill on a cleared page floods it whole: the same mix, the same dots.
                    hgrpaint::HgrMix m;
                    m.primary = p; m.secondary = sc; m.secondaryNone = none; m.shift = shift; m.shade = level;
                    std::vector<uint8_t> filled(hgrpaint::kHiresSize, 0);
                    hgrpaint::fillRegionMix(filled.data(), 140, 96, m, hgrpaint::hgrRenderPageRgb,
                                            [](int, int) { return true; });
                    ++cases;
                    for (int y = 0; y < 192 && bad < 5; ++y)
                        for (int x = 0; x < 280; ++x) {
                            if (y == 8) y = 181;
                            const bool brushed = hgrpaint::pixelOn(TA::shadow(e).data(), x, y);
                            const bool want = none && (y & 1) ? hgrpaint::pixelOn(start.data(), x, y)
                                                              : hgrpaint::pixelOn(filled.data(), x, y);
                            const int off = hgrpaint::hgrByteOffset(x, y);
                            // Bit 7: where the line has a hue's (a black or white line keeps the page's).
                            const bool lit7 = (filled[off] & 0x7F) && !(none && (y & 1)) &&
                                              hgrpaint::hgrShadeGroup(p, none ? p : sc, y) >= 0;
                            if (brushed != want || (lit7 && (TA::shadow(e)[off] & 0x80) != (filled[off] & 0x80))) {
                                fail("brushed shade " + std::to_string(level) + " " + std::to_string(static_cast<int>(p)) +
                                     "/" + (none ? std::string("none") : std::to_string(si)) + " shift " +
                                     std::to_string(shift) + " differs from Fill at " + std::to_string(x) + "," +
                                     std::to_string(y));
                                ++bad;
                                y = 192;
                                break;
                            }
                        }
                    TA::undo(e);
                    if (TA::shadow(e) != start && bad++ < 5) fail("undo of a shade did not restore the page");
                }
    std::printf("  a brushed shade = the filled shade, %d cases (undo): %s\n", cases, bad ? "FAIL" : "OK");

    // The row, the pens, Recent and the session.
    hgrpaint::HgrPaintEditor a(nullptr), b(nullptr);
    TA::mix(a, tb::kPatternRows, HgrColor::Violet, HgrColor::Orange);
    const auto row = TA::pairShades(a);
    if (row.size() != 6) fail("a pair has not six four-ink shades");
    for (size_t k = 0; k < row.size(); ++k)
        if (row[k].shade != static_cast<int>(k) + 1 || row[k].pattern != tb::kPatternRows ||
            row[k].primary != static_cast<int>(HgrColor::Violet) || row[k].secondary != static_cast<int>(HgrColor::Orange))
            fail("four-ink shade " + std::to_string(k));
    if (row.size() == 6) {
        TA::mix(a, 1, HgrColor::Violet, HgrColor::Orange);
        TA::applyPen(a, row[2]);
        if (TA::pen(a) != row[2] || TA::activeShade(a) != 3) fail("a four-ink shade was not taken whole");
        TA::remember(a);
        if (TA::recent(a).empty() || TA::recent(a)[0].shade != 3) fail("Recent dropped the shade");
        b.restoreSession(a.session());
        if (TA::activeShade(b) != 3 || TA::recent(b) != TA::recent(a)) fail("the session dropped the shade");
        TA::mix(a, 1, HgrColor::Violet, HgrColor::Orange);    // another pattern: no shade
        if (TA::activeShade(a) != 0 || TA::pen(a).shade != 0) fail("a shade outside Rows");
        TA::applyPen(a, TA::recent(b)[0]);
        if (TA::activeShade(a) != 3 || a.session().pattern != tb::kPatternRows) fail("Recent did not give the shade back");
        TA::page(a, 1);                                       // GR: no four-ink shades
        if (!TA::pairShades(a).empty() || TA::activeShade(a) != 0) fail("four-ink shades in 16 colours");
    }
    // Primary = secondary: the single-colour shades (black odd lines at level 3).
    {
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::mix(e, tb::kPatternRows, HgrColor::Green, HgrColor::Green);
        TA::shade(e, 3);
        TA::begin(e);
        TA::rect(e, 0, 0, 279, 7, HgrColor::Green);
        TA::commit(e);
        for (int x = 0; x < 280; ++x)
            if (hgrpaint::pixelOn(TA::shadow(e).data(), x, 1)) { fail("green with green, shade 3: an odd line lit"); break; }
    }
    std::printf("  four-ink shades: the row, Recent, the session: done\n");
}

// Bug hunt of 2026-12-17 (pass 6).
//   a. A pattern mix painted twice over the same place is painted once: the
//      white pen's "a lone dot gets its partner" (testWhitePen) must not
//      apply to a pattern's cells: a second stroke would turn the lone dots
//      of a 25 % or 50 % white/black into white pairs, and grow a hue/white
//      mix by a dot outside the rectangle.
//   b. The swap button in a 16-colour mode leaves the hidden HGR pens alone:
//      the 16-colour plots read `color` only as "the eraser", so a black
//      HGR primary must not make the left button paint colour 0, neither
//      after a swap nor from a restored session.
//   c. A four-ink shade survives a session saved on a 16-colour page.
//   d. A Recent entry is the mix its swatch draws.
//   e. GR / DLGR: a brushed pattern is the filled pattern (one bit a block).
void testHunt20261217()
{
    namespace tb = hgrpaint::tables;
    // a. Idempotent pattern strokes.
    struct Case { int pat; HgrColor p, s; bool greys; int x0; };
    const Case cases[] = {
        {2, HgrColor::White, HgrColor::Black, false, 10},    // 25 %
        {1, HgrColor::White, HgrColor::Black, false, 10},    // 50 %
        {5, HgrColor::White, HgrColor::Orange, false, 11},   // V lines, white on a hue
        {6, HgrColor::Green, HgrColor::White, true, 11},     // a hue on white, odd left edge
        {3, HgrColor::White, HgrColor::Orange, true, 11},
    };
    for (const Case& c : cases) {
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::mix(e, c.pat, c.p, c.s);
        TA::greys(e, c.greys);
        TA::begin(e); TA::rect(e, c.x0, 10, 60, 20, c.p); TA::commit(e);
        const auto once = TA::shadow(e);
        TA::begin(e); TA::rect(e, c.x0, 10, 60, 20, c.p); TA::commit(e);
        int changed = 0;
        for (size_t i = 0; i < once.size(); ++i) changed += once[i] != TA::shadow(e)[i];
        if (changed)
            fail("pattern " + std::to_string(c.pat) + " " + std::to_string(static_cast<int>(c.p)) + "/" +
                 std::to_string(static_cast<int>(c.s)) + " painted twice: " + std::to_string(changed) +
                 " bytes changed by the second stroke");
    }
    // The Solid white pen keeps its rule: a lone dot gets its partner.
    {
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::shadow(e)[0] = 0x88;
        TA::mix(e, 0, HgrColor::White, HgrColor::Black);
        TA::begin(e); TA::brush(e, 3, 0, HgrColor::White); TA::commit(e);
        if (TA::shadow(e)[0] != 0x8C) fail("the solid white pen no longer whitens a lone dot");
    }
    // b. Swap in GR, then the left button (the Pencil paints `color`, as
    //    renderCanvas's activeColor does).
    for (int mode = 1; mode <= 3; ++mode) {
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::page(e, mode);
        TA::mix16(e, 9, 6);
        TA::swap(e);
        TA::begin(e); TA::brush(e, 20, 20, TA::color(e)); TA::commit(e);
        const int got = mode == 1 ? hgrpaint::grBlockColorAt(TA::shadow(e).data(), 20 / 7, 20 / 4)
                      : mode == 2 ? hgrpaint::dhgrColorAt(TA::shadow(e).data(), 20, 20)
                                  : hgrpaint::dlgrBlockColorAt(TA::shadow(e).data(), 20 / 7, 20 / 4);
        if (got != 6)
            fail("16-colour mode " + std::to_string(mode) + ": after a swap the left button painted " +
                 std::to_string(got) + " (want 6)");
        TA::page(e, 0);
        if (TA::color(e) != HgrColor::White) fail("a swap on a 16-colour page swapped the HGR pens");
        // A session saved on a 16-colour page with a black HGR primary.
        hgrpaint::HgrPaintEditor::Session s = e.session();
        s.mode = mode;
        s.color = static_cast<int>(HgrColor::Black);
        s.color16 = 9;
        hgrpaint::HgrPaintEditor f(nullptr);
        f.restoreSession(s);
        TA::begin(f); TA::brush(f, 20, 20, TA::color(f)); TA::commit(f);
        const int got2 = mode == 1 ? hgrpaint::grBlockColorAt(TA::shadow(f).data(), 20 / 7, 20 / 4)
                       : mode == 2 ? hgrpaint::dhgrColorAt(TA::shadow(f).data(), 20, 20)
                                   : hgrpaint::dlgrBlockColorAt(TA::shadow(f).data(), 20 / 7, 20 / 4);
        if (got2 != 9)
            fail("16-colour mode " + std::to_string(mode) + ": a restored session painted " +
                 std::to_string(got2) + " (want 9)");
    }
    // c. The shade, saved on a GR page.
    {
        hgrpaint::HgrPaintEditor a(nullptr), b(nullptr);
        TA::mix(a, tb::kPatternRows, HgrColor::Violet, HgrColor::Orange);
        TA::shade(a, 4);
        TA::page(a, 1);
        b.restoreSession(a.session());
        TA::page(b, 0);
        if (TA::activeShade(b) != 4) fail("a four-ink shade saved on a GR page came back as " +
                                          std::to_string(TA::activeShade(b)));
    }
    // d. A Recent entry with a shade on a pattern other than Rows (an edited
    //    or damaged settings string) is the pattern it draws: no shade.
    {
        hgrpaint::HgrPaintEditor a(nullptr), b(nullptr);
        hgrpaint::HgrPaintEditor::Session s = a.session();
        s.recentMixes = "0,2,0,1,0,0,0,3;0,2,0,1,0,0,0";   // violet/black 50 %, then the same without
        b.restoreSession(s);
        if (TA::recent(b).size() != 1 || TA::recent(b)[0].shade != 0)
            fail("a Recent 50 % kept a shade it cannot draw");
        else {
            TA::applyPen(b, TA::recent(b)[0]);
            if (TA::pen(b).pattern != 1 || TA::activeShade(b) != 0)
                fail("a Recent 50 % gave pattern " + std::to_string(TA::pen(b).pattern));
        }
    }
    // e. GR / DLGR: the brush reads the pattern once a BLOCK, as Fill does.
    //    Read per canvas pixel, a block takes the bit of the last of its 28
    //    pixels visited (row 4·by+3): "H lines" and Rows brush solid
    //    secondary, and a click takes the bit of the pixel under the pointer.
    for (int mode : {1, 3})
        for (int pat : {4, tb::kPatternRows, 1, 2}) {
            hgrpaint::HgrPaintEditor a(nullptr), b(nullptr);
            TA::page(a, mode); TA::page(b, mode);
            for (auto* e : {&a, &b}) {
                TA::mix(*e, pat, HgrColor::White, HgrColor::Black);
                TA::mix16(*e, 13, 6);
            }
            const int w = mode == 3 ? 560 : 280;
            TA::begin(a); TA::rect(a, 0, 0, w - 1, 191, HgrColor::White); TA::commit(a);
            TA::begin(b); TA::fill(b, 0, 0, HgrColor::White); TA::commit(b);
            if (TA::shadow(a) != TA::shadow(b))
                fail("16-colour mode " + std::to_string(mode) + " pattern " + std::to_string(pat) +
                     ": a brushed page is not the filled page");
            // One click, anywhere in a block: the block's own cell.
            bool clickBad = false;
            for (int dx : {0, 3, 6})
                for (int dy : {0, 1, 2, 3}) {
                    if (clickBad) break;
                    hgrpaint::HgrPaintEditor c(nullptr);
                    TA::page(c, mode);
                    TA::mix(c, pat, HgrColor::White, HgrColor::Black);
                    TA::mix16(c, 13, 6);
                    TA::begin(c); TA::brush(c, 14 + dx, 8 + dy, HgrColor::White); TA::commit(c);
                    const int got = mode == 1 ? hgrpaint::grBlockColorAt(TA::shadow(c).data(), 2, 2)
                                              : hgrpaint::dlgrBlockColorAt(TA::shadow(c).data(), 2, 2);
                    const int want = TA::patOn(c, 2, 2) ? 13 : 6;
                    if (got != want) {
                        fail("16-colour mode " + std::to_string(mode) + " pattern " + std::to_string(pat) +
                             ": a click in block (2,2) painted " + std::to_string(got) + " (want " +
                             std::to_string(want) + ")");
                        clickBad = true;
                    }
                }
        }
    std::printf("  hunt 2026-12-17: repaint, swap in 16 colours, shade in a session: done\n");
}

// [B] Blazing Paddles manual p. 26-27: two adjacent lit dots are white, a dot
// alone is the hue of its column. The ends of a white run copied as hues would
// lose or double dots at an odd distance; a lone dot too lands where it is told
// to, whatever hue that column gives it.
void testWhitePaste()
{
    for (int pal = 0; pal <= 1; ++pal)
        for (int len = 1; len <= 9; ++len)          // up to a run over two bytes
            for (int src = 8; src <= 15; ++src)
                for (int dest = 20; dest <= 35; ++dest) {
                    hgrpaint::HgrPaintEditor e(nullptr);
                    auto& page = TA::shadow(e);
                    for (int b = 0; b < 4; ++b) page[b] = static_cast<uint8_t>(pal << 7);
                    for (int x = src; x < src + len; ++x)
                        hgrpaint::plotPage(page.data(), x, 0, HgrColor::White);
                    TA::copyPaste(e, src - 1, src + len, dest - 1, 8);
                    int wrong = 0, badPal = 0;
                    for (int x = 0; x < 280; ++x) {
                        const bool on = hgrpaint::pixelOn(page.data(), x, 8);
                        wrong += on != (x >= dest && x < dest + len);
                        badPal += on && (page[hgrpaint::hgrByteOffset(x, 8)] >> 7) != pal;
                    }
                    if (badPal || wrong) {
                        fail("paste of " + std::to_string(len) + " dots, bit 7 = " + std::to_string(pal) +
                             ", from " + std::to_string(src) + " to " + std::to_string(dest));
                        return;
                    }
                }
    std::printf("  white runs paste dot for dot at every offset: done\n");
}

// The clip's unlit dots must clear the page's: blue pasted over orange would
// otherwise come out white, two adjacent lit dots being white.
void testOpaquePaste()
{
    for (int dest = 40; dest <= 53; ++dest)
        for (int width = 14; width <= 21; ++width) {
            hgrpaint::HgrPaintEditor e(nullptr);
            auto& page = TA::shadow(e);
            for (int x = 0; x < 28; x += 2) hgrpaint::plotPage(page.data(), x, 0, HgrColor::Blue);
            for (int x = 1; x < 280; x += 2) hgrpaint::plotPage(page.data(), x, 8, HgrColor::Orange);
            const auto before = page;
            TA::copyPaste(e, 0, width - 1, dest, 8);
            for (int x = 0; x < 280; ++x) {
                const bool under = x >= dest && x < dest + width;
                const bool want = under ? (x - dest) % 2 == 0 : x % 2 == 1;
                if (hgrpaint::pixelOn(page.data(), x, 8) != want) {
                    fail("blue over orange at " + std::to_string(dest) + ", dot " + std::to_string(x));
                    return;
                }
            }
            const HgrColor inside = hgrpaint::colorAt(page.data(), dest + 6, 8);
            if (inside != (dest % 2 ? HgrColor::Orange : HgrColor::Blue))
                fail("blue over orange at " + std::to_string(dest) + " is not a plain hue");
            TA::undo(e);
            if (page != before) fail("undo of an opaque paste");
        }
    {   // Bit 7 follows the clip's dots, black ones included on a whole byte;
        // off every edge of the page nothing else is touched.
        hgrpaint::HgrPaintEditor e(nullptr);
        auto& page = TA::shadow(e);
        for (int x = 0; x < 28; x += 2) hgrpaint::plotPage(page.data(), x, 0, HgrColor::Violet);
        page[2] = 0;                                    // a black byte, bit 7 clear
        for (int b = 0; b < 40; ++b) page[hgrpaint::hgrByteOffset(b * 7, 8)] = 0xFF;
        TA::copyPaste(e, 0, 20, 14, 8);
        const int row = hgrpaint::hgrByteOffset(0, 8);
        if (page[row + 1] != 0xFF || page[row + 2] != page[0] || page[row + 3] != page[1] ||
            page[row + 4] != 0 || page[row + 5] != 0xFF)
            fail("a byte-aligned paste is not a byte copy");
        const auto before = page;
        TA::copyPaste(e, 0, 20, -21, 8);
        TA::copyPaste(e, 0, 20, 280, 8);
        TA::copyPaste(e, 0, 20, 14, 192);
        if (page != before) fail("a paste off the page wrote on it");
    }
    for (int mode = 1; mode <= 3; ++mode) {             // the 16-colour pages
        hgrpaint::HgrPaintEditor e(nullptr);
        TA::page(e, mode);
        if (!TA::sixteen(e)) { fail("mode " + std::to_string(mode) + " is not a 16-colour one"); continue; }
        auto& page = TA::shadow(e);
        std::fill(page.begin(), page.end(), uint8_t(0));
        const auto black = page;
        std::fill(page.begin(), page.end(), uint8_t(0x55));
        const auto full = page;
        hgrpaint::PaintClip clip;
        clip.sixteen = true;
        clip.blockMode = TA::blocks(e);
        clip.w = 140; clip.h = 8;
        clip.idx.assign(size_t(clip.w) * clip.h, 0);
        clip.seeThrough = true;
        TA::place(e, clip, 0, 0);
        if (page != full) fail("a sprite's holes covered the page, mode " + std::to_string(mode));
        clip.seeThrough = false;
        TA::place(e, clip, 0, 0);
        if (page == full || page[0] != black[0]) fail("black did not replace, mode " + std::to_string(mode));
    }
    std::printf("  a paste replaces what is under it: done\n");
}

// A mirrored or turned HGR selection keeps its hue, pasted where it came from.
void testTurnedClip()
{
    for (HgrColor hue : {HgrColor::Blue, HgrColor::Orange, HgrColor::Violet, HgrColor::Green})
        for (int x0 = 40; x0 <= 41; ++x0)
            for (int w = 13; w <= 16; ++w)
                for (int turn = 0; turn < 3; ++turn) {
                    hgrpaint::HgrPaintEditor e(nullptr);
                    auto& page = TA::shadow(e);
                    for (int y = 0; y < 12; ++y)
                        for (int x = 28; x < 84; ++x)
                            if (hgrpaint::snapColumn(x, hue) == x) hgrpaint::plotPage(page.data(), x, y, hue);
                    hgrpaint::PaintClip clip = TA::copied(e, x0, 0, x0 + w - 1, 11);
                    if (turn == 0) hgrpaint::flipClipH(clip);
                    else if (turn == 1) hgrpaint::flipClipV(clip);
                    else hgrpaint::turnClipCW(clip);
                    std::fill(page.begin(), page.end(), uint8_t(0));
                    TA::place(e, clip, x0, 100);
                    int lit = 0, wrong = 0;
                    for (int y = 100; y < 192; ++y)
                        for (int x = 0; x < 280; ++x)
                            if (hgrpaint::pixelOn(page.data(), x, y)) {
                                ++lit;
                                wrong += hgrpaint::colorAt(page.data(), x, y) != hue;
                            }
                    if (!lit || wrong) {
                        fail("turn " + std::to_string(turn) + " of hue " + std::to_string(int(hue)) + ", width " +
                             std::to_string(w) + ": " + std::to_string(wrong) + " of " + std::to_string(lit) + " dots changed hue");
                        return;
                    }
                }
    std::printf("  mirrored and turned clips keep their hue: done\n");
}

void testShiftSquare()
{
    ImGui::CreateContext();
    ImGui::GetIO().KeyShift = true;
    for (bool rect : {true, false}) {
        hgrpaint::HgrPaintEditor e(nullptr);
        const auto want = [&](const char* what, const std::string& got, const char* size) {
            if (got != size) fail(std::string("Shift, ") + what + ": " + got + ", not " + size);
        };
        want("HGR", TA::shape(e, rect, 10, 10, 39, 15), "w=30 h=30");
        want("HGR up and left", TA::shape(e, rect, 100, 100, 95, 71), "w=30 h=30");
        want("HGR at the bottom edge", TA::shape(e, rect, 10, 180, 60, 185), "w=12 h=12");
        want("HGR at the right edge", TA::shape(e, rect, 270, 10, 275, 60), "w=10 h=10");
        TA::page(e, 2);
        want("DHGR", TA::shape(e, rect, 10, 10, 24, 12), "w=15 h=30");      // points two dots wide
        want("DHGR at the bottom edge", TA::shape(e, rect, 10, 180, 60, 185), "w=6 h=12");
        TA::page(e, 3);
        want("DLGR", TA::shape(e, rect, 0, 0, 111, 3), "w=16 h=14");        // 56 lines a side
    }
    ImGui::DestroyContext();
    std::printf("  Shift draws squares on screen: done\n");
}

void testSizeText()
{
    hgrpaint::HgrPaintEditor e(nullptr);
    if (TA::selectionSize(e, 39, 20, 10, 1) != "w=30 h=20") fail("size of a selection dragged up and left");
    if (TA::clipSize(e) != "w=30 h=20") fail("size of the clip being placed");
    if (!TA::idleSize(e).empty()) fail("a size with nothing to measure");
    for (int mode = 1; mode <= 3; ++mode) {
        TA::page(e, mode);
        const std::string got = TA::selectionSize(e, 8, 5, 22, 12);
        // GR and DLGR count blocks, as their x and y do.
        if (got != (TA::blocks(e) ? "w=3 h=3" : "w=15 h=8")) fail("size in mode " + std::to_string(mode) + ": " + got);
    }
    std::printf("  sizes: done\n");
}

} // namespace

#include "grouik_paint_history.h"
#include "grouik_stamp.h"
#include "grouik_save.h"
#include "grouik_type.h"

int main(int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "--grouik") return hgrpaint::HgrPaintEditorTestAccess::historyCases();
    if (argc == 2 && std::string(argv[1]) == "--type") return hgrpaint::HgrPaintEditorTestAccess::typeCases();
    if (argc == 2 && std::string(argv[1]) == "--save") return hgrpaint::HgrPaintEditorTestAccess::saveCases();
    if (argc == 2 && std::string(argv[1]) == "--stamp") return hgrpaint::HgrPaintEditorTestAccess::stampCases();
    testWhitePen();
    testPasteEdgeScroll();
    testMagnifier();
    testDefaultIsTheOldOutput();
    testBrushMatchesFill();
    testMirroredMixIsAnchored();
    testHiddenGreysIsNotThePen();
    testRightButtonAndFill();
    testRowsShadesRecent();
    testFourInkShades();
    testHunt20261217();
    testWhitePaste();
    testOpaquePaste();
    testSizeText();
    testTurnedClip();
    testShiftSquare();
    if (g_failures) {
        std::printf("hgr_paint_editor: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("hgr_paint_editor: OK\n");
    return 0;
}

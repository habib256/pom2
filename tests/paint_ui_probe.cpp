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

// paint_ui_probe — the HGR / DHGR Paint editor WINDOW, drawn off screen at
// several window sizes and UI scales, saved as PNGs, and checked for
// clipping.
//
// A real EmulationController and POM2's own host (Pom2HgrPaintHost: the
// canvas goes through the same scratch display as the app) feed the editor
// a picture on HGR page 1, a text screen and a few pages of colour. For each
// window size (1500x900, 1180x760, 960x640, 800x560) and each UI scale (1.0,
// 1.5 — Pom2Theme's zoom, fonts AND geometry) it draws the editor in every
// state that changes the layout: the Pencil, Select (with a clip), Text and
// Palette-shift tools, DHGR, GR with its
// 16-colour bar, a long status line, and the two modals (file browser,
// import preview).
//
// Then the PAGE INSPECTOR (hgrpaint/PageMonitorView, same host — a window of
// its own since 2026-11-29, the editor's old Monitor / Split boxes) at the
// same sizes and scales: one pane on TEXT page 1, one following the page on
// screen, the split (HGR page 1 next to TEXT page 1, with and without the
// mouse over A — its tooltip), and the split at 2x, scrolled — PNGs
// `monitor_<W>x<H>_s10|s15_<step>.png`.
//
// After each frame it walks the editor's ImGui windows and reports any whose
// content is wider or taller than what it shows: "CUT" when there is no
// scroll bar to reach the rest (the content is clipped), "scroll" when there
// is one. The canvas itself may scroll (that is its zoom). The run fails if
// anything is CUT, or if a window outside the canvas needs a horizontal bar.
//
// Then the HGR SPRITE EDITOR (src/hgrsprite, same host), with a few pixels
// drawn, at 380 / 465 (a docked column) / 700 / 1000 / 1340 x 750 and the same
// two scales: the default 2 x 16 sprite, x2 at an odd Byte X with a long
// status, the DHGR target (its swatches), an 8 x 24 sprite and a 1 x 96 one —
// PNGs `sprite_<W>x<H>_s10|s15_<step>.png`, the same CUT / HSCRL checks (its
// canvas pane is checked too: Fit must make the canvases fit it).
//
// Then the TEXT EDITOR (src/textpaint, same host) at the editor's sizes and
// scales: the Text tool (Tool::Type) with its cursor, Select with a clip and a long
// status, the Pencil zoomed past Fit, 80 columns on page 2, the picture
// import dialog, and ALTCHARSET on (typing, and the import with its switch
// tick) — PNGs `text_<W>x<H>_s10|s15_<step>.png`, the same checks
// (its canvas scrolls by design, like the Paint editor's).
//
// Not a ctest test: it needs a GL context, and its PNGs are for eyes.
// `cmake --build build --target paint_ui_probe`, then look in
// $POM2_PROBE_OUT (or $TMPDIR/pom2_probes)/paint_ui/ — or pass --out DIR.

#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "PinchZoom_ImGui.h"
#include "Pom2HgrPaintHost.h"
#include "LibretroPreview.h"
#include <sstream>
#include "Pom2Theme.h"
#include "ProbeOutDir.h"
#include "UiFonts.h"
#include "hgrpaint/HgrPaintEditor.h"
#include "hgrpaint/PageMonitorView.h"
#include "hgrsprite/HgrSpriteEditor.h"
#include "textpaint/TextEditor.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "backends/imgui_impl_opengl3.h"

#include <GLFW/glfw3.h>
#include "Pom2GL.h"

#include "stb_image_write.h"   // implementation: Pom2HgrPaintHost.cpp

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace hgrpaint {

// The editor's private state, set directly (the friend declared in
// HgrPaintEditor.h): a probe that clicked its way to each state would have
// to know where every widget is, which is the very thing it measures.
struct HgrPaintEditorTestAccess {
    using E = HgrPaintEditor;
    static void tool(E& e, int t) { e.tool = static_cast<E::Tool>(t); }
    static void page(E& e, int mode, bool p2) { e.switchPage(mode, p2); }
    static void pick(E& e, int mode, bool p2) { e.pickPage(mode, p2); }   // the page row
    static bool checkPainting(const std::string& files)
    {
        E e(nullptr);
        const auto stroke = [&](HgrColor c) {
            e.beginStroke();
            e.paintLine(2, 4, 27, 4, c);
            e.commitStroke();
        };
        stroke(HgrColor::White);
        stroke(HgrColor::Orange);
        stroke(HgrColor::Blue);
        for (int x = 2; x < 28; x += 2)
            if (colorAt(e.shadow.data(), x, 4) != HgrColor::Blue ||
                pixelOn(e.shadow.data(), x + 1, 4)) return false;
        e.doUndo();
        const auto orange = e.shadow;
        e.switchPage(0, true);
        if (!e.undo.empty()) return false;
        stroke(HgrColor::White);
        e.switchPage(1, false);
        if (!e.undo.empty()) return false;
        e.switchPage(0, false);
        e.shadow = orange; // the canvas normally refreshes from the host
        e.doRedo();
        if (colorAt(e.shadow.data(), 6, 4) != HgrColor::Blue) return false;
        e.doUndo();
        if (e.shadow != orange || colorAt(e.shadow.data(), 7, 4) != HgrColor::Orange) return false;
        // A shared RAM byte changed elsewhere: redo must leave the entire
        // stroke alone and remain available once the other edit is undone.
        e.shadow[hgrByteOffset(6, 4)] ^= 1;
        const auto conflict = e.shadow;
        e.doRedo();
        if (e.shadow != conflict || e.redo.empty()) return false;
        // Asked again, it goes through round that byte, which keeps its value.
        e.doRedo();
        const int changed = hgrByteOffset(6, 4);
        if (!e.redo.empty() || e.shadow[changed] != conflict[changed] ||
            colorAt(e.shadow.data(), 20, 4) != HgrColor::Blue) return false;
        // And back: that byte is refused once more, then left alone again.
        const auto forced = e.shadow;
        e.doUndo();
        if (e.shadow != forced) return false;
        e.doUndo();
        if (e.shadow != conflict || e.undo.empty()) return false;
        // An edit in between starts the count over.
        e.doRedo();
        stroke(HgrColor::White);
        if (e.refusedReplay_ != 0) return false;
        e.doUndo();
        e.shadow = orange;
        for (int size : {1, 3}) {
            e.brushSize = size;
            for (int endX : {6, 25}) {
                e.beginStroke();
                e.paintLine(6, 9, endX, 28, HgrColor::White);
                e.paintLine(6, 9, endX, 28, HgrColor::Blue);
                e.paintLine(6, 9, endX, 28, HgrColor::Orange);
                e.commitStroke();
                for (int y = 9; y <= 28; ++y) {
                    const int x = endX == 6 ? 6 : 6 + y - 9;
                    if (pixelOn(e.shadow.data(), x & ~1, y) ||
                        colorAt(e.shadow.data(), x | 1, y) != HgrColor::Orange) return false;
                }
            }
        }
        return e.resolvedSaveTarget(files + "/sunset.png") == files + "/sunset.png" &&
               e.resolvedSaveTarget(files + "/PICTURE") == files + "/PICTURE#062000";
    }
    static bool checkSprite(const PaintClip& sprite)
    {
        E e(nullptr);
        e.pasteSprite(sprite, true);
        for (bool second : {false,true}) {
            e.page2 = second;
            e.phaseLock_ = true;
            for (int dx=0; dx<7; ++dx) {
                for (size_t i=0; i<e.shadow.size(); ++i) e.shadow[i]=(i&1)?128:0;
                const auto before=e.shadow;
                e.pasteFloatingAt(dx,3);
                for (size_t i=0; i<before.size(); ++i)
                    if ((before[i]^e.shadow[i])&128) return false;
                e.doUndo();
                if (e.shadow!=before) return false;
            }
        }
        e.phaseLock_=false;
        e.page2=false;
        e.shadow.assign(kHiresSize,0);
        for (int dx : {0, 1, 6, 7, 13, 275}) {
            const auto before = e.shadow;
            e.pasteFloatingAt(dx, 3);
            for (int y = 0; y < sprite.h; ++y)
                for (int x = 0; x < kHiresWidth; ++x) {
                    const bool lit = x >= dx && x < dx + sprite.w &&
                        sprite.px[y*sprite.w + x-dx] != HgrColor::Black;
                    if (pixelOn(e.shadow.data(), x, y+3) != lit) return false;
                }
            e.doUndo();
            if (e.shadow != before) return false;
        }
        e.shadow.assign(kHiresSize, 0x7f);
        e.spriteBlend_ = 3; // XOR twice restores the background.
        const auto full = e.shadow;
        e.pasteFloatingAt(1, 0);
        if (e.shadow == full) return false;
        e.pasteFloatingAt(1, 0);
        if (e.shadow != full) return false;
        e.spriteBlend_ = 1; // Opaque clears holes, not neighbouring dots.
        e.pasteFloatingAt(1, 0);
        if (pixelOn(e.shadow.data(), 1, 0) || !pixelOn(e.shadow.data(), 0, 0)) return false;
        return true;
    }
    static void clip(E& e)
    {
        e.clip.w = 24; e.clip.h = 16; e.clip.sixteen = false; e.clip.blockMode = false;
        e.clip.px.assign(24 * 16, HgrColor::White);
        e.hasSel = true; e.selX0 = 10; e.selY0 = 10; e.selX1 = 34; e.selY1 = 26;
    }
    static void text(E& e) { e.textPlaced = true; e.textX = 40; e.textY = 60; std::strcpy(e.textBuf, "HELLO"); }
    static bool font(E& e, const std::string& path, int px)
    {
        std::string err;
        if (!e.loadTextFont(path, err)) { std::fprintf(stderr, "font: %s\n", err.c_str()); return false; }
        e.fontPx = px;
        e.applyTextFont();
        // The session string brings the same font back.
        const std::string saved = e.textFontSession();
        e.restoreTextFont(saved);
        return e.fontPending && e.textFontSession() == saved;
    }
    static void sheet(E& e)
    {
        e.fontPicture.w = e.fontPicture.h = 128;
        e.fontPicture.rgba.assign(128 * 128 * 4, 255);
        for (size_t i = 0; i < e.fontPicture.rgba.size(); ++i)
            if ((i / 4) % 8 == 3 && i % 4 != 3) e.fontPicture.rgba[i] = 0;
        e.fontSheet = guessSheetLayout(128, 128);
        e.fontKind = E::FontKind::Sheet;
        e.fontChoice = FontSource::File;
        e.applyTextFont();
    }
    static void builtinFont(E& e) { e.fontChoice = FontSource::Builtin; e.applyTextFont(); }
    // The font popups, opened as their buttons do; the search's query typed
    // once it is open (opening clears it).
    static void fontSearch(E& e) { e.openFontSearch = true; }
    static size_t fontsFound(const E& e) { return e.fontSearch.all.size(); }
    static size_t fontsShown(const E& e) { return e.fontSearch.shown.size(); }
    static void fontChars(E& e) { e.openFontChars = true; }
    static size_t fontCharCount(const E& e) { return e.fontCharCodes.size(); }
    static void fontError(E& e, const std::string& s) { e.fontError = s; }
    static void recent(E& e, const std::string& path)
    {
        FontSettings f; f.source = FontSource::File; f.path = path;
        pushRecentFont(e.recentFonts, f);
    }
    // The keys, end to end (D1, D2): what the probe reads back.
    static bool isText(const E& e) { return e.tool == E::Tool::Text; }
    static std::string typed(const E& e) { return e.textBuf; }
    static bool placed(const E& e) { return e.textPlaced; }
    static size_t undoSteps(const E& e) { return e.undo.size(); }
    static size_t redoSteps(const E& e) { return e.redo.size(); }
    static bool fitted(const E& e) {
        const auto* g = e.textFont.glyph(e.textBuf[0]);
        return g && g->w && g->h && e.fontPx > (e.textBuf[0] == '.' ? 512 : 96) && e.textX + g->x >= 0 && e.textY + g->y >= 0 &&
               e.textX + g->x + g->w <= e.logicalW() && e.textY + g->y + g->h <= kHiresHeight;
    }
    static int caretX(const E& e) { return e.textX; }
    static void caretAt(E& e, int x, const char* t)
    {
        e.textPlaced = true; e.textX = e.textHomeX = x; e.textY = 60;
        std::snprintf(e.textBuf, sizeof e.textBuf, "%s", t);
    }
    static void zoom(E& e, int idx) { e.zoomIdx = idx; e.fitToWindow = false; }
    static void prepareEdgeDrag(E& e)
    {
        e.pendingScrollX = e.pendingScrollY = 0;
        e.color = HgrColor::White;
        e.brushSize = 1;
        e.patternIdx = 0;
        e.rectFilled = true;
    }
    static bool painted(const E& e, int x, int y) { return pixelOn(e.shadow.data(), x, y); }
    static float canvasZoom(const E& e) { return e.canvasScale; }
    static void fit(E& e) { e.wantFit = true; }
    static void magnifier(E& e, bool on) { e.setMagnifier(on); }
    static void compare(E& e, bool on) { e.compareHgr_=e.phaseLock_=on; }
    // The two-colour pattern: pattern, primary, secondary, none, shift.
    static void mix(E& e, int pat, HgrColor p, HgrColor s, bool none = false, int shift = 0)
    {
        e.patternIdx = pat; e.color = p; e.secondary_ = s; e.mixNone_ = none; e.patternShift_ = shift;
    }
    static void mix16(E& e, int p, int s) { e.grColor = p; e.secondaryIndex_ = s; }
    static void greys(E& e, bool on) { e.greys_ = on; }
    static void shade(E& e, int k) { e.shade_ = k; }
    static void remember(E& e) { e.rememberMix(); }
    static void forgetMixes(E& e) { e.recentMixes_.clear(); }
    static void status(E& e, const std::string& s) { e.status = s; }
    static void browser(E& e, const std::string& dir, bool save)
    {
        e.browserDir = dir; e.browserForSave = save; e.browserImport = false;
        e.browserSaveKind = 0; std::strcpy(e.browserSaveName, "PICTURE#062000");
        e.browserOpen = true;
    }
    static void importPreview(E& e, const std::string& path) { e.openImportPreview(path); }
    static const auto& importBytes(const E& e) { return e.importPage; }
    static const auto& previewPixels(const E& e) { return e.importPreview; }
    static void dualPreview(E& e, bool rgb) {
        e.importOutput = 2;
        e.previewChatMauve = rgb;
        e.importDirty = true;
    }
    static void dhgrModel(E& e, int m) { e.importOutput = 0; e.importDhgrModel = m; }
    static void reset(E& e)
    {
        e.clip = {}; e.hasSel = false; e.textPlaced = false; e.status.clear();
    }
};

// The Page Inspector's state, set directly (its friend, as above).
struct PageMonitorViewTestAccess {
    using V = PageMonitorView;
    // One pane, or two, each on a page picked by hand (follow() then
    // makes a pane follow the screen instead).
    static void panes(V& v, bool split, int aMode, bool aP2, int bMode = 0, bool bP2 = true)
    {
        v.split_ = split;
        pickPage(v.panes_[0].choice, aMode, aP2);
        pickPage(v.panes_[1].choice, bMode, bP2);
    }
    static void follow(V& v, int pane, PaneFollow f) { v.panes_[pane].choice.follow = f; }
    static void zoom(V& v, int z) { v.zoom_ = z; }
    // The centre of a pane's picture, last frame (screen coordinates).
    static float paneWidth(const V& v, int pane) { return v.panes_[pane].size.x; }
    static ImVec2 paneCentre(const V& v, int pane)
    {
        return ImVec2(v.panes_[pane].at.x + v.panes_[pane].size.x * 0.5f,
                      v.panes_[pane].at.y + v.panes_[pane].size.y * 0.5f);
    }
};

} // namespace hgrpaint

namespace textpaint {

// The Text editor's state, set directly (its friend, as above).
struct TextEditorTestAccess {
    using E = TextEditor;
    static void reset(E& e)
    {
        e.pickTool(E::Tool::Type);
        e.cursorOn = false; e.hasSel = false; e.pasting = false;
        e.clip = {}; e.status.clear();
    }
    // The preference too: render() puts the view back to it every frame, so
    // a bare switchPage(…, true) drew 40 columns (the "80col" PNGs were not).
    // And a pick by hand, or the first render would open on the page the
    // live machine shows instead.
    static void page(E& e, bool p2, bool c80)
    {
        e.pickedByHand = true;
        e.col80Wanted = c80;
        e.page2Wanted = p2;
        e.openedOn = false;
        e.switchPage(p2, c80);
    }
    static void pick(E& e, bool p2, bool c80) { e.pickPage(p2, c80); }   // the page / width buttons
    static void cursor(E& e, int x, int y)
    {
        e.pickTool(E::Tool::Type);
        e.cursorOn = true; e.curX = e.homeX = x; e.curY = y;
    }
    static void tool(E& e, int t) { e.pickTool(static_cast<E::Tool>(t)); }
    static void clip(E& e)
    {
        e.pickTool(E::Tool::Select);
        e.hasSel = true; e.selX0 = 2; e.selY0 = 3; e.selX1 = 12; e.selY1 = 7;
        e.copySelection(false);
    }
    static void status(E& e, const std::string& s) { e.status = s; }
    static void zoom(E& e, int idx) { e.zoomIdx = idx; e.fitToWindow = false; }
    static void fit(E& e) { e.wantFit = true; }
    static void importPicture(E& e, const std::string& path) { e.openImport(path); }
};

} // namespace textpaint

namespace hgrsprite {

// The sprite editor's state, set directly (its friend, as above).
struct HgrSpriteEditorTestAccess {
    using E = HgrSpriteEditor;
    static void reset(E& e, int wBytes, int hRows)
    {
        e.wBytes_ = wBytes; e.hRows_ = hRows;
        e.mag2_ = false; e.dhgrTarget_ = false; e.zoomFit_ = true;
        e.destByteCol_ = 8; e.destRow_ = 80; e.status.clear();
        std::fill(e.scratch.begin(), e.scratch.end(), 0);
        // A little ship in the top-left 14 x 16 pixels, so no canvas is empty.
        static const char* kShip[16] = {
            "......##......", ".....####.....", ".....#..#.....", "....######....",
            "....##..##....", "...########...", "..##########..", ".####.##.####.",
            "##############", "##.########.##", "#...######...#", "....##..##....",
            "...###..###...", "..##......##..", ".##........##.", "##..........##",
        };
        for (int y = 0; y < 16 && y < hRows; ++y)
            for (int x = 0; x < 14 && x < wBytes * 7; ++x)
                if (kShip[y][x] == '#')
                    hgrpaint::plotPage(e.scratch.data(), x, y, hgrpaint::HgrColor::White);
    }
    static void frames(E& e) {
        e.addFrame(true);
        e.addFrame(true);
        e.framesOpen_ = true;
    }
    static void tables(E& e) { e.exportOpen_ = true; }
    static bool transfer()
    {
        E sprite(nullptr);
        reset(sprite, 2, 16);
        sprite.sendToPaint_ = true;
        sprite.page2_ = true;
        bool second = false;
        hgrpaint::PaintClip clip;
        if (!sprite.takePaintStamp(clip, second) || !second || clip.w != 14 || clip.h != 16 ||
            clip.px[6] == hgrpaint::HgrColor::Black) return false;
        return hgrpaint::HgrPaintEditorTestAccess::checkSprite(clip) &&
               !sprite.takePaintStamp(clip, second);
    }
    static void mag2(E& e, int byteCol) { e.mag2_ = true; e.destByteCol_ = byteCol; }
    static void dhgr(E& e) { e.dhgrTarget_ = true; }
    static void status(E& e, const std::string& s) { e.status = s; }
};

} // namespace hgrsprite

namespace {

using TA = hgrpaint::HgrPaintEditorTestAccess;
using hgrpaint::HgrColor;
enum ToolIdx { Pencil = 0, Eraser, Line, Rect, Ellipse, Fill, Eyedrop, Select, Palette, Text };

constexpr int kMaxW = 1500, kMaxH = 900;

// The app's window title: "Paint Editor" shown, the old "HGR Paint Editor" kept
// as the ImGui id (the part after ###), so saved layouts still find it.
constexpr const char* kWindowTitle = "Paint Editor###HGR Paint Editor";
// The sprite editor's window, as the app titles it.
constexpr const char* kSpriteTitle = "HGR Sprite Editor";
// The Page Inspector's, as MainWindow_PageMonitor.cpp builds it.
constexpr const char* kMonitorTitle = "Page Inspector###PageMonitor";
// The Text editor's, as MainWindow_TextEditor.cpp builds it.
constexpr const char* kTextTitle = "Text Editor###TextEditor";

struct Overflow { std::string window; float overX, overY; bool sbX, sbY; };

// Set while the Page Inspector is zoomed past Fit: its panes scroll then.
bool panesMayScroll = false;

// Every window of the editor titled `title` whose content does not fit what
// it shows.
std::vector<Overflow> overflows(const char* title)
{
    std::vector<Overflow> out;
    ImGuiContext& g = *GImGui;
    for (ImGuiWindow* w : g.Windows) {
        if (!w->Active || w->Hidden) continue;
        const std::string name = w->Name;
        const bool popup = name.rfind("##Popup_", 0) == 0;
        const bool ours = popup || name.rfind(title, 0) == 0 ||
                          name.rfind("Import preview##hgr", 0) == 0 ||
                          name.find("###hgrfilebrowser") != std::string::npos ||
                          name.rfind("Picture to text##tximport", 0) == 0 ||
                          name.rfind("Text File##txbrowser", 0) == 0;
        if (!ours) continue;
        // A window (a menu, a dialog) that hangs off the screen is cut too.
        // Not a CHILD: one that reaches past the screen sits in a parent that
        // scrolls, and that parent is reported below with its scroll bar (the
        // sprite editor's canvas pane at 380 px and UI scale 1.5 was flagged
        // CUT for being scrolled).
        const ImVec2 d = ImGui::GetIO().DisplaySize;
        if (!(w->Flags & ImGuiWindowFlags_ChildWindow) &&
            (w->Pos.x < -0.5f || w->Pos.y < -0.5f ||
             w->Pos.x + w->Size.x > d.x + 0.5f || w->Pos.y + w->Size.y > d.y + 0.5f))
            out.push_back({name + " (off screen)", std::max(0.0f, w->Pos.x + w->Size.x - d.x),
                           std::max(0.0f, w->Pos.y + w->Size.y - d.y), false, false});
        // The canvas child scrolls by design (zoom), and so do the Page
        // Monitor's panes at a zoom factor (at Fit they must fit).
        if (name.find("/hgrcanvas_") != std::string::npos) continue;
        if (name.find("/txcanvas_") != std::string::npos) continue;
        if (panesMayScroll && name.find("/##pmpanes_") != std::string::npos) continue;
        const float visW = w->InnerRect.GetWidth() - 2.0f * w->WindowPadding.x;
        const float visH = w->InnerRect.GetHeight() - 2.0f * w->WindowPadding.y;
        const float ox = w->ContentSize.x - visW, oy = w->ContentSize.y - visH;
        if (ox > 1.5f || oy > 1.5f) out.push_back({name, ox, oy, w->ScrollbarX, w->ScrollbarY});
    }
    return out;
}

void writeTestPng(const std::string& path, int w, int h)
{
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &px[(static_cast<size_t>(y) * w + x) * 4];
            const int dx = x - w / 2, dy = y - h / 2;
            const bool disc = dx * dx + dy * dy < (h / 3) * (h / 3);
            p[0] = static_cast<uint8_t>(disc ? 240 : x * 255 / w);
            p[1] = static_cast<uint8_t>(disc ? 200 : y * 255 / h);
            p[2] = static_cast<uint8_t>(disc ? 40 : 160);
            p[3] = 255;
        }
    stbi_write_png(path.c_str(), w, h, 4, px.data(), w * 4);
}

} // namespace

int main(int argc, char** argv)
{
    const std::string out = pom2test::probeOutDir(argc > 2 && std::string(argv[1]) == "--out" ? argv[2] : "") +
                            "/paint_ui";
    std::filesystem::create_directories(out);
    // A folder for the file browser: a picture, a page dump, a long name.
    const std::string files = out + "/files";
    std::filesystem::create_directories(files);
    writeTestPng(files + "/sunset.png", 320, 200);
    {
        std::ofstream(files + "/PICTURE#062000", std::ios::binary) << std::string(8192, '\0');
        std::ofstream(files + "/A_RATHER_LONG_FILE_NAME_FOR_A_DOUBLE_HIRES_PAGE#062000.A2FC",
                      std::ios::binary) << std::string(16384, '\0');
        std::filesystem::create_directories(files + "/subfolder");
    }

#ifndef __EMSCRIPTEN__
    {
        const auto root=std::filesystem::path(out)/"libretro";
        std::filesystem::create_directories(root/"Named_Titles");
        std::string disk("WOZ2\0\0\0\0\0\0\0\0META\x0c\0\0\0",20);
        disk+="title\tA & B\n";
        const auto path=(root/"example.woz").string();
        std::ofstream(path,std::ios::binary)<<disk;
        writeTestPng((root/"Named_Titles"/"A _ B.png").string(),48,32);
        auto picture=pom2::thumbnail::loadFrom(path,false,root);
        if (picture.w!=48 || picture.h!=32 || picture.rgba.size()!=48*32*4) return 1;
        std::istringstream dat("game (\n\tname \"Test Disk\"\n\trom ( name \"abc.woz\" crc 12345678 )\n)");
        if (pom2::thumbnail::lookup(dat,0x12345678)!="Test Disk") return 1;
    }
#endif
    if (!TA::checkPainting(files) || !hgrsprite::HgrSpriteEditorTestAccess::transfer()) {
        std::puts("FAIL: Paint recolouring, history, save target or sprite transfer");
        return 1;
    }
    if (!glfwInit()) { std::printf("SKIP: no GLFW\n"); return 77; }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    GLFWwindow* win = glfwCreateWindow(kMaxW, kMaxH, "paint_ui_probe", nullptr, nullptr);
    if (!win) { std::printf("SKIP: no GL context\n"); glfwTerminate(); return 77; }
    glfwMakeContextCurrent(win);

    GLuint fbo = 0, tex = 0;
    glGenFramebuffers(1, &fbo);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kMaxW, kMaxH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigMacOSXBehaviors = false;
    io.DisplayFramebufferScale = ImVec2(1, 1);
    pom2::applyTheme(pom2::UiAccent::Amber, 1.0f, 1.0f);
    pom2::setMonoFont(pom2::loadUiFonts(io));
    ImGui_ImplOpenGL3_Init("#version 150");

    EmulationController ctrl;
    {
        auto st = ctrl.lockState();
        Memory& mem = st.memory();
        mem.setIIEMode(true);
        // HGR1: a disc in two colours over stripes; HGR2: bars; the text
        // pages: a line of text; aux: a DHGR pattern.
        for (int y = 0; y < 192; ++y)
            for (int x = 0; x < 40; ++x) {
                const int dx = x * 7 - 140, dy = y - 96;
                const bool disc = dx * dx + dy * dy < 70 * 70;
                const uint8_t v = disc ? static_cast<uint8_t>(((x + y / 8) & 1) ? 0xD5 : 0xAA)
                                       : static_cast<uint8_t>((y & 8) ? 0x2A : 0x00);
                mem.memWrite(static_cast<uint16_t>(0x2000 + Memory::hiResLineOffset(y) + x), v);
                mem.memWrite(static_cast<uint16_t>(0x4000 + Memory::hiResLineOffset(y) + x),
                             static_cast<uint8_t>((x / 5) & 1 ? 0x7F : 0x55));
            }
        const char* text = "POM2 PAINT EDITOR LAYOUT PROBE - TEXT PAGE ";
        for (uint32_t a = 0x0400; a < 0x0C00; ++a)
            mem.memWrite(static_cast<uint16_t>(a), static_cast<uint8_t>(text[a % 43] | 0x80));
        st.cpu().setProgramCounter(0x0300);
        mem.memWrite(0x0300, 0x4C); mem.memWrite(0x0301, 0x00); mem.memWrite(0x0302, 0x03);
    }

    Pom2HgrPaintHost host(&ctrl);
    hgrpaint::HgrPaintEditor ed(&host);

    std::vector<uint8_t> memSnap, auxSnap;
    int failures = 0, frames = 0;
    std::vector<std::string> cutLines;

    auto snapshot = [&] {
        auto st = ctrl.lockState();
        const Memory& mem = st.memory();
        memSnap.assign(mem.data(), mem.data() + 0x10000);
        auxSnap.assign(mem.videoAuxData(), mem.videoAuxData() + 0x10000);
    };

    hgrsprite::HgrSpriteEditor sed(&host);
    hgrpaint::PageMonitorView mon(&host);
    bool sprite = false;   // frames draw the sprite editor instead of the paint one
    bool monitor = false;  // … or the Page Inspector
    textpaint::TextEditor ted(&host);
    bool textEd = false;   // … or the Text editor

    bool closeAll = false, openView = false;
    bool focusEditor = false;   // the editor's window takes the focus each frame (the key check)
    // Where the mouse is for the next frames: nowhere, or (the split's
    // hover shots) over a point of the window.
    ImVec2 mouseAt(-1.0f, -1.0f);
    auto frame = [&](int W, int H, const char* shot, const std::string& tag) {
        snapshot();
        io.DisplaySize = ImVec2(static_cast<float>(W), static_cast<float>(H));
        io.DeltaTime = 1.0f / 60.0f;
        io.AddMousePosEvent(mouseAt.x, mouseAt.y);
        ImGui_ImplOpenGL3_NewFrame();
        ImGui::NewFrame();
        pom2::pinchZoomNewFrame();
        if (closeAll) { closeAll = false; if (GImGui->OpenPopupStack.Size) ImGui::ClosePopupToLevel(0, false); }
        ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(static_cast<float>(W), static_cast<float>(H)), ImGuiCond_Always);
        bool open = true;
        if (focusEditor) ImGui::SetNextWindowFocus();
        if (textEd) {
            if (ImGui::Begin(kTextTitle, &open)) ted.render(memSnap, &auxSnap);
        } else if (monitor) {
            if (ImGui::Begin(kMonitorTitle, &open)) mon.render(memSnap, &auxSnap);
        } else if (sprite) {
            if (ImGui::Begin(kSpriteTitle, &open)) sed.render(memSnap, &auxSnap);
        } else if (ImGui::Begin(kWindowTitle, &open)) {
            // The toolbar's View menu, opened as its button does (same ID scope).
            if (openView) { openView = false; ImGui::OpenPopup("##paintview"); }
            ed.render(memSnap, &auxSnap);
        }
        ImGui::End();
        ImGui::Render();
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, W, H);
        glClearColor(0.08f, 0.08f, 0.1f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        ++frames;
        if (!shot) return;
        for (const Overflow& o : overflows(textEd ? kTextTitle : monitor ? kMonitorTitle
                                           : sprite ? kSpriteTitle : kWindowTitle)) {
            const bool cut = (o.overX > 1.5f && !o.sbX) || (o.overY > 1.5f && !o.sbY);
            const bool hscroll = o.overX > 1.5f && o.sbX;
            char line[512];
            std::snprintf(line, sizeof line, "  %s %-24s %-44s over x %+6.0f y %+6.0f%s%s",
                          cut ? "CUT   " : hscroll ? "HSCRL " : "scroll", tag.c_str(), o.window.c_str(),
                          o.overX, o.overY, o.sbX ? " [x bar]" : "", o.sbY ? " [y bar]" : "");
            std::printf("%s\n", line);
            if (cut || hscroll) { ++failures; cutLines.push_back(line); }
        }
        std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4);
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        std::vector<uint8_t> flipped(px.size());
        for (int y = 0; y < H; ++y)
            std::copy_n(&px[static_cast<size_t>(H - 1 - y) * W * 4], W * 4,
                        &flipped[static_cast<size_t>(y) * W * 4]);
        const std::string path = out + "/" + shot + ".png";
        stbi_write_png(path.c_str(), W, H, 4, flipped.data(), W * 4);
    };
    // The machine's display for the Page Inspector's "page on screen": HGR
    // page 1 + MIXED, or back to the text screen the other shots were taken on.
    auto setScreen = [&](bool hgrMixed) {
        auto st = ctrl.lockState();
        Memory& mem = st.memory();
        mem.setUnattributedAccess(true);
        mem.memWrite(hgrMixed ? 0xC050 : 0xC051, 0);   // GRAPHICS / TEXT
        mem.memWrite(hgrMixed ? 0xC053 : 0xC052, 0);   // MIXED on / off
        mem.memWrite(0xC054, 0);                        // page 1
        mem.memWrite(hgrMixed ? 0xC057 : 0xC056, 0);   // HIRES / LORES
        mem.setUnattributedAccess(false);
    };
    // A state takes a few frames to settle (fit, popups opening, auto-resize).
    auto settle = [&](int W, int H, const std::string& name) {
        for (int i = 0; i < 4; ++i) frame(W, H, nullptr, name);
        frame(W, H, name.c_str(), name);
    };
    auto closePopups = [&](int W, int H) {
        closeAll = true;
        frame(W, H, nullptr, "");
        frame(W, H, nullptr, "");
    };

    struct Size { int w, h; };
    const Size sizes[] = { {1500, 900}, {1180, 760}, {960, 640}, {800, 560} };
    const float scales[] = { 1.0f, 1.5f };

    for (float sc : scales) {
        pom2::applyTheme(pom2::UiAccent::Amber, sc, 1.0f);
        for (const Size& s : sizes) {
            const int W = s.w, H = s.h;
            char pre[64];
            std::snprintf(pre, sizeof pre, "%dx%d_s%02d_", W, H, static_cast<int>(sc * 10 + 0.5f));
            auto name = [&](const char* what) { return std::string(pre) + what; };

            TA::reset(ed);
            TA::page(ed, 0, false);
            TA::tool(ed, Pencil);
            TA::fit(ed);
            settle(W, H, name("a_hgr_pencil"));
            TA::compare(ed,true);
            mouseAt = ImVec2(W*.52f,H*.47f);
            settle(W,H,name("a2_phase_preview"));
            mouseAt = ImVec2(-1,-1);
            TA::compare(ed,false);
            // Two-colour patterns: white on blue; violet/orange (whole
            // bytes, the panel says so); white over none, shifted.
            TA::mix(ed, 2, HgrColor::White, HgrColor::Blue);
            settle(W, H, name("a3_pattern_white_blue"));
            TA::mix(ed, 1, HgrColor::Violet, HgrColor::Orange);
            settle(W, H, name("a4_pattern_bytes"));
            TA::mix(ed, 2, HgrColor::White, HgrColor::Black, true, 1);
            settle(W, H, name("a5_pattern_none_shift"));
            // Rows (violet on even lines, orange on odd), then greys with
            // four mixes in the Recent row.
            TA::mix(ed, 8, HgrColor::Violet, HgrColor::Orange);
            TA::remember(ed);
            settle(W, H, name("a6_pattern_rows"));
            // Rows textured: violet/orange's four-ink shade 3 on the Shades row.
            TA::shade(ed, 3);
            settle(W, H, name("a6b_pattern_rows_shade"));
            TA::shade(ed, 0);
            TA::mix(ed, 1, HgrColor::Green, HgrColor::Blue); TA::remember(ed);
            TA::mix(ed, 3, HgrColor::Orange, HgrColor::White); TA::remember(ed);
            TA::mix(ed, 1, HgrColor::White, HgrColor::Black);
            TA::greys(ed, true); TA::remember(ed);
            settle(W, H, name("a7_pattern_greys_recent"));
            TA::greys(ed, false); TA::forgetMixes(ed);
            TA::mix(ed, 0, HgrColor::White, HgrColor::Black);

            TA::tool(ed, Select);
            TA::clip(ed);
            TA::status(ed, "Saved /Users/someone/Documents/Apple II/pictures/A_RATHER_LONG_NAME#062000");
            settle(W, H, name("b_select_clip_status"));

            TA::reset(ed);
            TA::tool(ed, Pencil);
            TA::magnifier(ed, true);
            settle(W, H, name("b2_magnifier"));
            TA::magnifier(ed, false);
            settle(W, H, name("b3_magnifier_off"));

            TA::reset(ed);
            TA::tool(ed, Text);
            TA::text(ed);
            TA::zoom(ed, 4);       // zoomed past the fit: the navigator shows
            settle(W, H, name("c_text_zoomed"));
            TA::fit(ed);
            if (!TA::font(ed, POM2_PROBE_FONT, 40)) return 1;
            settle(W, H, name("c2_text_truetype"));
            if (W == 1500 && sc == 1.f) {
                for (const char* mark : {"M", "."}) {
                    // An active InputText owns its buffer. Release it before
                    // replacing the text, then verify the requested character.
                    ImGui::ClearActiveID();
                    TA::caretAt(ed, 40, mark);
                    frame(W, H, nullptr, "");
                    for (ImGuiWindow* w : GImGui->Windows)
                        if (std::string(w->Name).find("/hgrtools_") != std::string::npos)
                            ImGui::ActivateItemByID(w->GetID("Fit to page"));
                    settle(W, H, name(*mark == '.' ? "c2_fitted_dot" : "c2_fitted_glyph"));
                    if (TA::typed(ed) != mark || !TA::fitted(ed)) { std::puts("FAIL: Fit to page"); return 1; }
                    TA::page(ed, 0, true);
                    if (TA::typed(ed) != mark || !TA::fitted(ed)) { std::puts("FAIL: fit lost on page flip"); return 1; }
                    TA::page(ed, 0, false);
                }
                TA::text(ed);
            }
            TA::sheet(ed);
            settle(W, H, name("c3_text_sheet"));
            TA::builtinFont(ed);
            // The font list open (its combo, activated as a click does), with
            // a recent font, one that has gone, and the host's own two.
            TA::recent(ed, POM2_PROBE_FONT);
            TA::recent(ed, "/nowhere/Gone Font.ttf");
            TA::fontError(ed, "Gone Font.ttf was not found (moved or deleted?): removed from the recent fonts.");
            settle(W, H, name("c4_text_error_inline"));
            for (ImGuiWindow* w : GImGui->Windows)
                if (std::string(w->Name).find("/hgrtools_") != std::string::npos &&
                    std::string(w->Name).rfind(kWindowTitle, 0) == 0)
                    ImGui::ActivateItemByID(w->GetID("##font"));
            settle(W, H, name("c5_text_font_list"));
            closePopups(W, H);
            TA::fontError(ed, "");
            // System fonts..., searched.
            TA::fontSearch(ed);
            settle(W, H, name("c6_system_fonts"));
            // Typed, as the keyboard does (an active field keeps its own copy).
            for (const char* c = "mono"; *c; ++c) {
                io.AddInputCharacter(static_cast<unsigned>(*c));
                frame(W, H, nullptr, "");
            }
            io.AddKeyEvent(ImGuiKey_DownArrow, true);
            frame(W, H, nullptr, "");
            io.AddKeyEvent(ImGuiKey_DownArrow, false);
            settle(W, H, name("c7_system_fonts_query"));
            if (W == 960 && sc == 1.f)
                std::printf("  system fonts: %zu found, %zu match \"mono\"\n",
                            TA::fontsFound(ed), TA::fontsShown(ed));
            closePopups(W, H);
            // Characters..., in a TrueType font and in the built-in one.
            if (!TA::font(ed, POM2_PROBE_FONT, 16)) return 1;
            settle(W, H, name("c8_truetype_controls"));
            TA::fontChars(ed);
            settle(W, H, name("c9_characters_truetype"));
            closePopups(W, H);
            TA::builtinFont(ed);
            TA::fontChars(ed);
            settle(W, H, name("c10_characters_builtin"));
            if (TA::fontCharCount(ed) < 200) {
                std::fprintf(stderr, "Characters: the built-in font listed %zu\n", TA::fontCharCount(ed));
                return 1;
            }
            closePopups(W, H);
            // A lo-res page: the panel says why there is no caret, greyed.
            TA::reset(ed);
            TA::page(ed, 1, false);
            TA::tool(ed, Text);
            TA::fit(ed);
            settle(W, H, name("c11_text_on_gr"));
            TA::page(ed, 0, false);

            TA::tool(ed, Palette);
            TA::fit(ed);
            settle(W, H, name("d_palette_shift"));

            TA::reset(ed);
            TA::page(ed, 2, false);
            TA::tool(ed, Rect);
            TA::fit(ed);
            settle(W, H, name("e_dhgr_rect"));
            openView = true;
            settle(W, H, name("e3_view_menu"));
            closePopups(W, H);

            TA::reset(ed);
            TA::page(ed, 1, true);
            TA::tool(ed, Fill);
            TA::fit(ed);
            settle(W, H, name("f_gr2_fill"));
            TA::mix(ed, 6, HgrColor::White, HgrColor::Black);
            TA::mix16(ed, 13, 6);
            settle(W, H, name("f2_gr2_fill_mix"));
            TA::mix(ed, 0, HgrColor::White, HgrColor::Black);
            TA::mix16(ed, 15, 0);

            TA::reset(ed);
            TA::page(ed, 0, false);
            TA::browser(ed, files, true);
            settle(W, H, name("h_browser_save"));
            closePopups(W, H);

            TA::page(ed, 2, false);
            TA::dhgrModel(ed, 3);
            TA::importPreview(ed, files + "/sunset.png");
            settle(W, H, name("i_import_dhgr"));
            if (W == 960 && sc == 1.f) {
                TA::dualPreview(ed, false);
                settle(W, H, name("i_dual_composite"));
                const auto bytes = TA::importBytes(ed);
                const auto compositePixels = TA::previewPixels(ed);
                const int canvas = host.canvasPipeline();
                auto* dialog = ImGui::FindWindowByName("Import preview##hgr");
                if (!dialog) return 1;
                ImGui::ActivateItemByID(dialog->GetID("Le Chat Mauve"));
                settle(W, H, name("i_dual_chat_mauve"));
                if (bytes != TA::importBytes(ed) || compositePixels == TA::previewPixels(ed) ||
                    host.canvasPipeline() != canvas) {
                    std::fprintf(stderr, "Dual output preview failed to switch decoders independently.\n");
                    return 1;
                }
            }
            closePopups(W, H);
            TA::page(ed, 0, false);
        }
    }

    // The Text tool's keys, end to end through ImGui (issue #28 review D1,
    // D2): a caret with the box NOT focused, then L typed — it types, the
    // tool stays Text (it used to pick Line); Enter stamps; Ctrl+Z with the
    // (empty) box focused undoes the stamp; Esc, Esc lifts the caret.
    {
        pom2::applyTheme(pom2::UiAccent::Amber, 1.0f, 1.0f);
        const int W = 960, H = 640;
        TA::reset(ed);
        TA::page(ed, 0, false);
        TA::tool(ed, Text);
        TA::fit(ed);
        TA::caretAt(ed, 200, "HE");
        focusEditor = true;
        for (int i = 0; i < 3; ++i) frame(W, H, nullptr, "");
        const auto key = [&](ImGuiKey k, unsigned ch, bool ctrl) {
            if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(k, true);
            if (ch) io.AddInputCharacter(ch);
            frame(W, H, nullptr, "");
            io.AddKeyEvent(k, false);
            if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false);
            for (int i = 0; i < 3; ++i) frame(W, H, nullptr, "");
        };
        const auto expect = [&](bool ok, const char* what) {
            if (!ok) { std::fprintf(stderr, "text keys: %s\n", what); ++failures; cutLines.push_back(std::string("  KEYS ") + what); }
        };
        key(ImGuiKey_L, 'l', false);
        expect(TA::isText(ed), "L picked a tool while the Text tool had a caret");
        expect(TA::typed(ed) == "HEl", "L did not type into the text");
        key(ImGuiKey_O, 'o', false);
        expect(TA::typed(ed) == "HElo", "O did not type (the box's own path)");
        key(ImGuiKey_Enter, 0, false);
        expect(TA::typed(ed).empty() && TA::undoSteps(ed) == 1, "Enter did not stamp");
        key(ImGuiKey_Enter, 0, false);
        expect(TA::undoSteps(ed) == 1 && TA::placed(ed), "Enter on an empty box did more than a new line");
        key(ImGuiKey_Z, 0, true);
        expect(TA::undoSteps(ed) == 0 && TA::redoSteps(ed) == 1, "Ctrl+Z did not undo the stamp from the empty box");
        key(ImGuiKey_Y, 0, true);
        expect(TA::undoSteps(ed) == 1, "Ctrl+Y did not redo the stamp");
        key(ImGuiKey_E, 'e', false);
        key(ImGuiKey_Escape, 0, false);
        expect(TA::typed(ed).empty() && TA::placed(ed), "Esc did not clear the text, keeping the caret");
        key(ImGuiKey_Escape, 0, false);
        expect(!TA::placed(ed), "a second Esc did not lift the caret");
        key(ImGuiKey_L, 'l', false);
        expect(!TA::isText(ed), "with no caret L is the Line tool again");
        // D6: the caret follows a page change (HGR x = 200 -> DHGR 100).
        TA::tool(ed, Text);
        TA::caretAt(ed, 200, "");
        TA::page(ed, 2, false);
        expect(TA::caretX(ed) == 100, "the caret was not rescaled to the DHGR page");
        TA::page(ed, 0, false);
        focusEditor = false;
        settle(W, H, "keys_after");
    }

    // The Page Inspector, at the editor's sizes and scales.
    monitor = true;
    using MA = hgrpaint::PageMonitorViewTestAccess;
    for (float sc : scales) {
        pom2::applyTheme(pom2::UiAccent::Amber, sc, 1.0f);
        for (const Size& s : sizes) {
            const int W = s.w, H = s.h;
            char pre[64];
            std::snprintf(pre, sizeof pre, "monitor_%dx%d_s%02d_", W, H,
                          static_cast<int>(sc * 10 + 0.5f));
            auto name = [&](const char* what) { return std::string(pre) + what; };

            MA::zoom(mon, 0);
            MA::panes(mon, false, 4, false);
            settle(W, H, name("a_text"));
            MA::follow(mon, 0, hgrpaint::PaneFollow::OnScreen);
            settle(W, H, name("b_follow"));

            // The split: A = HGR page 1 (the two-colour disc), B = TEXT
            // page 1 (the probe's line of text), the screen on HGR page 1
            // with MIXED on (the status line says so).
            setScreen(true);
            MA::panes(mon, true, 0, false, 4, false);
            settle(W, H, name("c_split"));
            // The mouse over the middle of A: the byte under it, in a tooltip.
            mouseAt = MA::paneCentre(mon, 0);
            settle(W, H, name("d_split_hover"));
            mouseAt = ImVec2(-1.0f, -1.0f);
            mon.setVertical(true);
            settle(W, H, name("split_vertical"));
            const auto upper = MA::paneCentre(mon, 0), lower = MA::paneCentre(mon, 1);
            if (upper.x != lower.x || upper.y >= lower.y || !mon.session().vertical) ++failures;
            mon.setVertical(false);
            // The default pair (on screen | not displayed) at 2x: scrolled.
            MA::follow(mon, 0, hgrpaint::PaneFollow::OnScreen);
            MA::follow(mon, 1, hgrpaint::PaneFollow::NotDisplayed);
            MA::zoom(mon, 2);
            panesMayScroll = true;
            settle(W, H, name("e_split_2x"));
            panesMayScroll = false;
            MA::zoom(mon, 0);
            setScreen(false);
        }
    }
    // At Fit in a short dock, each stacked page fills the available width.
    // Scroll through both pages to the last toolbar control.
    MA::panes(mon, true, 0, false, 4, false);
    mon.setVertical(true);
    settle(700, 300, "monitor_short_stacked_fit");
    auto* monitorWindow = ImGui::FindWindowByName(kMonitorTitle);
    const float pageWidth = MA::paneWidth(mon, 0);
    if (!monitorWindow || monitorWindow->ScrollMax.y <= 0 ||
        std::abs(pageWidth - monitorWindow->WorkRect.GetWidth()) > 2.0f) ++failures;
    if (monitorWindow) {
        ImGui::SetScrollY(monitorWindow, monitorWindow->ScrollMax.y);
        settle(700, 300, "monitor_short_stacked_options");
        if (monitorWindow->Scroll.y < monitorWindow->ScrollMax.y - 1) ++failures;
        ImGui::SetScrollY(monitorWindow, 0);
    }
    MA::panes(mon, true, 0, false, 4, false);
    mon.setVertical(true);
    const auto savedMonitor = mon.session();
    mon.setVertical(false);
    mon.restoreSession(savedMonitor);
    settle(460, 840, "monitor_portrait_vertical_fit");
    if (MA::paneCentre(mon, 0).y >= MA::paneCentre(mon, 1).y) ++failures;
    MA::panes(mon, true, 0, false, 2, true);
    mouseAt = MA::paneCentre(mon, 1);
    settle(460, 840, "monitor_portrait_linked_cursor");
    mouseAt = ImVec2(-1.0f, -1.0f);
    MA::zoom(mon, 2);
    panesMayScroll = true;
    settle(460, 840, "monitor_portrait_vertical_2x");
    panesMayScroll = false;
    monitor = false;

    // The Text editor, at the Paint editor's sizes and scales.
    textEd = true;
    using XA = textpaint::TextEditorTestAccess;
    for (float sc : scales) {
        pom2::applyTheme(pom2::UiAccent::Amber, sc, 1.0f);
        for (const Size& s : sizes) {
            const int W = s.w, H = s.h;
            char pre[64];
            std::snprintf(pre, sizeof pre, "text_%dx%d_s%02d_", W, H, static_cast<int>(sc * 10 + 0.5f));
            auto name = [&](const char* what) { return std::string(pre) + what; };

            XA::reset(ted);
            XA::page(ted, false, false);
            XA::cursor(ted, 5, 5);
            XA::fit(ted);
            settle(W, H, name("a_type_cursor"));

            XA::clip(ted);
            XA::status(ted, "Saved /Users/someone/Documents/Apple II/text/A_RATHER_LONG_NAME#060400");
            settle(W, H, name("b_select_clip_status"));

            XA::reset(ted);
            XA::tool(ted, 1);      // Pencil
            XA::zoom(ted, 4);
            settle(W, H, name("c_pencil_zoomed"));

            XA::page(ted, true, true);
            XA::tool(ted, 4);      // Eyedropper
            XA::fit(ted);
            settle(W, H, name("d_80col_page2"));

            XA::page(ted, false, false);
            XA::importPicture(ted, files + "/sunset.png");
            settle(W, H, name("e_import"));
            closePopups(W, H);

            // ALTCHARSET on: the third attribute reads MouseText, the bottom
            // bar's toggle is ticked, and the import offers the switch tick.
            // A row of flashing codes on page 1 for the grid and the canvas.
            auto altchar = [&](bool on) {
                auto st = ctrl.lockState();
                Memory& mem = st.memory();
                mem.setUnattributedAccess(true);
                mem.memWrite(on ? 0xC00F : 0xC00E, 0);
                mem.setUnattributedAccess(false);
                for (int i = 0; i < 32; ++i)
                    mem.memWrite(static_cast<uint16_t>(0x0480 + i), static_cast<uint8_t>(0x40 + i));
            };
            altchar(true);
            XA::cursor(ted, 3, 1);
            settle(W, H, name("f_altcharset_typing"));
            XA::importPicture(ted, files + "/sunset.png");
            settle(W, H, name("g_import_altcharset"));
            closePopups(W, H);
            altchar(false);
        }
    }
    textEd = false;

    // The host's text seams and the hold's guard, through the REAL
    // Pom2HgrPaintHost and controller (no ROM loaded: the built-in glyphs).
    // A ctest cannot build the host (it links GL and the native file
    // dialog), so these are checked here.
    {
        auto check = [&](bool ok, const char* what) {
            if (!ok) { ++failures; std::printf("FAIL host check: %s\n", what); }
        };
        auto lit = [](const std::array<uint8_t, 8>& rows) {
            int n = 0;
            for (uint8_t r : rows) for (int c = 0; c < 7; ++c) n += (r >> c) & 1;
            return n;
        };
        hgrpaint::IHgrPaintHost::CharSetGlyphs g;
        check(host.characterSetGlyphs(0, false, g), "characterSetGlyphs(0) reads the machine's glyphs");
        check(lit(g.rows[0xA0]) == 0, "a normal space is dark");
        check(lit(g.rows[0x20]) == 56, "an inverse space is all lit");
        std::vector<uint8_t> pg(0x400, 0xA0);
        pg[0] = 0x20;                                   // an inverse space at cell (0, 0)
        std::vector<uint32_t> px(280 * 192, 0);
        host.renderTextPageInSet(0, pg.data(), nullptr, false, false, px.data(), true);
        int cellLit = 0;
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 7; ++x) cellLit += (px[static_cast<size_t>(y) * 280 + x] & 0xFF) >= 0x80;
        check(cellLit == 56, "renderTextPageInSet draws the inverse space lit");

        // A pick in either editor writes no switch on the REAL host: every
        // page of the Paint editor's row, every page and width of the Text
        // editor's, with an input recording running — it survives them all
        // (a pick is no change by hand any more). Grouik's report of
        // 2026-12-22: a pick used to put its mode on the Apple II screen
        // (ctest paint_editor_display pins the same over PaintDisplayHold).
        {
            setScreen(true);                            // HGR mixed, page 1
            auto guest = [&] {
                auto st = ctrl.lockState();
                const Memory::DisplayState d = st.memory().getDisplayState();
                return std::array<bool, 9>{d.textMode, d.mixedMode, d.page2, d.hiRes, d.eightyStore,
                                           d.eightyCol, d.dhgr, d.an3, d.altChar};
            };
            const auto before = guest();
            std::string err;
            bool rec = false;
            {
                auto st = ctrl.lockState();
                rec = ctrl.beginInputRecordingLocked(err);
            }
            check(rec, "an input recording starts (for the pick sweep)");
            for (int mode = 0; mode <= 3; ++mode)
                for (int p2 = 0; p2 < 2; ++p2) {
                    TA::pick(ed, mode, p2 != 0);
                    check(guest() == before, "a Paint editor pick left every switch alone");
                }
            for (int p2 = 0; p2 < 2; ++p2)
                for (int c80 = 0; c80 < 2; ++c80) {
                    textpaint::TextEditorTestAccess::pick(ted, p2 != 0, c80 != 0);
                    check(guest() == before, "a Text editor pick left every switch alone");
                }
            using J = EmulationController::InputJournalMode;
            check(ctrl.inputJournalMode() == J::Recording, "the picks kept the input recording");
            if (rec) {
                {
                    auto st = ctrl.lockState();
                    ctrl.endInputJournalLocked("probe");
                }
                std::string whyEnded;
                (void)ctrl.takeInputRecording(whyEnded);
            }
            TA::page(ed, 0, false);
        }
        // The hold: the page shown → NotNeeded and not one switch written;
        // lost with the machine stopped → Suspended, nothing written; a
        // reset moves the restart count, and a hold armed before it is
        // refused under the lock.
        setScreen(false);                               // TEXT, page 1
        auto display = [&] {
            auto st = ctrl.lockState();
            const Memory::DisplayState d = st.memory().getDisplayState();
            return std::array<bool, 6>{d.textMode, d.mixedMode, d.page2, d.hiRes, d.eightyStore, d.eightyCol};
        };
        std::string why;
        const uint64_t r0 = host.machineRestarts();
        const auto before = display();
        check(host.holdShownPage(4, false, false, r0, why) == hgrpaint::IHgrPaintHost::HoldResult::NotNeeded,
              "holdShownPage: the page shown -> NotNeeded");
        check(display() == before, "holdShownPage wrote nothing while the page was shown");
        check(host.holdShownPage(4, true, false, r0, why) == hgrpaint::IHgrPaintHost::HoldResult::Suspended &&
              why.find("stopped") != std::string::npos, "holdShownPage: lost, machine stopped -> Suspended");
        check(display() == before, "holdShownPage wrote nothing while suspended");
        ctrl.hardReset();
        check(host.machineRestarts() != r0, "a reset moves the restart count");
        check(host.holdShownPage(4, true, false, r0, why) == hgrpaint::IHgrPaintHost::HoldResult::Suspended &&
              why == "the machine restarted", "a hold armed before a reset is refused");
    }

    // The sprite editor, from a docked column up. Its canvas pane is not
    // exempt: with Fit, the canvases must fit it (no scroll bar of its own).
    sprite = true;
    using SA = hgrsprite::HgrSpriteEditorTestAccess;
    const int spriteWidths[] = { 380, 465, 700, 1000, 1340 };
    constexpr int kSpriteH = 750;
    for (float sc : scales) {
        pom2::applyTheme(pom2::UiAccent::Amber, sc, 1.0f);
        for (const int W : spriteWidths) {
            char pre[64];
            std::snprintf(pre, sizeof pre, "sprite_%dx%d_s%02d_", W, kSpriteH,
                          static_cast<int>(sc * 10 + 0.5f));
            auto name = [&](const char* what) { return std::string(pre) + what; };

            SA::reset(sed, 2, 16);
            settle(W, kSpriteH, name("a_default"));

            SA::mag2(sed, 9);   // odd Byte X: the "hue flipped" note
            SA::status(sed, "Saved sprite /Users/someone/Documents/Apple II/sprites/A_RATHER_LONG_NAME.hgrspr");
            settle(W, kSpriteH, name("b_x2_odd_status"));

            SA::reset(sed, 2, 16);
            SA::dhgr(sed);
            settle(W, kSpriteH, name("c_dhgr_target"));

            SA::reset(sed, 8, 24);
            settle(W, kSpriteH, name("d_wide_8x24"));

            SA::reset(sed, 1, 96);
            settle(W, kSpriteH, name("e_tall_1x96"));
        }
    }
    SA::reset(sed, 2, 16);
    SA::frames(sed);
    settle(1180, 760, "sprite_frames");
    closePopups(1180, 760);
    SA::tables(sed);
    settle(1180, 760, "sprite_tables");
    closePopups(1180, 760);
    sprite = false;

    // Keep a drawing gesture held beyond the zoomed viewport. Its final
    // bounds must agree with the preview, including on the release frame.
    TA::reset(ed);
    TA::page(ed, 0, false);
    TA::zoom(ed, 6);
    auto drawFrame = [&] { frame(960, 640, nullptr, ""); };
    for (int i = 0; i < 4; ++i) drawFrame();
    ImGuiWindow* canvas = nullptr;
    for (ImGuiWindow* w : GImGui->Windows)
        if (w->Active && std::string(w->Name).find("/hgrcanvas_") != std::string::npos) canvas = w;
    if (!canvas) return 1;
    for (const int tool : {Line, Rect, Pencil}) {
        {
            auto state = ctrl.lockState();
            for (int addr = 0x2000; addr < 0x4000; ++addr)
                state.memory().memWrite(static_cast<uint16_t>(addr), 0);
        }
        TA::tool(ed, tool);
        TA::prepareEdgeDrag(ed);
        mouseAt = canvas->InnerRect.GetCenter();
        drawFrame();
        drawFrame();
        const auto start = canvas->Scroll;
        const auto undoBefore = TA::undoSteps(ed);
        io.AddMouseButtonEvent(0, true);
        drawFrame();
        const ImRect bounds = canvas->InnerClipRect;
        mouseAt.x = bounds.Max.x + 80;
        if (tool == Rect) mouseAt.y = bounds.Max.y + 80;
        for (int i = 0; i < 8; ++i) drawFrame();
        io.AddMouseButtonEvent(0, false);
        drawFrame();
        const auto origin = canvas->DC.CursorStartPos;
        const auto zoom = TA::canvasZoom(ed);
        const int x = static_cast<int>((bounds.Max.x - 0.5f - origin.x) / zoom);
        const int y = static_cast<int>((std::min(mouseAt.y, bounds.Max.y - 0.5f) - origin.y) / zoom);
        if (canvas->Scroll.x <= start.x || (tool == Rect && canvas->Scroll.y <= start.y) ||
            TA::undoSteps(ed) != undoBefore + 1 || !TA::painted(ed, x, y) ||
            TA::painted(ed, x + 1, y) || (tool == Rect && TA::painted(ed, x, y + 1))) {
            std::printf("FAIL: edge drag with tool %d at (%d,%d)\n", tool, x, y);
            return 1;
        }
        const auto released = canvas->Scroll;
        drawFrame();
        if (canvas->Scroll.x != released.x || canvas->Scroll.y != released.y) {
            std::puts("FAIL: scroll continued after release"); return 1;
        }
    }

    ed.releaseGL();
    sed.releaseGL();
    mon.releaseGL();
    ted.releaseGL();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    std::printf("\npaint_ui_probe: %d frames, PNGs in %s\n", frames, out.c_str());
    if (!cutLines.empty()) {
        std::printf("clipped or horizontally scrolled (%zu):\n", cutLines.size());
        for (const std::string& l : cutLines) std::printf("%s\n", l.c_str());
    }
    std::printf("paint_ui_probe: %s\n", failures ? "FAILED" : "OK");
    return failures ? 1 : 0;
}

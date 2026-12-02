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

// TextEditor — the Paint editor's equivalent for the TEXT pages: page 1
// ($0400) or 2 ($0800), 40 columns or 80 (aux + main, when the host has an
// aux bank), edited LIVE in the Apple II's memory with undo / redo.
//
//   * The canvas is the page rendered by the host's own text pipeline — the
//     machine's character generator, ALTCHARSET as the machine has it — so
//     it reads exactly like the screen.
//   * Type: click a cell, then type; arrows move, Return goes to the next
//     row (at the column clicked), Backspace steps back and blanks, Esc
//     ends. While the cursor is on, keys are text, never shortcuts.
//   * The attribute of typed characters: normal, inverse, flashing — or,
//     under ALTCHARSET, MouseText, which takes the flashing codes' place.
//   * Pencil (stamp the current character, picked in the character grid,
//     which draws all 256 screen codes with the machine's glyphs), Eraser,
//     Fill (the run of equal codes), Eyedropper, Select (copy / cut /
//     paste a block of cells, fill it), Clear page.
//   * Load / save the page as a raw binary named NAME#06AAAA (the host
//     exchange convention, HostFileTag.h: type $06, aux = the page base) —
//     1 KB, or the 2 KB aux + main pair in 80 columns.
//   * Import a picture: TextArt matches it against the glyphs of the
//     character set the user picks (TextEditor_Import.cpp).
//   * Never writes a screen hole (TextPageModel.h).
//
// Portable like hgrpaint/: ImGui and the IHgrPaintHost seam only (the Text
// editor's part of it is marked "Text editor" there). Pure rules in
// TextPageModel.h and TextArt.h, pinned by text_art.

#ifndef TEXTPAINT_TEXT_EDITOR_H
#define TEXTPAINT_TEXT_EDITOR_H

#include "TextArt.h"
#include "TextPageModel.h"
#include "hgrpaint/IHgrPaintHost.h"

#include <cstdint>
#include <string>
#include <vector>

namespace hgrpaint { namespace layout { class Flow; } }

namespace textpaint {

/// The zoom ladder, the Paint editor's rungs (1x .. 16x of 280 x 192).
inline constexpr int kZoomLadder[] = { 1, 2, 3, 4, 6, 8, 12, 16 };
inline constexpr int kZoomLadderCount = static_cast<int>(sizeof(kZoomLadder) / sizeof(kZoomLadder[0]));

class TextEditor
{
public:
    explicit TextEditor(hgrpaint::IHgrPaintHost* host);
    ~TextEditor();
    TextEditor(const TextEditor&) = delete;
    TextEditor& operator=(const TextEditor&) = delete;

    /// Draw the window body (the caller wraps it in Begin/End). `memory` is
    /// a 64 KB copy of main RAM, `aux` of the //e's aux bank (nullptr on a
    /// host without one: no 80 columns).
    void render(const std::vector<uint8_t>& memory,
                const std::vector<uint8_t>* aux = nullptr);

    /// Kept by the host app between sessions (settings `text_editor_*`).
    struct Session {
        bool page2 = false;
        bool col80 = false;
        int  zoomIdx = 2;
        bool fit = true;          ///< the page follows the window
        int  attr = 0;            ///< 0 normal, 1 inverse, 2 flashing / MouseText
        int  current = 0xAA;      ///< the Pencil's screen code ('*')
        std::string browserDir;
    };
    Session session() const;
    void restoreSession(const Session& s);

    /// Destroy the GPU textures (before the GL context goes). Idempotent.
    void releaseGL();

private:
    friend struct TextEditorTestAccess;   // tests/paint_ui_probe.cpp

    enum class Tool : uint8_t { Type = 0, Pencil, Eraser, Fill, Eyedropper, Select };
    static constexpr int kToolCount = 6;

    /// One byte change, replayable both ways. `addr` is the CPU address, with
    /// kAuxFlag for the aux half of an 80-column page.
    static constexpr uint32_t kAuxFlag = 0x10000;
    /// Not a byte: the ALTCHARSET switch (values 0 / 1), so a picture import
    /// that switched it is undone in one step with its bytes.
    static constexpr uint32_t kAltCharSwitch = 0x20000;
    struct Edit { uint32_t addr; uint8_t oldVal, newVal; };

    hgrpaint::IHgrPaintHost* host;

    // ── The page ──────────────────────────────────────────────────────────
    bool page2 = false;
    bool col80 = false;                 // the live view
    bool col80Wanted = false;           // the preference (the session keeps this one)
    uint64_t seenRestarts = ~uint64_t(0);   // host->machineRestarts() last frame
    int  cols() const { return col80 ? 80 : kCols; }
    uint16_t base() const { return pageBase(page2); }
    std::vector<uint8_t> shadow;        // 1 KB, or [aux 1 KB][main 1 KB]
    bool altChar = false;               // the machine's ALTCHARSET, this frame
    bool liveIie = false;
    bool flashOn = false;               // the machine's FLASH phase, this frame
    int  lastFrame = -10;               // the frame render() last ran (a closed window ends typing)
    void switchPage(bool toPage2, bool toCol80);
    // The page on the live screen (a pick, the notice's "Show it again");
    // `watchShown` then checks each frame it is still there.
    void showPickOnScreen();
    bool watchShown = false;
    hgrpaint::IHgrPaintHost::LiveVideo live;   // the switches, this frame
    bool liveKnown = false;
    void renderShownPageNotice(hgrpaint::layout::Flow& row);
    // "Keep on screen" in the page row (off at every launch, never saved).
    hgrpaint::PageHold hold;
    void setKeepOnScreen(bool on);
    void holdKeyboard();                // the keys are the editor's (typing)
    uint8_t cellAt(int x, int y) const;
    uint16_t cellAddress(int x, int y, bool* aux = nullptr) const;
    void setCell(int x, int y, uint8_t code);   // into the open edit
    void poke(uint32_t addr, uint8_t v);
    int shadowOffset(uint32_t addr) const;

    // ── Edits and history ─────────────────────────────────────────────────
    std::vector<Edit> pending;
    bool editOpen = false, editBatched = false;
    std::vector<std::vector<Edit>> undo, redo;
    void beginEdit(bool batch);
    void endEdit(bool mergeWithLast = false);
    void doUndo();
    void doRedo();
    void clearPage();

    // ── Tools ─────────────────────────────────────────────────────────────
    Tool tool = Tool::Type;
    Tool prevTool = Tool::Type;         // back after a one-shot Eyedropper pick
    void pickTool(Tool t);
    int  attr = 0;                      // 0 normal, 1 inverse, 2 flashing / MouseText
    Attr typedAttr() const;
    uint8_t current = 0xAA;             // the Pencil's code
    void fillRun(int x, int y, uint8_t code);

    // The cursor (Type tool).
    bool cursorOn = false;
    int  curX = 0, curY = 0, homeX = 0;
    bool typingRun = false;             // successive keys make one undo step
    void typeChar(unsigned ch);
    void moveCursor(int dx, int dy);
    bool typing() const { return cursorOn && tool == Tool::Type; }
    void handleKeys();

    // Selection and clipboard, in cells.
    bool hasSel = false, selecting = false;
    int  selX0 = 0, selY0 = 0, selX1 = 0, selY1 = 0;
    struct Clip { int w = 0, h = 0; std::vector<uint8_t> codes; } clip;
    bool pasting = false;
    int  pasteX = 0, pasteY = 0;
    void copySelection(bool cut);
    void pasteAt(int x, int y);
    void fillSelection(uint8_t code);

    // ── The canvas ────────────────────────────────────────────────────────
    std::vector<uint32_t> rgba;         // 560 x 192 at most
    void* tex = nullptr;
    int   zoomIdx = 2;
    bool  fitToWindow = true;
    float fitScale = 0.0f;
    bool  wantFit = false;
    float pinchAcc = 0.0f;
    bool  showGrid = false;
    bool  painting = false, erasingRmb = false;
    int   lastX = -1, lastY = -1;
    int   hoverX = -1, hoverY = -1;
    void zoomStep(int dir);
    void renderCanvas();

    // ── The machine's glyphs (the character grid, the status line) ────────
    hgrpaint::IHgrPaintHost::CharSetGlyphs glyphs;
    bool glyphsOk = false, glyphsAlt = false, pickerPhase = false;
    int  glyphsFrame = -1000;
    std::vector<uint32_t> pickerRgba;
    void* pickerTex = nullptr;
    void refreshGlyphs();
    bool lowercase() const { return !glyphsOk || glyphs.lowercase; }

    // ── Layout (TextEditor_Layout.cpp) ────────────────────────────────────
    std::string status;
    float bottomStripH = 0.0f;
    void renderTopBar();
    void renderToolPanel();
    void renderPicker();
    void renderBottom();
    float toolPanelWidth() const;

    // ── Files (TextEditor_Layout.cpp) ─────────────────────────────────────
    std::string browserDir;
    std::string filePath;
    enum class FileKind : uint8_t { LoadPage, SavePage, ImportPicture };
    FileKind browserKind = FileKind::LoadPage;
    bool browserOpen = false;
    char browserName[256] = {0};
    std::string overwritePath;          // a save waiting for "replace?"
    bool overwriteOpen = false;
    void openFile(FileKind kind);
    void fileAction(FileKind kind, const std::string& path);
    void renderFileBrowser();
    std::string saveTarget(const std::string& picked) const;
    bool loadPage(const std::string& path);
    bool savePage(const std::string& path);

    // ── Picture import (TextEditor_Import.cpp) ────────────────────────────
    struct Import {
        bool openNext = false;
        std::string name;
        art::Grey grey;
        art::Rgba shown;                // the original, shrunk for the GPU
        void* srcTex = nullptr;
        bool srcDirty = false;
        art::Params params;
        int  set = 0;                   // index into `sets`
        bool alt = false;               // the conversion's ALTCHARSET
        CodeFilter filter;
        std::vector<hgrpaint::IHgrPaintHost::CharSetInfo> sets;
        hgrpaint::IHgrPaintHost::CharSetGlyphs glyphs;
        bool glyphsOk = false;
        int  glyphSet = -1;
        bool glyphAlt = false;
        CharSet traits;
        art::Art result;
        bool dirty = true;              // convert again
        bool redraw = true;             // draw the preview again (a flash phase)
        bool previewPhase = false;
        bool switchAlt = true;          // Apply sets the machine's ALTCHARSET to `alt`
        std::vector<uint32_t> previewRgba;
        void* previewTex = nullptr;
        bool dragging = false;
        art::View dragView;
        art::Framing dragStart;
        double dragX = 0, dragY = 0;
    } imp;
    void openImport(const std::string& path);
    void renderImport();
    void importOriginal(float w, float h);
    void importPreview(float w);
    void importOptions();
    void closeImport();
};

} // namespace textpaint

#endif // TEXTPAINT_TEXT_EDITOR_H

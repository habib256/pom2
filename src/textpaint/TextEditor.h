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
//   * The page shown when the window OPENS (closed -> open, not a tab
//     coming back to the front) is the one on the Apple II's screen (page
//     and width), unless a page / width button or Keep on screen was
//     pressed since POM2 started or
//     the undo history holds an edit; that page is a transient, the saved
//     preference stays the last pick. A line in the top bar says when the
//     page edited is not the one on screen (TextPageModel.h pageOnScreen).
//   * Picking a page or a width edits it and changes nothing on the
//     machine: the screen, and the switches a program reads back, stay the
//     program's. Only "Keep on screen" (the opt-in hold, HgrPaintModel.h
//     PageHold) shows the page, and letting go of it puts the program's
//     display back.
//   * The Text tool (Tool::Type, "Text" on screen): click a cell, then
//     type — the keys fill the page cell after cell, and the end of a row
//     goes on to the start of the next; arrows move, Return goes to the
//     next row (at the column clicked), Backspace steps back and blanks,
//     Esc ends. While the Text tool is selected, keys are text, never
//     shortcuts: a key typed with no cursor on places one (under the mouse,
//     else where it last was) and types there; a second Esc leaves the tool.
//     The last cell of the page written, the page is full: further keys
//     write nothing and say so (nothing scrolls). A click in the character
//     grid types that code at the cursor (inverse, flashing, MouseText). On
//     a national character generator (the host says which) the accented
//     letters it draws are typed at their codes.
//   * The attribute of typed characters: normal, inverse, flashing — or,
//     under ALTCHARSET, MouseText, which takes the flashing codes' place.
//   * Pencil (stamp the current character, picked in the character grid,
//     which draws all 256 screen codes with the machine's glyphs), Eraser,
//     Fill (the run of equal codes), Eyedropper, Select (copy / cut /
//     paste a block of cells, fill it), Clear page.
//   * Load / save the page as a raw binary named NAME#06AAAA (the host
//     exchange convention, HostFileTag.h: type $06, aux = the page base) —
//     1 KB, or in 80 columns two 1 KB files, NAME#06AAAA (main) and
//     NAME.AUX#06AAAA (aux) (TextPageFiles.h).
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

    /// The window's open flag, every frame, drawn or not (the host's panel
    /// flag). Its false -> true edge is a TRUE open — the one moment the
    /// editor follows the page on screen; a docked tab hidden behind another
    /// or a collapsed window is still open and does not count.
    void noteWindowOpen(bool open)
    {
        if (open && !windowOpen) justOpened = true;
        windowOpen = open;
    }
    /// The host's window was not drawn this frame (closed, a tab behind
    /// another, collapsed): "Keep on screen" lets go at once and the
    /// program's display comes back. render() catches the same thing late,
    /// on the frame after a gap, for a host that does not call this.
    void noteWindowHidden();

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
    bool page2Wanted = false;           // the same for the page
    // The page a true open followed to the screen: a transient that wins over
    // the preferences until the next pick (never saved).
    bool openedOn = false, openedCol80 = false;
    bool windowOpen = false, justOpened = false;   // noteWindowOpen
    uint64_t seenRestarts = ~uint64_t(0);   // host->machineRestarts() last frame
    int  cols() const { return col80 ? 80 : kCols; }
    uint16_t base() const { return pageBase(page2); }
    std::vector<uint8_t> shadow;        // 1 KB, or [aux 1 KB][main 1 KB]
    bool altChar = false;               // the machine's ALTCHARSET, this frame
    bool liveIie = false;
    bool flashOn = false;               // the machine's FLASH phase, this frame
    int  lastFrame = -10;               // the frame render() last ran (a closed window ends typing)
    void switchPage(bool toPage2, bool toCol80);
    // A page / width button: edit that page; the machine's display is left
    // alone (TextEditor_Layout.cpp).
    void pickPage(bool p2, bool c80);
    hgrpaint::IHgrPaintHost::LiveVideo live;   // the switches, this frame
    bool liveKnown = false;
    ScreenText screenText() const;      // what of the text pages the screen shows
    // A page button pressed since POM2 started — a machine reset, a profile
    // switch or a session load does not clear it: the window then opens on
    // that pick, not on the page the screen shows (never saved).
    bool pickedByHand = false;
    // UI frames the page edited has been off the screen; the note waits for
    // kOffScreenNoteFrames (0.5 s at a 60 Hz UI, longer at a lower frame
    // rate) so a page-flipping program does not blink it.
    int offScreenFrames = 0;
    static constexpr int kOffScreenNoteFrames = 30;
    void renderHoldStatus(hgrpaint::layout::Flow& row);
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
    /// Replay one history step where the page still holds what it left;
    /// refused once when something else wrote there since (TextEditor.cpp).
    bool replayHistory(const std::vector<Edit>& ops, bool forward, bool force);
    int refusedReplay_ = 0;   // -1 an undo was refused, +1 a redo: the next one is forced
    void clearPage();

    // ── Tools ─────────────────────────────────────────────────────────────
    Tool tool = Tool::Type;
    Tool prevTool = Tool::Type;         // back after a one-shot Eyedropper pick
    Tool otherTool = Tool::Pencil;      // where Esc goes from the Text tool (the last other one)
    void pickTool(Tool t);
    int  attr = 0;                      // 0 normal, 1 inverse, 2 flashing / MouseText
    Attr typedAttr() const;
    uint8_t current = 0xAA;             // the Pencil's code
    void fillRun(int x, int y, uint8_t code);

    // The Text tool's cursor (TextPageModel.h TypingCursor: a cell, or past
    // the page's last one).
    bool cursorOn = false;
    int  curX = 0, curY = 0, homeX = 0;
    bool pastEnd = false;               // the last cell is written: the page is full
    TypingCursor cursor() const { return TypingCursor{curX, curY, pastEnd}; }
    void setCursor(const TypingCursor& c) { curX = c.x; curY = c.y; pastEnd = c.pastEnd; }
    void placeCursor(int x, int y);     // on, at this cell (a click, a first key)
    bool typingRun = false;             // successive keys make one undo step
    void typeChar(unsigned ch);         // a key: its screen code, or why not
    void typeCode(uint8_t code);        // a screen code at the cursor (a key, the grid)
    void writeAtCursor(uint8_t code);   // one key's edit, in the typing run's undo step
    void blankAtCursor();               // Backspace / Delete
    bool typing() const { return cursorOn && tool == Tool::Type; }
    void handleKeys();
    NationalSet national = NationalSet::None;   // the host's character set, refreshed with the glyphs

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
    bool  canvasHovered = false;        // the mouse is over the page (last frame)
    void zoomStep(int dir);
    void renderCanvas();

    // ── The machine's glyphs (the character grid, the status line) ────────
    hgrpaint::IHgrPaintHost::CharSetGlyphs glyphs;
    bool glyphsOk = false, glyphsAlt = false, pickerPhase = false;
    bool glyphsMouseText = false;
    int  glyphsFrame = -1000;
    std::vector<uint32_t> pickerRgba;
    void* pickerTex = nullptr;
    void refreshGlyphs();
    bool lowercase() const { return !glyphsOk || glyphs.lowercase; }
    bool mouseTextGlyphs() const { return !glyphsOk || glyphsAlt != altChar || glyphsMouseText; }

    // ── Layout (TextEditor_Layout.cpp) ────────────────────────────────────
    std::string status;
    float bottomStripH = 0.0f;
    void renderTopBar();
    void renderToolPanel();
    void renderPicker();
    void renderBottom();
    std::string shownChar(const ScreenChar& s) const;   // the letter a code shows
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

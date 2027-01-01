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

// Pom1 Apple 1 Emulator
// Copyright (C) 2000-2026 Verhille Arnaud
//
// HgrPaintEditor — an Apple II hi-res (HGR) paint window. Draws straight into
// the host's live HGR video RAM (via IHgrPaintHost::pokeByte) so strokes appear
// on the host screen in real time when that page is the one shown, and renders
// its own canvas through the host's NTSC pipeline (IHgrPaintHost::renderHgrPage)
// so what you paint is pixel-identical to what the emulator shows. It never
// changes which page or mode the machine shows: the page row picks the page
// EDITED; only View ▸ Keep this page on screen puts it on the screen.
//
// Emulator-agnostic: depends on ImGui, GL, IconsFontAwesome6, the IHgrPaintHost
// seam, and the sibling hgrpaint/ image-import modules (HgrConvert / Cam16 /
// HgrImageDecode, which need an external stb_image decoder on the include path —
// see IHgrPaintHost.h). Copy hgrpaint/ verbatim into POM2 and supply a host. The
// pure bit-plotting model lives in HgrPaintModel.h (unit-tested without any
// GL/ImGui dependency).
//
// Concept inspired by fadden's HGRTool (hgrtool.art, Apache-2.0) — independent
// C++/ImGui reimplementation.

#ifndef HGRPAINT_EDITOR_H
#define HGRPAINT_EDITOR_H

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "FontLibrary.h"
#include "HgrPaintModel.h"
#include "IHgrPaintHost.h"
#include "PaintFont.h"

namespace hgrpaint {

namespace layout { class Flow; }   // PaintLayout.h

class HgrPaintEditor
{
public:
    explicit HgrPaintEditor(IHgrPaintHost* host);
    ~HgrPaintEditor();
    bool takeSpriteSelection(PaintClip& result, bool& secondPage) {
        if (!sendSelection_) return false;
        sendSelection_ = false;
        result = clip;
        secondPage = page2;
        return true;
    }
    void pasteSprite(PaintClip sprite, bool secondPage);
    bool takeFocusRequest() {
        const bool requested = focusRequested_;
        focusRequested_ = false;
        return requested;
    }

    // Draw the window body (caller wraps in Begin/End). `memory` is the live
    // 64 KB host memory snapshot used as the read source for the canvas +
    // shadow; `aux` is the matching auxiliary-bank snapshot for the DHGR pages
    // (nullptr on hosts without one — the DHGR page entries are then hidden).
    void render(const std::vector<uint8_t>& memory,
                const std::vector<uint8_t>* aux = nullptr);
    // The host's window was not drawn this frame (closed, a tab behind
    // another, collapsed): "Keep this page on screen" lets go at once and
    // the program's display comes back. render() catches the same thing
    // late, on the frame after a gap, for a host that does not call this.
    void noteWindowHidden();

    // Session persistence — the host app round-trips this through its own
    // settings store so the editor reopens where it was left. `mode`:
    // 0 = HGR, 1 = GR, 2 = DHGR, 3 = DLGR (the double modes clamp to HGR
    // when the host lacks an aux bank).
    struct Session {
        int mode = 0;
        bool page2 = false;
        int zoomIdx = 2;
        bool ntscColor = true;
        bool fit = true;          // the page follows the window
        bool magnifier = false;   // the zoomed canvas beside the whole page
        float magnifierSplit = 0.6f;
        int canvasPipeline = 0;
        std::string browserDir;
        std::string font;         // the Text tool's font (textFontSession)
        std::string fontDir;      // where the font picker opens
        std::string fontRecent;   // the recent fonts, one settings string a line
        // The pens: primary and secondary colours (HGR HgrColor value, and
        // the 16-colour index), the pattern, its "none" secondary, its shift.
        int color = 1, color16 = 15, secondary = 0, secondary16 = 0;
        int pattern = 0, patternShift = 0;
        bool patternNone = false;
        bool patternGreys = false;  // black/white read the pattern by dot pairs
        int patternShade = 0;       // HgrMix::shade (the Rows pattern, HGR), 0 = none
        std::string recentMixes;    // formatPenMixes (HgrPaintModel.h)
    };
    Session session() const;
    void restoreSession(const Session& s);

    // The canvas in colour or in the monochrome preview (View ▸ Colour), for
    // a host whose own colour / black & white button drives it too.
    void setColour(bool on) { ntscColor = on; }

    // A font file offered from outside (a file dropped on the host's window):
    // the Text tool is selected and the font loaded — a TrueType or BDF
    // font, or a picture of characters. False when it could not be read;
    // the panel says why. No ImGui call: safe between two frames.
    bool offerFontFile(const std::string& path);
    // A picture dropped at screen point (x, y) — `atPointer` false: no point,
    // the focused window — is a sheet font for this editor: it was drawn last
    // frame, its Text tool is selected and the point is on its window.
    bool takesFontPictureDrop(bool atPointer, float x, float y) const;

    // Destroy GPU textures via the host. Call from the app's shutdown path BEFORE
    // the GL context is destroyed (the destructor runs too late). Idempotent.
    void releaseGL();

private:
    // The layout probe (tests/paint_ui_probe.cpp) sets tools, modes and
    // popups directly; nothing in the editor depends on it.
    friend struct HgrPaintEditorTestAccess;
    // Order is append-only: the toolbar/status name tables and shortcuts index
    // by these values, so new tools go at the end.
    enum class Tool : uint8_t { Pencil = 0, Eraser, Line, Rectangle, Ellipse, Fill,
                                Eyedropper, Select, PaletteShift, Text };
    static constexpr int kToolCount = 10;

    // One byte change: lets us replay forward (redo) or reverse (undo). `addr`
    // is the absolute CPU address, with kAuxFlag set for the DHGR AUX plane
    // (which shares the $2000/$4000 ranges with main).
    static constexpr uint32_t kAuxFlag = 0x10000;
    struct ByteEdit { uint32_t addr; uint8_t oldVal, newVal; };

    IHgrPaintHost* host;            // emulator seam (poke / render / file I/O)

    // Canvas rendering (host NTSC pipeline → local RGBA buffer → opaque
    // texture handle owned by the host's graphics backend — see IHgrPaintHost).
    std::vector<uint32_t> canvasRgba;   // kHiresWidth*kHiresHeight, host-rendered
    void* texture = nullptr;
    bool ntscColor = true;          // false → monochrome preview

    // Editing state. The top-bar selector picks one of eight pages from these
    // flags: HGR ($2000) / HGR2 ($4000) / GR ($0400) / GR2 ($0800) / DHGR /
    // DHGR2 (aux+main hires) / DLGR / DLGR2 (aux+main text — the double modes
    // are only offered when host->supportsDhgr()). The mode flags are mutually
    // exclusive; sixteenMode() groups the three 16-colour modes.
    bool page2 = false;             // false = page 1, true = page 2

    void renderPageButtons(layout::Flow& row);   // the page row (HgrPaintEditor_Layout.cpp)
    // A page-row pick: edit that page. It changes nothing on the machine —
    // the screen and the switches stay the program's (IHgrPaintHost.h).
    void pickPage(int mode, bool toPage2);
    int  pickedMode() const { return dlgrMode ? 3 : dhgrMode ? 2 : grMode ? 1 : 0; }
    // A page this machine can show (no double mode on a ][ / ][+): the
    // only ones the hold may put on screen.
    bool pickShowable() const;
    void renderHoldStatus(layout::Flow& row);
    // View ▸ Keep this page on screen (off at every launch, never saved):
    // the hold puts the page on screen and redoes that on a loss
    // (stepPageHold, HgrPaintModel.h); letting go puts the program's
    // display back (releasePageHold).
    PageHold hold_;
    void setKeepOnScreen(bool on);
    void releaseHold(const char* why);   // let go, with a status line, when armed
    int lastFrame_ = -10;               // a frame with no render(): the window was closed or hidden
    uint64_t seenRestarts_ = ~uint64_t(0);   // host->machineRestarts() last frame
    bool grMode = false;            // lo-res GR blocks (40×48)
    bool dhgrMode = false;          // IIe double hi-res (140×192, 16 colours)
    bool dlgrMode = false;          // IIe double lo-res (80×48, 16 colours)
    bool sixteenMode() const { return grMode || dhgrMode || dlgrMode; }
    int  grColor = 15;              // current 16-colour index 0..15 (15 = white)
    Tool tool = Tool::Pencil;
    Tool prevTool = Tool::Pencil;   // restored after a one-shot Eyedropper pick
    HgrColor color = HgrColor::White;
    bool phaseLock_ = false, compareHgr_ = false, simulating_ = false;
    void placeClip(int x, int y);
    std::pair<int, int> constrainedEnd(int lx, int ly) const;
    void previewHgr(int x, int y, HgrColor ink);
    int brushSize = 1;              // 1..7
    // MacPaint-style 8×8 fill pattern (0 = solid). Tiles in PAGE coordinates,
    // so overlapping strokes join seamlessly. Two colours: a set bit paints
    // the primary colour (left button: `color` / `grColor`), a clear bit the
    // SECONDARY one (`secondary_` / `secondaryIndex_`, the right button's,
    // black by default), or nothing when `mixNone_`
    // (the page shows through). `patternShift_` moves the pattern one cell
    // left (HgrPaintModel.h: why a white 25 % has a blue twin one dot over).
    // On the NTSC pipelines a two-colour pattern blends into real
    // intermediate tones. HgrPaintEditor_Pattern.cpp.
    int patternIdx = 0;
    bool mixNone_ = false;
    int patternShift_ = 0;
    bool greys_ = false;   // HgrMix::pairCells: a black/white mix makes greys
    // HgrMix::shade: 1..6 = a four-ink shade of the two colours, offered on
    // the Shades row while the pattern is Rows (HGR only); 0 = plain Rows.
    // Read only with patternIdx == Rows (currentMix / currentPen).
    int shade_ = 0;
    int activeShade() const;
    // A shade's dot, exactly where the plot lands (no column snap: the
    // texture is anchored to the screen), mirrors included.
    void applyShadePlot(int x, int y, const HgrMix& m);
    // The pens as one value, given back by the Recent row and the Shades.
    PenMix currentPen() const;
    void applyPen(const PenMix& p);
    // The mixes painted with (left button, a pattern other than Solid), most
    // recent first; the row shows those of the current palette (HGR / 16).
    static constexpr size_t kRecentMixes = 8;
    std::vector<PenMix> recentMixes_;
    void rememberMix();
    // Six shades of the primary built from the pens: with white then with
    // black, 25 / 50 / 75 % (three greys for a white or black primary).
    // Light to dark. HgrPaintEditor_Pattern.cpp.
    std::vector<PenMix> penShades() const;
    // The six four-ink shades of the primary/secondary pair (Rows), light to
    // dark — inspired by Blazing Paddles' textured hues (hgrShadeDot).
    std::vector<PenMix> pairShades() const;
    bool patternOn(int x, int y) const;   // the raw table bit (no shift)
    // Pattern-gated plot of the PRIMARY pen (Pencil, Line, shapes): each
    // pattern cell takes the primary or the secondary colour (hgrMixAt).
    // The Eraser, the right button and the Solid pattern paint `c` alone.
    // An HGR hue is a PAIR of dots, so it reads the pattern once a pair:
    // read per dot, the gap at one dot would erase what its partner just lit
    // ("V lines" in green would paint black). fillRegion follows the same rule.
    void applyPlotPat(int x, int y, HgrColor c);
    // The current mix for primary `c` (HGR) / its 16-colour index.
    hgrpaint::HgrMix currentMix(HgrColor c) const;
    int penIdx_ = -1;   // ≥ 0: the 16-colour plots paint this index (the mix's cell)
    // The tool panel's pattern section: the two colours and their swap,
    // None, Shift, Greys, the strip drawn in the two colours, the shades of
    // the primary and the recent mixes.
    void renderPatternOptions();
    void drawMixSwatch(const PenMix& p, float x0, float y0, float w, float h);
    bool mixSwatchButton(const char* id, const PenMix& p, float w, float h, bool selected);
    std::string penMixName(const PenMix& p) const;
    void swapColours();
    // Zoom ladder index (kZoomLadder[]). Mouse-wheel + Fit drive this.
    int zoomIdx = 2;                // → 3x
    float pinchAcc = 0.0f;          // two-finger pinch toward the next rung (ln)
    bool showGrid = false;
    bool rectFilled = false;
    bool showConflicts = false;     // palette-seam / DHGR-fringing overlay
    bool mirrorX = false;           // symmetric drawing about the vertical axis
    bool mirrorY = false;           // …and about the horizontal axis
    // Floating-paste preview as one textured quad, used only when the clip
    // has more colour runs than one draw list can hold as rects (renderCanvas).
    std::vector<uint32_t> pasteRgba;
    void* pasteTex = nullptr;
    bool wantFit = false;           // Fit was asked for (button, pinch)
    // Fit: the page fills the window and follows its size, at whatever
    // scale that takes; any zoom step leaves it for the ladder.
    bool  fitToWindow = true;
    float fitScale = 0.0f;          // the fitted scale this frame, 0 off Fit
    int  paletteMsbMode = 2;        // PaletteShift sub-mode: 0=clear,1=set,2=toggle

    // Text tool: a caret placed by clicking the canvas, then the font's glyphs stamped
    // in the current colour. textHomeX is the line-start column (carriage return /
    // word-wrap target). The buffer is the pending string in the tool-options box.
    bool textPlaced = false;
    int  textX = 0, textY = 0, textHomeX = 0;
    char textBuf[256] = {0};
    // Set when a canvas click (re)places the caret: the tool panel focuses the
    // text box next frame. Without it the host sees WantTextInput=false and
    // routes typing to the emulated keyboard instead of this InputText.
    bool focusTextInput = false;
    // The keys while the tool has a caret (TextToolPolicy.h, HgrPaintEditor_Text.cpp):
    // true when they went to the text, not to the shortcuts.
    bool handleTextKeys();
    bool textToolUsable() const { return !grMode && !dlgrMode; }   // GR / DLGR take no text
    void focusTextBox() { focusTextInput = true; textCaretToEnd_ = true; }
    void textNewLine();
    bool textBoxActive_ = false;          // the text box had the keyboard last frame
    bool textCaretToEnd_ = false;         // refocused: its cursor goes to the end, nothing selected
    static int textBoxCallback(struct ImGuiInputTextCallbackData* d);
    // Where the window was drawn last frame (takesFontPictureDrop).
    float winX0_ = 0, winY0_ = 0, winX1_ = 0, winY1_ = 0;
    bool winFocused_ = false;

    // The Text tool's font (HgrPaintEditor_Font.cpp): the built-in 8x8, the
    // machine's own characters, or a file (textFontPath). A saved one is read
    // at the tool's first use; the recent ones are listed with their settings.
    enum class FontKind : uint8_t { None, TrueType, Bdf, Sheet };   // the file loaded
    struct SheetPicture { int w = 0, h = 0; std::vector<uint8_t> rgba; };
    PaintFont textFont = PaintFont::builtin();
    PaintFont fontPreview; // bounded sample and character grid for large sizes
    const PaintFont& previewFont() const
    {
        return fontChoice == FontSource::File && fontKind == FontKind::TrueType &&
               fontPx > 128 ? fontPreview : textFont;
    }
    FontKind fontKind = FontKind::None;   // what is loaded (None: nothing)
    FontSource fontChoice = FontSource::Builtin;
    bool fontPending = false;             // restored, not read yet
    std::string textFontPath, textFontName;
    std::shared_ptr<const TrueTypeFace> fontFace;
    int fontPx = 16, fontThreshold = PaintFont::kDefaultThreshold;
    SheetPicture fontPicture;
    SheetLayout fontSheet;
    PaintFont loadedFont;                 // the Bdf font, kept whole
    PaintFont appleFont;                  // the machine's characters, when chosen
    std::string fontError;                // the last font action's failure or note, shown under the list
    std::string fontDir;                  // the font picker's folder (not the pictures')
    std::vector<FontSettings> recentFonts;
    std::vector<char> recentFound;        // per recent font: its file is there (list opening)
    bool appleCharsOffered = false;       // the host has a character generator (list opening)
    std::vector<IHgrPaintHost::BundledFont> bundledFonts_;   // "With POM2" (list opening)
    bool fontPopupShown_ = false;         // a font popup was drawn this frame: it owns the keys
    static constexpr int kFontFile = 2;   // browserSaveKind: picking a font
    // "System fonts..." (HgrPaintEditor_Font.cpp): file names found in the
    // system's font folders, searched as you type.
    struct FontSearch {
        std::vector<FontFileEntry> all;
        std::vector<int> shown;           // indexes into `all` the query matches
        std::vector<uint8_t> outline;     // per entry of `all`: 0 not read yet, else 1 + FontOutline
        bool refocus = false;             // typed while the field had lost the keys
        bool toEnd = false;               // …and its cursor goes after them
        char query[96] = {0};
        std::string lastQuery;
        int sel = 0;
        bool moved = false;               // the selection moved by key: scroll to it
        bool truncated = false;
        int sampleFor = -1;               // the entry the sample was read for
        bool sampleOk = false;
        PaintFont sample;
    };
    FontSearch fontSearch;
    bool openFontSearch = false, openFontChars = false;   // OpenPopup next
    std::vector<uint32_t> fontCharCodes;  // the Characters grid, read when it opens
    FontSettings currentFontSettings() const;
    void rememberFont();                  // the file font, first in the recent list
    bool chooseFont(const FontSettings& f);
    bool chooseFontFile(const std::string& path);   // the recent settings when it has some
    bool buildAppleFont(std::string& err);
    void resolvePendingFont();
    void renderFontList();
    void renderFontControls();
    void renderFontSearchPopup();
    void renderFontCharsPopup();
    void appendToText(uint32_t codePoint);
    static int fontSearchCallback(struct ImGuiInputTextCallbackData* d);
    // The navigator thumbnail is always shown when the image overflows the
    // viewport, and Save always stamps the POM1HGR screen-hole tag.

    // Selection + clipboard.
    bool hasSel = false;
    int  selX0 = 0, selY0 = 0, selX1 = 0, selY1 = 0;   // normalized on commit
    bool focusRequested_ = false;
    PaintClip clip;
    bool sendSelection_ = false;
    int spriteBlend_ = 0, spriteGrid_ = 0;
    bool repeatSprite_ = false;
    bool pasting = false;           // floating-paste mode active
    int  pasteX = 0, pasteY = 0;    // floating clip top-left (logical)

    // Canvas scroll plumbing for the minimap, in the LEFT tool panel (drawn
    // before the canvas each frame): renderCanvas captures these, renderMinimap
    // reads them, and a pending scroll is applied at the next canvas draw.
    float canvasScrollX = 0, canvasScrollY = 0;
    float canvasScrollMaxX = 0, canvasScrollMaxY = 0;
    bool  magnifier_ = false;
    bool  overviewShown_ = false;         // …and there was room for it last frame
    bool  fitBeforeMagnifier_ = true;     // closing it goes back to Fit
    float magnifierSplit_ = 0.6f;         // the canvas's share of the area
    bool  centreOnZoom_ = false;          // once at the new zoom, centre on (page points):
    float centreX_ = 0.0f, centreY_ = 0.0f;
    float canvasViewW = 0, canvasViewH = 0;
    float canvasScale = 1.0f;       // screen px per 280-eq column (the zoom)
    float canvasScaleY = 1.0f;      // screen px per scanline (zoom only)
    float pendingScrollX = -1, pendingScrollY = -1;

    // 8 KB shadow of the current page, refreshed from `memory` each frame.
    std::vector<uint8_t> shadow;

    // In-progress operation.
    bool dragging = false;
    bool rmbErase = false;                // right-button drag active (paints the secondary colour; black by default)
    bool panning  = false;                // middle-button canvas pan active
    float dragScrollCarryX = 0, dragScrollCarryY = 0;
    bool  pasteEdgeScrolled_ = false;     // the edge scroll moved the view under a floating clip
    int dragStartX = 0, dragStartY = 0;   // for Line/Rectangle/Ellipse
    int lastX = -1, lastY = -1;           // last canvas point of the active gesture
    int lastHoverX = -1, lastHoverY = -1; // persisted for the status bar
    std::vector<ByteEdit> stroke;         // (addr, old, new) edits this op
    // Stroke bracket nesting (see beginStroke/commitStroke). `strokeNest_` is
    // the number of open brackets — only the outermost starts and pushes an
    // undo step; bit i of `strokeBatchMask_` records whether level i opened a
    // host batch, so each commit closes exactly the batch its own begin
    // opened (a single bool would leave the host batcher stuck open).
    int      strokeNest_ = 0;
    uint32_t strokeBatchMask_ = 0;

    // Symmetric undo/redo: each entry is one operation's ByteEdit list.
    using History = std::vector<std::vector<ByteEdit>>;
    struct PageHistory { History undo, redo; };
    PageHistory parked_[8];
    HgrColor secondary_ = HgrColor::Black;
    int secondaryIndex_ = 0;
    History undo;
    History redo;

    std::string lastImageName;  // basename of the last successful load, save or PNG export
    std::string status;

    // File browser popup (Load / Save / Save PNG). Portable: std::filesystem only,
    // so it ports to POM2 with the rest of hgrpaint/. HGR images have no standard
    // extension (e.g. `PIC#062000`), so it lists every file with its byte size and
    // highlights the 8 KB ones rather than filtering by name.
    bool browserOpen = false;          // OpenPopup requested this frame
    bool browserForSave = false;       // false = Load/Import, true = Save
    bool browserImport = false;        // Load mode: import+convert an image (PNG/JPG) → HGR
    int  browserSaveKind = 0;          // 0 = raw 8 KB HGR, 1 = PNG export
    std::string browserDir;            // directory currently shown
    // The folder the browser shows: the font folder while picking a font.
    bool browsingFonts() const { return !browserForSave && browserSaveKind == kFontFile; }
    std::string& browserFolder() { return browsingFonts() ? fontDir : browserDir; }
    char browserSaveName[256] = {0};   // editable filename (Save mode)
    // Save target awaiting the "this file exists — overwrite?" confirmation
    // (empty = no confirmation pending).
    std::string browserOverwritePath;
    // The same question for a NATIVE save whose real target (NAME#06xxxx) is
    // not the name the OS dialog confirmed: open the popup next frame.
    bool nativeOverwriteOpen = false;
    // Image-import (ii-pix-style) options + interactive preview dialog (decode the
    // source once, then live-reconvert as the sliders move).
    bool  importStretch = false;       // false = fit + letterbox (keep aspect)
    bool  importDither  = true;        // error diffusion
    bool  importSerpentine = true;     // greyed out for HGR (NTSC decode is left-to-right only)
    float importDiffusion  = 0.7f;     // diffusion strength (ii-pix HGR error_fraction)
    int   importKernel = 1;            // 0 = Floyd-Steinberg, 1 = Jarvis-mod (HGR default)
    float importBrightness = 1.0f;
    float importContrast   = 1.0f;
    float importGamma      = 1.0f;
    float importColourNoise = 0.30f;   // 0 = vivid colour, 1 = clean black/white greys
    // DHGR import model: 0 = 560-dot analysis-by-synthesis with cross-column
    // refinement (ii-pix "4-pixel colour", the high-quality default); 1 = the
    // fast 140-px aligned block quantiser (Dazzle Draw-style, clean blocks);
    // 2 = 560×192 1-bit monochrome (ii-pix dhr_mono).
    int   importDhgrModel = 0;
    int   importOutput = 0;            // Composite, Le Chat Mauve, or both
    bool  previewChatMauve = false;    // decoder shown for the dual target
    bool  importPreviewOpen = false;   // OpenPopup requested this frame
    bool  importDirty = true;          // reconvert the preview
    bool  importSrcTexDirty = false;   // re-upload the source thumbnail texture
    std::string importSrcName;         // basename, for the status line
    std::vector<uint8_t>  importSrcRgba;   // decoded source image (RGBA)
    int importSrcW = 0, importSrcH = 0;
    // Source crop rectangle (in source pixels) selected interactively over the
    // source thumbnail; degenerate/inactive → whole image is imported.
    bool importCropActive   = false;   // a crop region is set
    bool importCropDragging = false;   // user is dragging a new crop rect
    int  importCropX0 = 0, importCropY0 = 0, importCropX1 = 0, importCropY1 = 0;
    int  importCropAnchorX = 0, importCropAnchorY = 0;   // drag anchor (source px)
    std::vector<uint8_t>  importPage;      // last converted 8 KB page
    std::vector<uint32_t> importPreview;   // rendered preview (kHiresWidth*Height)
    void* importPreviewTex = nullptr;
    void* importSrcTex = nullptr;          // source thumbnail (side-by-side preview)

    uint16_t baseAddr() const {
        if (grMode || dlgrMode) return page2 ? 0x0800 : 0x0400;   // text page
        return page2 ? 0x4000 : 0x2000;               // hi-res page (DHGR too)
    }
    // The type in a Save's "#TTAAAA" tag: BIN ($06), except the 2 KB DLGR
    // pair, which a BLOAD at its page would spread over $0400-$0BFF, both
    // text pages and the screen holes the slot firmware keeps state in:
    // typeless ($00), which BLOAD refuses.
    uint8_t saveTagType() const { return dlgrMode ? 0x00 : 0x06; }
    // Bytes the current page occupies: 8 KB HIRES, 1 KB lo-res GR text page,
    // 16 KB DHGR pair / 2 KB DLGR pair (aux plane first — the shadow layout).
    int pageBytes() const {
        return dhgrMode ? kDhgrPairSize : dlgrMode ? kDlgrPairSize
             : grMode ? 0x400 : kHiresSize;
    }
    // Bytes of ONE plane of a double mode (0 = single-plane mode).
    int planeBytes() const {
        return dhgrMode ? kHiresSize : dlgrMode ? 0x400 : 0;
    }
    // Logical canvas geometry. DHGR paints 140 fat colour pixels per line;
    // DLGR paints in a 560-dot space (blocks of 7 dots); HGR/GR keep the
    // historical 280-wide space. Each logical pixel is drawn `pxScreenW()`×
    // wider/narrower than an HGR one so the canvas keeps the same on-screen
    // footprint (280·zoom) in every mode.
    int   logicalW()  const { return dhgrMode ? kDhgrWidth
                                   : dlgrMode ? 2 * kHiresWidth : kHiresWidth; }
    int   texW()      const { return (dhgrMode || dlgrMode) ? 2 * kHiresWidth
                                                            : kHiresWidth; }
    float pxScreenW() const { return dhgrMode ? 2.0f : dlgrMode ? 0.5f : 1.0f; }

    // ── Shadow-offset ↔ host-address plumbing (plane-aware) ─────────────────
    // Double-mode shadows are [aux plane][main plane]; HGR/GR are main-only.
    // These map a shadow offset to the ByteEdit address encoding (kAuxFlag for
    // the aux plane) and poke the right plane on the host.
    uint32_t addrOfShadowOff(int off) const {
        const int pb = planeBytes();
        if (pb)
            return off < pb
                ? (kAuxFlag | static_cast<uint32_t>(baseAddr() + off))
                : static_cast<uint32_t>(baseAddr() + off - pb);
        return static_cast<uint32_t>(baseAddr() + off);
    }
    int shadowOffOfAddr(uint32_t addr) const {
        const int pb = planeBytes();
        const int rel = static_cast<int>(addr & 0xFFFF) - baseAddr();
        if (pb) return (addr & kAuxFlag) ? rel : rel + pb;
        return rel;
    }
    void hostPoke(uint32_t addr, uint8_t val) {
        if (!host) return;
        if (addr & kAuxFlag) host->pokeAuxByte(static_cast<uint16_t>(addr), val);
        else                 host->pokeByte(static_cast<uint16_t>(addr), val);
    }
    // Record + poke one shadow byte (assumes shadow[off] already holds newVal).
    void emitShadowEdit(int off, uint8_t oldVal) {
        if (phaseLock_ && !sixteenMode()) {
            shadow[off] = (oldVal & 128) | (shadow[off] & 127);
            if (shadow[off] == oldVal) return;
        }
        if (simulating_) return;
        const uint32_t addr = addrOfShadowOff(off);
        stroke.push_back({addr, oldVal, shadow[off]});
        hostPoke(addr, shadow[off]);
    }

    // Render the shadow page through the host NTSC pipeline into a texW()×
    // kHiresHeight RGBA buffer (host-rendered, what the canvas shows).
    void renderShadow(uint32_t* out, bool mono);

    // Paint helpers (operate on shadow + emit writes + accumulate undo).
    // applyPlot honours the mirror-symmetry toggles (every brush/shape tool
    // inherits them); applyPlotRaw is the single-point primitive used by the
    // region-based operations (paste, text stamp) that must NOT mirror.
    // `whiteGroup` (0/1): a White dot also sets its byte's bit 7 (a mix with
    // a hue); `inByte`: a hue is placed inside the dot's own byte, never
    // snapped across into the next one (a byte-cell mix, HgrPaintModel.h);
    // `whitePen` false: a White dot is that one dot (a pattern's cell), never
    // the white pen's partner of a lone dot (applyWhiteDot).
    void applyPlot(int x, int y, HgrColor c, int whiteGroup = -1, bool inByte = false,
                   bool whitePen = true);
    void applyPlotRaw(int x, int y, HgrColor c);
    void applyHueInByte(int x, int y, HgrColor c);
    static int hueDotInByte(int x, HgrColor c);   // the dot applyHueInByte lights
    void applyBytePalette(int x, int y, int group);
    // applyPlot's white on an HGR page: a lone dot lit before this stroke
    // gets its pair partner, so it turns white (HgrPaintEditor.cpp). The
    // Solid pen only: a pattern's white cell is exact (applyPlotPat).
    void applyWhiteDot(int x, int y);
    // Plot an explicit 16-colour index at logical (x,y) in GR (canvas px →
    // block) or DHGR (colour pixel) — the paste path, which must not go
    // through the current grColor.
    void applyIdxPlot(int x, int y, int colorIndex);
    // True when the clipboard content can paste into the current mode.
    bool clipUsableHere() const {
        // Same colour space AND the same sample geometry: a GR/DLGR clip's
        // samples are 7x4 block replicas, a DHGR clip's are single pixels, and
        // all three modes are `sixteen`, so that flag alone would let a
        // block clip paste (and rotate) as a per-pixel one.
        return clip.w > 0 && clip.sixteen == sixteenMode() &&
               clip.blockMode == (grMode || dlgrMode);
    }
    // GR (lo-res) variants: map the 280×192 canvas pixel to a 40×48 block. In GR
    // mode applyPlot routes here; HgrColor::Black erases (colour 0), anything else
    // paints the current grColor. grFloodFill floods over equal block colour.
    void applyGrPlot(int x, int y, HgrColor c);
    void grFloodFill(int x, int y, int colorIndex);
    // DHGR variants: paint 140×192 16-colour pixels into the aux+main pair.
    void applyDhgrPlot(int x, int y, HgrColor c);
    void dhgrFloodFill(int x, int y, int colorIndex);
    // DLGR variants: 80×48 blocks (7 dots × 4 px each in the 560-dot space).
    void applyDlgrPlot(int x, int y, HgrColor c);
    void dlgrFloodFill(int x, int y, int colorIndex);
    // Top-bar page selector; mode: 0 = HGR, 1 = GR, 2 = DHGR, 3 = DLGR
    // (Session::mode uses the same encoding).
    void switchPage(int mode, bool toPage2);
    void paintBrush(int cx, int cy, HgrColor c);
    void paintLine(int x0, int y0, int x1, int y1, HgrColor c);
    void paintRect(int x0, int y0, int x1, int y1, HgrColor c, bool filled);
    void paintEllipse(int x0, int y0, int x1, int y1, HgrColor c, bool filled);
    void floodFill(int x, int y, HgrColor c);
    void beginStroke(bool batch = false);   // batch=true coalesces the host pokes
    void commitStroke();
    // Close a stroke a clipboard op would otherwise NEST inside. Gate on the
    // bracket, not on `dragging` alone: a Select rubber-band sets that and
    // opens NO bracket, and flushing it would cancel the drag, leaving the
    // selection frozen where Ctrl+C/X was pressed.
    void flushOpenStroke()
    {
        // The right-button drag is an open stroke too.
        if ((dragging || rmbErase) && strokeNest_ > 0) {
            commitStroke(); dragging = false; rmbErase = false;
        }
    }
    /// `force`: past a byte something else changed (applyOpsOverChanges);
    /// without it such a step is refused whole.
    bool applyOps(const std::vector<ByteEdit>& ops, bool forward, bool force);
    bool applyOpsOverChanges(const std::vector<ByteEdit>& ops, bool forward);
    int  refusedReplay_ = 0;   ///< the last undo (-1) or redo (1) was refused: the next one forces
    void doUndo();
    void doRedo();
    void clearPage();
    void handleShortcuts();

    // Selection / clipboard.
    void copySelection(bool cut);
    void startPaste();
    // HGR sprites carry a palette, DHGR sprites carry transparent colour 0.
    // Full pages sent by Disk Commander also use pasteSprite but are opaque.
    bool isSpriteClip() const { return clip.spritePalette >= 0 || (clip.sixteen && clip.seeThrough); }
    void pasteFloatingAt(int destX, int destY);   // commit the clip as one stroke
    // Palette-shift tool: flip a whole byte column's high bit.
    void paintPaletteByte(int lx, int ly);
    // Text tool (HgrPaintEditor_Text.cpp): stamp `text` from the caret, in
    // colour `c`; the tool's options; the ghost of what Stamp would draw.
    void stampText(const char* text, HgrColor c);
    void renderTextOptions();
    void renderFontOptions();
    void drawTextPreview(struct ImDrawList* dl, const struct ImVec2& origin,
                         float xs, float ys) const;
    bool loadTextFont(const std::string& path, std::string& err);
    std::string fittedText_; // one UTF-8 character, until manually repositioned or stamped
    int64_t singleTextMark() const;
    bool fitTextToPage(uint32_t mark);
    void applyTextFont();       // textFont from the choice and its settings
    std::string textFontSession() const;
    void restoreTextFont(const std::string& saved);

    // ── The window's layout (HgrPaintEditor_Layout.cpp) ──────────────────
    // Every row wraps to the window's width (layout::Flow) and every size
    // follows the font, so nothing is clipped at a small window or a large
    // UI zoom; the bottom strip's height is measured, not assumed.
    void renderTopBar();        // page row + toolbar (file · edit · zoom · View · help · status)
    void zoomStep(int dir);     // one ladder rung; leaves Fit
    void renderViewPopup();     // the toolbar's View menu: grid, seams, colour
    void renderToolPanel();     // left palette: tool buttons, the tool's options, navigator
    float toolPanelWidth() const;
    void renderColorBar(layout::Flow& row);   // colour palette along the bottom
    // GR / DHGR colour `i` as the canvas paints it: the host's block colours
    // (a PAL //e's encoder) when it gives them, else kGrPalette (_Layout.cpp).
    unsigned grSwatch(int i) const;
    float bottomStripH = 0.0f;  // colour bar + status line, measured last frame
    void openFileBrowser(bool forSave, int saveKind = 0, bool importMode = false);
    // Carry out a Load / Save / Save PNG / Import on `fullPath` (shared by the
    // native picker and the ImGui browser). Returns false only on a failed save
    // (so the ImGui browser keeps its popup open); true otherwise.
    bool performFileAction(bool forSave, int saveKind, bool importMode,
                           const std::string& fullPath);
    void renderFileBrowser();   // modal file picker for Load / Save / Save PNG / Import
    // The path a Save will actually write (raw-page saves append the SD-card
    // "#06AAAA" tag) — what the overwrite check has to look at.
    std::string resolvedSaveTarget(const std::string& full) const;
    void openImportPreview(const std::string& path); // decode + open the interactive preview
    void renderImportPreview();                       // modal: sliders + live preview + apply
    void renderCanvas(float paneW = 0.0f, float paneH = 0.0f);   // 0: all there is
    // The magnifier: the canvas beside the whole page (HgrPaintEditor_Magnifier.cpp).
    void renderCanvasArea();
    void setMagnifier(bool on);
    void pageOverview(const char* id, float w, float h);
    void centreCanvasOn(float x, float y);
    void centreAfterZoom();
    static float clampMagnifierSplit(float share);
    void refreshShadow(const std::vector<uint8_t>& memory,
                      const std::vector<uint8_t>* aux);
    void renderMinimap();       // navigator thumbnail, drawn in the left tool panel
    std::string sizeText(int lx, int ly) const;
    void renderStatusBar(layout::Flow& row, int lx, int ly, bool hovered);
    void renderFileRow(layout::Flow& row);   // Load · Import · Save · Save PNG
};

} // namespace hgrpaint

#endif // HGRPAINT_EDITOR_H

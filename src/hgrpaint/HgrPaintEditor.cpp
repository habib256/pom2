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
// HGR paint editor — see HgrPaintEditor.h. Independent reimplementation
// inspired by fadden's HGRTool (concept only).

#include "HgrPaintEditor.h"
#include "TextToolPolicy.h"
#include "HgrConvert.h"          // image → HGR import (ii-pix-style, all in hgrpaint/)
#include "HgrPaintEditorTables.h"
#include "HgrPageTag.h"
#include "PaintLayout.h"            // layout::holdKeyboard: the editors' key rule

#include "imgui.h"
#include "IconsFontAwesome6.h"   // FA-solid glyphs (merged into the UI font, like bench/)
#include "HostFileTag.h"
#include "Utf8Path.h"
// No GL/GLFW include: all texture work goes through IHgrPaintHost::uploadTexture/
// destroyTexture so this portable module stays backend-agnostic (see the header).

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <map>
#include <string>
#include <utility>
#include <vector>

using hgrpaint::HgrColor;

namespace {

// microSD "SD CARD OS" tagged-filename helpers. That firmware stores no header:
// a file's type + load address live in its NAME, as "NAME#TTAAAA" (TT = type,
// 06 = binary; AAAA = hex load address). So an HGR page saved for $2000 must be
// named "NAME#062000" for `@L NAME` / `LOAD NAME` to place it at $2000. See
// src/MicroSD.cpp::parseTag. `loadAddr` is the page base ($2000/$4000, or the
// $0400/$0800 lo-res base — same convention, type still 06 = binary).
std::string sdCardTag(uint16_t loadAddr, uint8_t type = 0x06)
{
    char t[8];
    std::snprintf(t, sizeof(t), "#%02X%04X", type, loadAddr);
    return std::string(t);
}

// A trailing tag (HostFileTag.h's rule) removed: the default name of a Save takes the CURRENT
// page's tag, not the one of the file last loaded in another mode (an 8 KB
// HGR page saved as NAME#060400 BLOADed over the text page; bug hunt
// 2026-12-09).
std::string withoutTag(std::string base)
{
    base.resize(base.size() - pom2::hostFileTagLength(base));
    return base;
}

// Turn a raw basename into an SD-CARD-OS-loadable default: strip a legacy ".hgr"
// extension, and append "#06AAAA" unless the name is already tagged (contains
// '#'). Empty → "IMAGE". Keeps the round-trip @S/@L compatible.
std::string sdCardDefaultName(std::string base, uint16_t loadAddr, uint8_t type = 0x06)
{
    // Drop a trailing ".hgr" (any case) — the tag replaces the extension.
    auto dot = base.find_last_of('.');
    if (dot != std::string::npos) {
        std::string ext = base.substr(dot + 1);
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == "hgr") base.erase(dot);
    }
    if (base.empty()) base = "IMAGE";
    if (base.find('#') != std::string::npos) return base;   // already tagged
    return base + sdCardTag(loadAddr, type);
}

} // namespace

using namespace hgrpaint::tables;

hgrpaint::HgrPaintEditor::HgrPaintEditor(IHgrPaintHost* host_)
    : host(host_),
      // Sized for the widest mode (DHGR renders 560 dots); HGR/GR only fill
      // the first kHiresWidth×kHiresHeight pixels and upload with texW().
      canvasRgba(static_cast<size_t>(2 * kHiresWidth) * kHiresHeight, 0),
      shadow(kHiresSize, 0)
{
}

hgrpaint::HgrPaintEditor::~HgrPaintEditor()
{
    releaseGL();   // no-op if the host already released them before context teardown
}

hgrpaint::HgrPaintEditor::Session hgrpaint::HgrPaintEditor::session() const
{
    Session s;
    s.mode = dlgrMode ? 3 : dhgrMode ? 2 : grMode ? 1 : 0;
    s.page2 = page2;
    s.zoomIdx = zoomIdx;
    s.ntscColor = ntscColor;
    s.fit = fitToWindow;
    s.canvasPipeline = host ? host->canvasPipeline() : 0;
    s.font = textFontSession();
    s.browserDir = browserDir;
    s.fontDir = fontDir;
    s.fontRecent = formatRecentFonts(recentFonts);
    s.color = static_cast<int>(color); s.color16 = grColor;
    s.secondary = static_cast<int>(secondary_); s.secondary16 = secondaryIndex_;
    s.pattern = patternIdx; s.patternShift = patternShift_; s.patternNone = mixNone_;
    s.patternGreys = greys_;
    // shade_, not activeShade(): on a 16-colour page no shade is active, and
    // saving that dropped the HGR pen's shade (bug hunt 2026-12-17).
    s.patternShade = patternIdx == kPatternRows ? std::clamp(shade_, 0, kShadeLevels) : 0;
    s.recentMixes = formatPenMixes(recentMixes_);
    return s;
}

void hgrpaint::HgrPaintEditor::restoreSession(const Session& s)
{
    // Not narrowed to what the machine shows: the profile is not applied yet
    // at launch. render() falls back on a machine without double modes.
    switchPage(std::clamp(s.mode, 0, 3), s.page2);
    zoomIdx = std::clamp(s.zoomIdx, 0, kZoomLadderCount - 1);
    fitToWindow = s.fit;
    ntscColor = s.ntscColor;
    if (host) host->setCanvasPipeline(s.canvasPipeline);
    recentFonts = parseRecentFonts(s.fontRecent);
    restoreTextFont(s.font);
    browserDir = s.browserDir;
    fontDir = s.fontDir;
    color = static_cast<HgrColor>(std::clamp(s.color, 0, 5));
    // As switchPage: on a 16-colour page a black `color` is the eraser.
    if (sixteenMode() && color == HgrColor::Black) color = HgrColor::White;
    secondary_ = static_cast<HgrColor>(std::clamp(s.secondary, 0, 5));
    grColor = s.color16 & 15; secondaryIndex_ = s.secondary16 & 15;
    patternIdx = std::clamp(s.pattern, 0, kPatternCount - 1);
    patternShift_ = s.patternShift ? 1 : 0; mixNone_ = s.patternNone;
    greys_ = s.patternGreys;
    shade_ = patternIdx == kPatternRows ? std::clamp(s.patternShade, 0, kShadeLevels) : 0;
    // A shade textures Rows only. The parser does not know which pattern is
    // Rows: an edited "…,1,0,0,0,3" (50 % with a shade) drew as 50 % in the
    // Recent row and gave Rows shade 3 when clicked (applyPen).
    recentMixes_.clear();
    for (PenMix p : parsePenMixes(s.recentMixes, kPatternCount, kRecentMixes)) {
        if (p.pattern != kPatternRows) p.shade = 0;
        if (std::find(recentMixes_.begin(), recentMixes_.end(), p) == recentMixes_.end())
            recentMixes_.push_back(p);
    }
}

// One rung of the ladder, from the buttons and the keys. Out of Fit, zoomIdx
// is the largest rung not above the fitted scale: a step down lands there
// when the fitted scale sat between two rungs, a step up on the next one.
void hgrpaint::HgrPaintEditor::zoomStep(int dir)
{
    const bool between = fitToWindow && fitScale > 0.0f &&
                         static_cast<float>(kZoomLadder[zoomIdx]) < fitScale;
    fitToWindow = false;
    if (dir < 0 && between) return;
    zoomIdx = std::clamp(zoomIdx + dir, 0, kZoomLadderCount - 1);
}

void hgrpaint::HgrPaintEditor::releaseGL()
{
    // Destroy GPU textures via the host. Call this BEFORE the GL context is torn
    // down at shutdown — the destructor runs after that, so deleting here (and
    // zeroing the handles) avoids GL calls on a dead context.
    if (host) {
        if (texture)          host->destroyTexture(texture);
        if (importPreviewTex) host->destroyTexture(importPreviewTex);
        if (importSrcTex)     host->destroyTexture(importSrcTex);
        if (pasteTex)         host->destroyTexture(pasteTex);
    }
    texture = importPreviewTex = importSrcTex = nullptr;
    pasteTex = nullptr;
}

void hgrpaint::HgrPaintEditor::renderShadow(uint32_t* out, bool mono)
{
    if (!host) return;
    if (dhgrMode)
        host->renderDhgrPage(shadow.data(), shadow.data() + kHiresSize, out, mono);
    else if (dlgrMode)
        host->renderDlgrPage(shadow.data(), shadow.data() + 0x400, out, mono);
    else
        host->renderHgrPage(shadow.data(), out, mono, grMode);
}

// ─────────────────────────────────────────────────────────────
// Painting primitives (operate on the shadow, emit writes, record undo)
// ─────────────────────────────────────────────────────────────

// beginStroke/commitStroke NEST. A plain bool here was a real defect: an
// operation started inside an open stroke (Ctrl+C/X during a shape drag, an
// undo replay fired mid-stroke) cleared the outer stroke's undo ops, and its
// commit flipped the single `strokeBatching` flag off — so the OUTER commit
// skipped its endBatch() and left PaintCardBatcher stuck at depth 1: every
// later poke queued into a batch nobody ever committed, the canvas diverging
// from the Apple screen for the rest of the session.
//
// The counter makes the pairing exact: only the outermost bracket starts a new
// undo step and pushes it, and each level remembers (in `strokeBatchMask_`)
// whether IT opened a host batch, so each begin/end pair matches its own.
void hgrpaint::HgrPaintEditor::beginStroke(bool batch)
{
    // The mask is the record of who opened a batch, so a level it cannot
    // record must not open one either: `strokeNest_ >= 31` used to still call
    // beginBatch() while commitStroke() — which reads the same mask — skipped
    // the matching endBatch(), re-creating the very leak the counter exists to
    // prevent, only 31 levels deeper. Beyond 31 an outer batch is open anyway.
    const bool doBatch = batch && host && strokeNest_ < 31;
    if (strokeNest_ == 0) stroke.clear();
    if (strokeNest_ < 31) {
        if (doBatch) strokeBatchMask_ |=  (1u << strokeNest_);
        else         strokeBatchMask_ &= ~(1u << strokeNest_);
    }
    ++strokeNest_;
    if (doBatch) host->beginBatch();
}

void hgrpaint::HgrPaintEditor::commitStroke()
{
    // Unbalanced commit (the Select-rectangle drag ends with one and never
    // opened a stroke): nothing to close, and nothing to push.
    if (strokeNest_ == 0) return;
    --strokeNest_;
    if (strokeNest_ < 31 && (strokeBatchMask_ & (1u << strokeNest_))) {
        strokeBatchMask_ &= ~(1u << strokeNest_);
        if (host) host->endBatch();
    }
    if (strokeNest_ > 0) return;   // inner bracket: keep accumulating into the outer step
    if (stroke.empty()) return;
    refusedReplay_ = 0;
    undo.push_back(std::move(stroke));
    stroke.clear();
    if (undo.size() > 64) undo.erase(undo.begin());
    // A fresh edit invalidates any redo history.
    redo.clear();
}

void hgrpaint::HgrPaintEditor::applyGrPlot(int x, int y, HgrColor c)
{
    // Map the shared 280×192 canvas pixel to a 40×48 lo-res block (7×4 px each).
    if (x < 0 || x >= kHiresWidth || y < 0 || y >= kHiresHeight) return;
    const int bx = x / 7, by = y / 4;
    const int idx = c == HgrColor::Black ? 0 : (penIdx_ >= 0 ? penIdx_ : rmbErase ? secondaryIndex_ : grColor);   // eraser/black → colour 0
    const int probe = hgrpaint::grBlockOffset(bx, by);
    if (probe < 0) return;
    const uint8_t old = shadow[probe];
    const int off = hgrpaint::plotGrBlock(shadow.data(), bx, by, idx);
    if (off < 0) return;   // nibble already that colour → no change
    emitShadowEdit(off, old);
}

void hgrpaint::HgrPaintEditor::applyDhgrPlot(int x, int y, HgrColor c)
{
    // x is a LOGICAL DHGR colour pixel (0..139); y a scanline.
    const int idx = c == HgrColor::Black ? 0 : (penIdx_ >= 0 ? penIdx_ : rmbErase ? secondaryIndex_ : grColor);   // eraser/black → colour 0
    int offs[2];
    const int n = hgrpaint::dhgrPixelOffsets(x, y, offs);
    if (n == 0) return;
    const uint8_t old0 = shadow[offs[0]];
    const uint8_t old1 = (n > 1) ? shadow[offs[1]] : 0;
    if (hgrpaint::plotDhgrPixel(shadow.data(), x, y, idx) <= 0) return;
    if (shadow[offs[0]] != old0) emitShadowEdit(offs[0], old0);
    if (n > 1 && shadow[offs[1]] != old1) emitShadowEdit(offs[1], old1);
}

void hgrpaint::HgrPaintEditor::applyDlgrPlot(int x, int y, HgrColor c)
{
    // Map the 560-dot logical space to an 80×48 block (7 dots × 4 px each).
    if (x < 0 || x >= 2 * kHiresWidth || y < 0 || y >= kHiresHeight) return;
    const int bx = x / 7, by = y / 4;
    const int idx = c == HgrColor::Black ? 0 : (penIdx_ >= 0 ? penIdx_ : rmbErase ? secondaryIndex_ : grColor);
    const int probe = hgrpaint::dlgrBlockOffset(bx, by);
    if (probe < 0) return;
    const uint8_t old = shadow[probe];
    const int off = hgrpaint::plotDlgrBlock(shadow.data(), bx, by, idx);
    if (off < 0) return;
    emitShadowEdit(off, old);
}

void hgrpaint::HgrPaintEditor::dlgrFloodFill(int x, int y, int colorIndex)
{
    if (x < 0 || x >= 2 * kHiresWidth || y < 0 || y >= kHiresHeight) return;
    const int sbx = x / 7, sby = y / 4;
    const int seed = hgrpaint::dlgrBlockColorAt(shadow.data(), sbx, sby);
    if (seed < 0 || (seed == (colorIndex & 0x0F) && patternIdx == 0)) return;
    std::vector<uint8_t> seen(static_cast<size_t>(kDlgrCols) * kGrRows, 0);
    std::vector<std::pair<int,int>> stack;
    stack.emplace_back(sbx, sby);
    seen[static_cast<size_t>(sby) * kDlgrCols + sbx] = 1;
    while (!stack.empty()) {
        const auto [bx, by] = stack.back(); stack.pop_back();
        const int probe = hgrpaint::dlgrBlockOffset(bx, by);
        const uint8_t old = shadow[probe];
        const bool on = patternOn(bx + patternShift_, by);   // as grFloodFill
        const int off = (on || !mixNone_) ? hgrpaint::plotDlgrBlock(shadow.data(), bx, by,
                                                on ? colorIndex : secondaryIndex_) : -1;
        if (off >= 0) emitShadowEdit(off, old);
        const int nb[4][2] = {{bx-1,by},{bx+1,by},{bx,by-1},{bx,by+1}};
        for (auto& n : nb) {
            const int nx = n[0], ny = n[1];
            if (nx < 0 || nx >= kDlgrCols || ny < 0 || ny >= kGrRows) continue;
            const size_t i = static_cast<size_t>(ny) * kDlgrCols + nx;
            if (seen[i]) continue;
            if (hgrpaint::dlgrBlockColorAt(shadow.data(), nx, ny) != seed) continue;
            seen[i] = 1;
            stack.emplace_back(nx, ny);
        }
    }
}

void hgrpaint::HgrPaintEditor::applyPlotRaw(int x, int y, HgrColor c)
{
    if (grMode)  { applyGrPlot(x, y, c);   return; }
    if (dhgrMode){ applyDhgrPlot(x, y, c); return; }
    if (dlgrMode){ applyDlgrPlot(x, y, c); return; }
    // A hue occupies an even/odd pair. Clear its partner first, including
    // pairs spanning two video bytes, and record both edits in this stroke.
    if (!pasting && c != HgrColor::Black && c != HgrColor::White && x >= 0 && x < kHiresWidth) {
        x = hgrpaint::snapColumn(x | 1, c);
        applyPlotRaw(x ^ 1, y, HgrColor::Black);
    }
    const int off = hgrpaint::targetOffset(x, y, c);
    if (off < 0) return;
    const uint8_t old = shadow[off];
    const int changed = hgrpaint::plotPage(shadow.data(), x, y, c);
    if (changed < 0) return;
    emitShadowEdit(changed, old);
}

// White on an HGR page. A lit dot alone between two dark ones is a COLOUR
// (colorAt: orange, green, violet or blue by its column and palette), and
// white is two lit dots side by side, so lighting the dot again changed
// nothing: the white pen could not whiten a lone coloured dot ($2000 = $88,
// one orange dot, stayed orange). Such a dot, lit BEFORE this stroke, gets
// its pair partner (x ^ 1, the pair a hue occupies: applyPlotRaw) and turns
// white. Only then — an unlit dot still takes exactly one dot, because
// artists edit single dots, and a dot this stroke lit itself is never
// thickened when the drag passes over it again (paintLine restamps each
// segment's first point; the stroke's own record says it was dark).
void hgrpaint::HgrPaintEditor::applyWhiteDot(int x, int y)
{
    const uint8_t* page = shadow.data();
    const bool wasLit = pixelOn(page, x, y);
    applyPlotRaw(x, y, HgrColor::White);
    if (!wasLit || pixelOn(page, x - 1, y) || pixelOn(page, x + 1, y)) return;
    const int off = hgrByteOffset(x, y);
    const uint32_t addr = addrOfShadowOff(off);
    for (const ByteEdit& e : stroke)          // the byte as the stroke found it
        if (e.addr == addr) {
            if (!((e.oldVal >> hgrBit(x)) & 1)) return;
            break;
        }
    applyPlotRaw(x ^ 1, y, HgrColor::White);
}

void hgrpaint::HgrPaintEditor::applyPlot(int x, int y, HgrColor c, int whiteGroup, bool inByte,
                                         bool whitePen)
{
    const bool white = c == HgrColor::White && !sixteenMode() && !pasting;
    inByte = inByte && !sixteenMode() && hgrpaint::isPairHue(c);
    const auto plot = [&](int px, int py) {
        if (inByte) applyHueInByte(px, py, c);
        else if (white && whitePen) applyWhiteDot(px, py);
        else applyPlotRaw(px, py, c);
        if (white && whiteGroup >= 0) applyBytePalette(px, py, whiteGroup);
    };
    plot(x, y);
    // Mirror symmetry: every brush/shape plot repeats about the enabled axes
    // (all inside the same stroke, so one undo unwinds the whole set). The
    // centre column/row plots once — the mirrored coordinate is checked for
    // identity, not parity.
    const int mx = logicalW() - 1 - x;
    const int my = kHiresHeight - 1 - y;
    if (mirrorX && mx != x)                          plot(mx, y);
    if (mirrorY && my != y)                          plot(x, my);
    if (mirrorX && mirrorY && mx != x && my != y)    plot(mx, my);
}

void hgrpaint::HgrPaintEditor::paintBrush(int cx, int cy, HgrColor c)
{
    const int r = brushSize - 1;
    for (int dy = -r; dy <= r; ++dy)
        for (int dx = -r; dx <= r; ++dx)
            applyPlotPat(cx + dx, cy + dy, c);
}

void hgrpaint::HgrPaintEditor::paintLine(int x0, int y0, int x1, int y1, HgrColor c)
{
    // Bresenham; stamp the brush at each step.
    int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        paintBrush(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void hgrpaint::HgrPaintEditor::paintRect(int x0, int y0, int x1, int y1, HgrColor c, bool filled)
{
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    if (filled) {
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                applyPlotPat(x, y, c);
    } else {
        paintLine(x0, y0, x1, y0, c);
        paintLine(x0, y1, x1, y1, c);
        paintLine(x0, y0, x0, y1, c);
        paintLine(x1, y0, x1, y1, c);
    }
}

void hgrpaint::HgrPaintEditor::paintEllipse(int x0, int y0, int x1, int y1, HgrColor c, bool filled)
{
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    const int a = (x1 - x0) / 2;       // semi-axes
    const int b = (y1 - y0) / 2;
    const int cx = x0 + a;             // centre
    const int cy = y0 + b;

    // Degenerate boxes: fall back to a point / line so 1px drags still draw.
    if (a <= 0 && b <= 0) { paintBrush(cx, cy, c); return; }
    if (a <= 0) { paintLine(cx, y0, cx, y1, c); return; }
    if (b <= 0) { paintLine(x0, cy, x1, cy, c); return; }

    // Plot the four symmetric points (outline) or two horizontal spans (fill)
    // for ellipse coordinates (ex, ey) relative to the centre. The outline stamps
    // the brush so it honours the thickness slider like Line/Rectangle; the fill is
    // already solid so it plots single pixels.
    auto emit = [&](int ex, int ey) {
        if (filled) {
            for (int x = cx - ex; x <= cx + ex; ++x) {
                applyPlotPat(x, cy + ey, c);
                applyPlotPat(x, cy - ey, c);
            }
        } else {
            paintBrush(cx + ex, cy + ey, c);
            paintBrush(cx - ex, cy + ey, c);
            paintBrush(cx + ex, cy - ey, c);
            paintBrush(cx - ex, cy - ey, c);
        }
    };

    // Midpoint ellipse algorithm.
    const long a2 = static_cast<long>(a) * a;
    const long b2 = static_cast<long>(b) * b;
    long x = 0, y = b;
    long dx = 0, dy = 2 * a2 * y;
    long d1 = b2 - a2 * b + a2 / 4;
    emit(static_cast<int>(x), static_cast<int>(y));
    // Region 1.
    while (dx < dy) {
        x++;
        dx += 2 * b2;
        if (d1 < 0) {
            d1 += b2 + dx;
        } else {
            y--;
            dy -= 2 * a2;
            d1 += b2 + dx - dy;
        }
        emit(static_cast<int>(x), static_cast<int>(y));
    }
    // Region 2.
    long d2 = b2 * (x * 2 + 1) * (x * 2 + 1) / 4 + a2 * (y - 1) * (y - 1) - a2 * b2;
    while (y > 0) {
        y--;
        dy -= 2 * a2;
        if (d2 > 0) {
            d2 += a2 - dy;
        } else {
            x++;
            dx += 2 * b2;
            d2 += a2 - dy + dx;
        }
        emit(static_cast<int>(x), static_cast<int>(y));
    }
}

void hgrpaint::HgrPaintEditor::grFloodFill(int x, int y, int colorIndex)
{
    if (x < 0 || x > 279 || y < 0 || y > 191) return;
    // Lo-res flood in BLOCK space (40×48): replace the 4-connected region of equal
    // block colour at the seed with colorIndex, recording per-byte undo edits.
    const int sbx = x / 7, sby = y / 4;
    const int seed = hgrpaint::grBlockColorAt(shadow.data(), sbx, sby);
    // Same-colour fill is a no-op only when the fill is SOLID — a patterned
    // fill over its own colour is a legitimate texturing move.
    if (seed < 0 || (seed == (colorIndex & 0x0F) && patternIdx == 0)) return;
    std::vector<uint8_t> seen(static_cast<size_t>(kGrCols) * kGrRows, 0);
    std::vector<std::pair<int,int>> stack;
    stack.emplace_back(sbx, sby);
    seen[static_cast<size_t>(sby) * kGrCols + sbx] = 1;
    while (!stack.empty()) {
        const auto p = stack.back(); stack.pop_back();
        const int bx = p.first, by = p.second;
        const int probe = hgrpaint::grBlockOffset(bx, by);
        const uint8_t old = shadow[probe];
        // Pattern sampled at block coordinates so the fill tiles like a brush;
        // a clear bit takes the secondary colour, or leaves the block (none).
        const bool on = patternOn(bx + patternShift_, by);
        const int off = (on || !mixNone_) ? hgrpaint::plotGrBlock(shadow.data(), bx, by,
                                                on ? colorIndex : secondaryIndex_) : -1;
        if (off >= 0) emitShadowEdit(off, old);
        const int nb[4][2] = {{bx-1,by},{bx+1,by},{bx,by-1},{bx,by+1}};
        for (auto& n : nb) {
            const int nx = n[0], ny = n[1];
            if (nx < 0 || nx >= kGrCols || ny < 0 || ny >= kGrRows) continue;
            const size_t ni = static_cast<size_t>(ny) * kGrCols + nx;
            if (seen[ni]) continue;
            if (hgrpaint::grBlockColorAt(shadow.data(), nx, ny) != seed) continue;
            seen[ni] = 1;
            stack.emplace_back(nx, ny);
        }
    }
}

void hgrpaint::HgrPaintEditor::dhgrFloodFill(int x, int y, int colorIndex)
{
    // DHGR flood in colour-pixel space (140×192): replace the 4-connected
    // region of equal pixel colour at the seed. No NTSC-perception pass needed —
    // the aligned block model is a flat grid like GR, just finer.
    const int seed = hgrpaint::dhgrColorAt(shadow.data(), x, y);
    if (seed < 0 || (seed == (colorIndex & 0x0F) && patternIdx == 0)) return;
    std::vector<uint8_t> seen(static_cast<size_t>(kDhgrWidth) * kHiresHeight, 0);
    std::vector<std::pair<int,int>> stack;
    stack.emplace_back(x, y);
    seen[static_cast<size_t>(y) * kDhgrWidth + x] = 1;
    while (!stack.empty()) {
        const auto [px, py] = stack.back(); stack.pop_back();
        int offs[2];
        const int n = hgrpaint::dhgrPixelOffsets(px, py, offs);
        if (n > 0) {
            const uint8_t old0 = shadow[offs[0]];
            const uint8_t old1 = (n > 1) ? shadow[offs[1]] : 0;
            const bool on = patternOn(px + patternShift_, py);   // as grFloodFill
            if ((on || !mixNone_) &&
                hgrpaint::plotDhgrPixel(shadow.data(), px, py, on ? colorIndex : secondaryIndex_) > 0) {
                if (shadow[offs[0]] != old0) emitShadowEdit(offs[0], old0);
                if (n > 1 && shadow[offs[1]] != old1) emitShadowEdit(offs[1], old1);
            }
        }
        const int nb[4][2] = {{px-1,py},{px+1,py},{px,py-1},{px,py+1}};
        for (auto& nn : nb) {
            const int nx = nn[0], ny = nn[1];
            if (nx < 0 || nx >= kDhgrWidth || ny < 0 || ny >= kHiresHeight) continue;
            const size_t idx = static_cast<size_t>(ny) * kDhgrWidth + nx;
            if (seen[idx]) continue;
            if (hgrpaint::dhgrColorAt(shadow.data(), nx, ny) != seed) continue;
            seen[idx] = 1;
            stack.emplace_back(nx, ny);
        }
    }
}

void hgrpaint::HgrPaintEditor::floodFill(int x, int y, HgrColor c)
{
    if (x < 0 || x >= logicalW() || y < 0 || y > 191) return;
    if (grMode)  { grFloodFill(x, y, (c == HgrColor::Black) ? 0 : grColor); return; }
    if (dhgrMode){ dhgrFloodFill(x, y, (c == HgrColor::Black) ? 0 : grColor); return; }
    if (dlgrMode){ dlgrFloodFill(x, y, (c == HgrColor::Black) ? 0 : grColor); return; }
    // Identify HGR colour runs directly in the shadow page.
    // fillRegion mutates a page buffer directly, so snapshot the shadow, run it,
    // then diff back into per-byte edits to keep undo + the live RAM writes working.
    std::vector<uint8_t> before = shadow;
    hgrpaint::fillRegionMix(shadow.data(), x, y, currentMix(c),
                            hgrpaint::hgrRenderPageRgb,
                            // The panel's pattern, in page coordinates (two colours).
                            [this](int px, int py) { return patternOn(px, py); });
    for (int off = 0; off < static_cast<int>(shadow.size()); ++off) {
        if (shadow[off] == before[off]) continue;
        emitShadowEdit(off, before[off]);
    }
}

bool hgrpaint::HgrPaintEditor::applyOps(const std::vector<ByteEdit>& ops, bool forward, bool force)
{
    // HGR/DHGR and GR/DLGR share main RAM. Check the entire replay
    // before writing, including repeated edits to one byte in a stroke.
    auto expected = shadow;
    for (size_t i = 0; i < ops.size(); ++i) {
        const auto& e = ops[forward ? i : ops.size()-1-i];
        const int off = shadowOffOfAddr(e.addr);
        if (off < 0 || size_t(off) >= expected.size() ||
            expected[off] != (forward ? e.oldVal : e.newVal)) {
            if (force) return applyOpsOverChanges(ops, forward);
            status = forward ? "Page changed since this edit. Redo again to redo the rest of it."
                             : "Page changed since this edit. Undo again to undo the rest of it.";
            return false;
        }
        expected[off] = forward ? e.newVal : e.oldVal;
    }
    // forward = redo (write newVal, in recorded order); reverse = undo (write
    // oldVal, in reverse order so repeated touches of the same byte unwind to
    // the correct earliest value — see commitStroke ordering).
    auto write = [&](const ByteEdit& e, uint8_t val) {
        const int off = shadowOffOfAddr(e.addr);
        if (off >= 0 && off < static_cast<int>(shadow.size())) shadow[off] = val;
        hostPoke(e.addr, val);
    };
    if (host) host->beginBatch();   // one publish for the whole undo/redo replay
    if (forward) {
        for (const auto& e : ops) write(e, e.newVal);
    } else {
        for (auto it = ops.rbegin(); it != ops.rend(); ++it) write(*it, it->oldVal);
    }
    if (host) host->endBatch();
    return true;
}

// Asked twice: the step goes through where the page still holds what it left,
// and a byte something else has written since keeps that. Without it one Stamp
// to page, or a program drawing, which has no undo of its own, shut off every
// step under it for good. Nothing is written over, so nothing is lost.
bool hgrpaint::HgrPaintEditor::applyOpsOverChanges(const std::vector<ByteEdit>& ops, bool forward)
{
    // A stroke can touch a byte many times: what it found, and what it left.
    std::map<uint16_t, std::pair<uint8_t, uint8_t>> bytes;
    for (const auto& e : ops) {
        const auto it = bytes.emplace(e.addr, std::make_pair(e.oldVal, e.newVal)).first;
        it->second.second = e.newVal;
    }
    int kept = 0;
    if (host) host->beginBatch();
    for (const auto& [addr, values] : bytes) {
        const int off = shadowOffOfAddr(addr);
        const uint8_t left = forward ? values.first : values.second;
        if (off < 0 || off >= static_cast<int>(shadow.size()) || shadow[off] != left) { ++kept; continue; }
        shadow[off] = forward ? values.second : values.first;
        hostPoke(addr, shadow[off]);
    }
    if (host) host->endBatch();
    status = (forward ? "Redone; " : "Undone; ") + std::to_string(kept) +
             (kept == 1 ? " byte changed since was left as it is." : " bytes changed since were left as they are.");
    return true;
}

void hgrpaint::HgrPaintEditor::doUndo()
{
    flushOpenStroke();  // an open drag commits first (as Copy/Cut/Paste do)
    if (undo.empty()) return;
    const bool again = std::exchange(refusedReplay_, 0) == -1;
    if (!applyOps(undo.back(), false, again)) { refusedReplay_ = -1; return; }
    auto ops = std::move(undo.back());
    undo.pop_back();
    redo.push_back(std::move(ops));
    if (redo.size() > 64) redo.erase(redo.begin());
}

void hgrpaint::HgrPaintEditor::doRedo()
{
    flushOpenStroke(); if (redo.empty()) return;
    const bool again = std::exchange(refusedReplay_, 0) == 1;
    if (!applyOps(redo.back(), true, again)) { refusedReplay_ = 1; return; }
    auto ops = std::move(redo.back());
    redo.pop_back();
    undo.push_back(std::move(ops));
    if (undo.size() > 64) undo.erase(undo.begin());
}

void hgrpaint::HgrPaintEditor::clearPage()
{
    beginStroke(true);
    // Bound by pageBytes(), not shadow.size(): in GR (lo-res) mode baseAddr() is
    // $0400 and the page is only 0x400 bytes, so iterating the full 0x2000 shadow
    // would poke $0400-$23FF — clobbering GR page 2, user RAM, and HIRES page 1.
    const int limit = std::min(pageBytes(), static_cast<int>(shadow.size()));
    for (int off = 0; off < limit; ++off) {
        // Text pages: never touch the screen holes — peripheral firmware
        // scratch (DLGR checks per plane; both planes carry holes).
        if ((grMode || dlgrMode) && hgrpaint::grIsScreenHole(off & 0x3FF)) continue;
        if (shadow[off] != 0) {
            const uint8_t old = shadow[off];
            shadow[off] = 0;
            emitShadowEdit(off, old);
        }
    }
    commitStroke();
}

// ─────────────────────────────────────────────────────────────
// Selection / clipboard (HGR-06) and palette-shift (HGR-11)
// ─────────────────────────────────────────────────────────────

void hgrpaint::HgrPaintEditor::applyIdxPlot(int x, int y, int colorIndex)
{
    if (grMode || dlgrMode) {
        if (x < 0 || x >= logicalW() || y < 0 || y >= kHiresHeight) return;
        const int bx = x / 7, by = y / 4;   // 7 canvas px per block in both spaces
        const int probe = grMode ? hgrpaint::grBlockOffset(bx, by)
                                 : hgrpaint::dlgrBlockOffset(bx, by);
        if (probe < 0) return;
        const uint8_t old = shadow[probe];
        const int off = grMode
            ? hgrpaint::plotGrBlock(shadow.data(), bx, by, colorIndex)
            : hgrpaint::plotDlgrBlock(shadow.data(), bx, by, colorIndex);
        if (off >= 0) emitShadowEdit(off, old);
    } else if (dhgrMode) {
        int offs[2];
        const int n = hgrpaint::dhgrPixelOffsets(x, y, offs);
        if (n == 0) return;
        const uint8_t old0 = shadow[offs[0]];
        const uint8_t old1 = (n > 1) ? shadow[offs[1]] : 0;
        if (hgrpaint::plotDhgrPixel(shadow.data(), x, y, colorIndex) <= 0) return;
        if (shadow[offs[0]] != old0) emitShadowEdit(offs[0], old0);
        if (n > 1 && shadow[offs[1]] != old1) emitShadowEdit(offs[1], old1);
    }
}

void hgrpaint::HgrPaintEditor::copySelection(bool cut)
{
    if (!hasSel) return;
    // A block page is copied by whole blocks, and pasted on their grid.
    const int cw = grMode || dlgrMode ? 7 : 1, ch = grMode || dlgrMode ? 4 : 1;
    const int x0 = std::min(selX0, selX1) / cw * cw, x1 = std::max(selX0, selX1) / cw * cw + cw - 1;
    const int y0 = std::min(selY0, selY1) / ch * ch, y1 = std::max(selY0, selY1) / ch * ch + ch - 1;
    clip.w = x1 - x0 + 1;
    clip.h = y1 - y0 + 1;
    clip.sixteen = sixteenMode();
    clip.blockMode = grMode || dlgrMode;   // 7x4 block replicas, not pixels
    clip.spritePalette = -1;
    clip.seeThrough = false;               // its black replaces the page too
    clip.px.clear();
    clip.pal.clear();
    clip.idx.clear();
    if (clip.sixteen) {
        // 16-colour modes copy indices at the logical grid (GR reads through
        // its 7×4 canvas-px blocks, DHGR per colour pixel).
        clip.idx.assign(static_cast<size_t>(clip.w) * clip.h, 0);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const int v = grMode
                    ? hgrpaint::grBlockColorAt(shadow.data(), x / 7, y / 4)
                    : dlgrMode
                    ? hgrpaint::dlgrBlockColorAt(shadow.data(), x / 7, y / 4)
                    : hgrpaint::dhgrColorAt(shadow.data(), x, y);
                clip.idx[static_cast<size_t>(y - y0) * clip.w + (x - x0)] =
                    static_cast<int8_t>(std::max(v, 0));
            }
    } else {
        // Colours for the preview; a paste reads them as lit or unlit dots
        // with the bit 7 each came from (placeHgrClip).
        hgrpaint::readHgrClip(shadow.data(), x0, y0, clip);
    }
    if (cut) {
        beginStroke(true);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                applyPlotRaw(x, y, HgrColor::Black);   // region op: no mirror
        commitStroke();
    }
}

void hgrpaint::HgrPaintEditor::pasteSprite(PaintClip sprite, bool secondPage)
{
    flushOpenStroke();
    switchPage(sprite.sixteen ? 2 : 0, secondPage);   // edited, not shown (pickPage)
    dragging = hasSel = textPlaced = false;
    tool = Tool::Select;
    focusRequested_ = true;
    clip = std::move(sprite);
    spriteBlend_ = spriteGrid_ = 0;
    repeatSprite_ = false;
    pasteX = pasteY = 0;
    pasting = true;
    status = "Place sprite with a click or Enter. Esc cancels.";
}

namespace {
// Preview and commit use the same bit placement, including the seam
// between adjacent 7-dot bytes. Black dots leave the destination intact.
template<class Record>
void placeSprite(std::vector<uint8_t>& page, const hgrpaint::PaintClip& clip,
                 int x0, int y0, int blend, Record record)
{
    using namespace hgrpaint;
    for (int y = 0; y < clip.h && y0+y < kHiresHeight; ++y)
        for (int x = 0; x < clip.w && x0+x < kHiresWidth; ++x) {
            if (x0+x < 0 || y0+y < 0) continue;
            const bool lit = clip.px[size_t(y)*clip.w+x] != HgrColor::Black;
            const int off = hgrByteOffset(x0+x, y0+y);
            const uint8_t old = page[off];
            const uint8_t bit = uint8_t(1 << hgrBit(x0+x));
            switch (blend) {
            case 2: if (lit) page[off] |= bit; break;
            case 3: if (lit) page[off] ^= bit; break;
            case 4: if (!lit) page[off] &= ~bit; break;
            default:
                if (lit) page[off] = uint8_t((old & 0x7f) | bit | (clip.spritePalette << 7));
                else if (blend == 1) page[off] &= ~bit;
                break;
            }
            if (page[off] != old) record(off, old);
        }
}
} // namespace

void hgrpaint::HgrPaintEditor::pasteFloatingAt(int destX, int destY)
{
    if (!clipUsableHere()) return;
    if (clip.blockMode) { destX -= destX % 7; destY -= destY % 4; }
    beginStroke(true);
    placeClip(destX, destY);
    commitStroke();
}

void hgrpaint::HgrPaintEditor::placeClip(int destX, int destY)
{
    if (clip.spritePalette >= 0) {
        placeSprite(shadow, clip, destX, destY, spriteBlend_, [this](int off, uint8_t old) { emitShadowEdit(off, old); });
        return;
    }
    if (!clip.sixteen) {
        placeHgrClip(shadow.data(), clip, destX, destY, [this](int off, uint8_t old) { emitShadowEdit(off, old); });
        return;
    }
    for (int y = 0; y < clip.h; ++y)
        for (int x = 0; x < clip.w; ++x) {
            const int v = clip.idx[static_cast<size_t>(y) * clip.w + x];
            if (v != 0 || !clip.seeThrough) applyIdxPlot(destX + x, destY + y, v);
        }
}

// Shift constrains shapes: Line to 0/45/90°, Rect/Ellipse to a square or a
// circle ON SCREEN (a DHGR point is two dots wide, a DLGR one half a dot), kept
// whole at the page's edge. Used for the live preview, the committed geometry
// AND the size the status bar gives, so they always agree.
std::pair<int, int> hgrpaint::HgrPaintEditor::constrainedEnd(int lx, int ly) const
{
    if (!ImGui::GetIO().KeyShift) return {lx, ly};
    const float pw = pxScreenW();                      // a point's width, in lines
    const int ddx = lx - dragStartX, ddy = ly - dragStartY;
    const float adx = std::abs(ddx) * pw, ady = static_cast<float>(std::abs(ddy));
    // Points left on the way to the edge, the first one counted.
    const float roomX = (ddx < 0 ? dragStartX + 1 : logicalW() - dragStartX) * pw;
    const float roomY = static_cast<float>(ddy < 0 ? dragStartY + 1 : kHiresHeight - dragStartY);
    const auto at = [&](float spanX, float spanY) -> std::pair<int, int> {
        const int sx = std::max(0, static_cast<int>(std::lround(spanX))), sy = std::max(0, static_cast<int>(std::lround(spanY)));
        return {std::clamp(dragStartX + (ddx < 0 ? -sx : sx), 0, logicalW() - 1),
                std::clamp(dragStartY + (ddy < 0 ? -sy : sy), 0, kHiresHeight - 1)};
    };
    if (tool == Tool::Line) {
        if (adx > 2 * ady) return {lx, dragStartY};    // horizontal
        if (ady > 2 * adx) return {dragStartX, ly};    // vertical
        const float m = std::min({(adx + ady) / 2, roomX - pw, roomY - 1});   // 45°
        return at(m / pw, m);
    }
    if (tool == Tool::Rectangle || tool == Tool::Ellipse) {
        const float side = std::min({std::max(adx + pw, ady + 1), roomX, roomY});
        return at(side / pw - 1, side - 1);
    }
    return {lx, ly};
}

// Run the same rasterizer as the click, suppressing the history and RAM sink.
// Decode full scanlines so that both edges retain their real neighbours.
void hgrpaint::HgrPaintEditor::previewHgr(int x, int y, HgrColor ink)
{
    auto after = shadow;
    simulating_ = true;
    if (pasting) placeClip(x, y);
    else if (!dragging) paintBrush(x, y, ink);
    else if (tool == Tool::Line) paintLine(dragStartX, dragStartY, x, y, ink);
    else if (tool == Tool::Rectangle) paintRect(dragStartX, dragStartY, x, y, ink, rectFilled);
    else paintEllipse(dragStartX, dragStartY, x, y, ink, rectFilled);
    simulating_ = false;
    after.swap(shadow);
    int changed = 0, phases = 0;
    for (size_t i = 0; i < shadow.size(); ++i) {
        changed += shadow[i] != after[i];
        phases += (shadow[i] ^ after[i]) >> 7;
    }
    if (!ImGui::BeginTooltip()) return;
    ImGui::Text("NTSC   Bytes %d   Phase changes %d", changed, phases);
    const int row = hgrByteOffset(0, y);
    const int start = std::clamp(x / 7 - 2, 0, 35);
    const float cell = ImGui::GetFontSize() * .55f;
    for (const auto* page : {&shadow, &after}) {
        uint32_t rgb[280];
        hgrDecodeScanlineRgb(page->data() + row, rgb);
        ImGui::TextUnformatted(page == &shadow ? "Before" : "After");
        auto pos = ImGui::GetCursorScreenPos();
        for (int i = 0; i < 35; ++i)
            ImGui::GetWindowDrawList()->AddRectFilled({pos.x+i*cell, pos.y},
                {pos.x+(i+1)*cell, pos.y+2*cell}, rgb[start*7+i]);
        ImGui::Dummy({35*cell, 2*cell});
    }
    for (int i = row + start; i < row + start + 5; ++i)
        if (shadow[i] != after[i])
            ImGui::Text("$%04X   %02X -> %02X   %s", unsigned(addrOfShadowOff(i)),
                        shadow[i], after[i], ((shadow[i]^after[i]) & 128) ? "phase" : "");
    ImGui::EndTooltip();
}

void hgrpaint::HgrPaintEditor::paintPaletteByte(int lx, int ly)
{
    // Per-byte palette bit is a 280-HGR concept — excluded on every
    // 16-colour page, and on DLGR it is a memory-safety matter too: the
    // code below indexes the shadow through the HGR interleave (to 0x1FF7)
    // and the DLGR shadow is the 0x800 aux+main pair (GR and DHGR keep a
    // buffer large enough to absorb it). The gate used to be spelled out as
    // `grMode || dhgrMode`, which the later DLGR page slipped through:
    // out-of-bounds read AND write, after which emitShadowEdit poked the
    // live machine across text page 2, user RAM and HGR page 1. Gate on
    // `sixteenMode()` — the one member that enumerates the 16-colour pages.
    if (sixteenMode()) return;
    if (lx < 0 || lx > 279 || ly < 0 || ly > 191) return;
    const int byteCol = lx / 7;
    const int off = hgrpaint::hgrByteOffset(0, ly) + byteCol;
    const uint8_t old = shadow[off];
    const int ch = hgrpaint::setBytePalette(shadow.data(), byteCol, ly, paletteMsbMode);
    if (ch < 0) return;
    emitShadowEdit(ch, old);
}

// ─────────────────────────────────────────────────────────────
// UI
// ─────────────────────────────────────────────────────────────

void hgrpaint::HgrPaintEditor::renderMinimap()
{
    // Navigator thumbnail, drawn in the LEFT tool panel (below "Clear page").
    // Reads the canvas scroll metrics captured by renderCanvas last frame and
    // recentres the view via pendingScroll (applied at the next canvas draw).
    if (canvasScale <= 0.0f) return;
    // Only useful when the image overflows the viewport (something to navigate).
    const bool overflow = (canvasScrollMaxX > 1.0f) || (canvasScrollMaxY > 1.0f);
    if (!overflow) return;

    // As wide as the side panel (which follows the UI zoom).
    const float mmW = std::max(ImGui::GetContentRegionAvail().x, 32.0f);
    const float mmH = mmW * static_cast<float>(kHiresHeight) / static_cast<float>(kHiresWidth);
    ImGui::TextDisabled("Navigator");
    const ImVec2 mmMin = ImGui::GetCursorScreenPos();
    // InvisibleButton (not Dummy): it captures the mouse so a click/drag pans the
    // view instead of moving the editor window (same fix as the canvas).
    ImGui::InvisibleButton("##hgrminimap", ImVec2(mmW, mmH));
    const bool active = ImGui::IsItemActive();
    const ImVec2 mmMax(mmMin.x + mmW, mmMin.y + mmH);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(mmMin, mmMax, IM_COL32(0, 0, 0, 255));
    // A hostless editor (headless/test embedding) has no texture to show; the
    // black rect above is then the whole thumbnail rather than a null deref.
    if (host) dl->AddImage(host->textureToImTexture(texture), mmMin, mmMax);
    dl->AddRect(mmMin, mmMax, IM_COL32(160, 160, 160, 255));

    // Visible viewport box (logical coords) → thumbnail.
    const float lx0 = canvasScrollX / canvasScale;
    const float ly0 = canvasScrollY / canvasScaleY;
    const float lw  = canvasViewW  / canvasScale;
    const float lh  = canvasViewH  / canvasScaleY;
    auto mmx = [&](float lx){ return mmMin.x + (lx / kHiresWidth)  * mmW; };
    auto mmy = [&](float ly){ return mmMin.y + (ly / kHiresHeight) * mmH; };
    dl->AddRect(ImVec2(mmx(lx0), mmy(ly0)), ImVec2(mmx(lx0 + lw), mmy(ly0 + lh)),
                IM_COL32(255, 255, 0, 230), 0, 0, 1.5f);

    // Click/drag inside the thumbnail recentres the view. Driven by the button's
    // active (held) state, and the mouse fraction is clamped so dragging past the
    // thumbnail edge still pans to the image border.
    if (active) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const float fx = std::clamp((m.x - mmMin.x) / mmW, 0.0f, 1.0f);
        const float fy = std::clamp((m.y - mmMin.y) / mmH, 0.0f, 1.0f);
        pendingScrollX = std::clamp(fx * kHiresWidth  * canvasScale  - canvasViewW * 0.5f, 0.0f, canvasScrollMaxX);
        pendingScrollY = std::clamp(fy * kHiresHeight * canvasScaleY - canvasViewH * 0.5f, 0.0f, canvasScrollMaxY);
    }
}

void hgrpaint::HgrPaintEditor::switchPage(int mode, bool toPage2)
{
    const bool toGr = (mode == 1), toDhgr = (mode == 2), toDlgr = (mode == 3);
    if (grMode == toGr && dhgrMode == toDhgr && dlgrMode == toDlgr &&
        page2 == toPage2) return;
    flushOpenStroke();
    dragging = false;
    const int oldMode = dlgrMode ? 3 : dhgrMode ? 2 : grMode ? 1 : 0;
    parked_[2 * oldMode + page2] = {std::move(undo), std::move(redo)};
    auto& history = parked_[2 * mode + toPage2];
    undo = std::move(history.undo);
    redo = std::move(history.redo);
    refusedReplay_ = 0;
    pasting = false; hasSel = false;
    importDirty = true;   // an open preview was converted for the old page
    const int oldW = logicalW();
    grMode = toGr; dhgrMode = toDhgr; dlgrMode = toDlgr; page2 = toPage2;
    // The text caret stays where it was on the screen: HGR x = 200 is DHGR
    // x = 100 (a page 140 wide showed nothing at 200), clamped to the page.
    // A fitted glyph can have a negative pen origin. A page flip with
    // identical geometry must keep that origin or the glyph disappears.
    if (oldW != logicalW()) {
        textX     = texttool::rescaleColumn(textX, oldW, logicalW());
        textHomeX = texttool::rescaleColumn(textHomeX, oldW, logicalW());
        textY     = std::clamp(textY, 0, kHiresHeight - 1);
    }
    // Double-mode shadows carry BOTH planes (aux first); the single modes keep
    // the legacy 8 KB scratch. refreshShadow refills from live RAM.
    shadow.assign(dhgrMode ? kDhgrPairSize : dlgrMode ? kDlgrPairSize
                                                      : kHiresSize, 0);
    // The 16-colour plots treat HgrColor::Black as "erase"; make sure a fresh
    // 16-colour session paints the chosen grColor rather than erasing if
    // Black happened to be picked.
    if (sixteenMode() && color == HgrColor::Black) color = HgrColor::White;
}

void hgrpaint::HgrPaintEditor::refreshShadow(const std::vector<uint8_t>& memory,
                                            const std::vector<uint8_t>* aux)
{
    // Refresh the shadow from live RAM so external program writes show, and so
    // read-modify-write paints start from the current bytes. The DHGR shadow is
    // the [aux 8 KB][main 8 KB] pair; a missing aux snapshot reads as zeros.
    if (dhgrMode || dlgrMode) {
        const size_t pb = static_cast<size_t>(planeBytes());
        if (aux && aux->size() >= static_cast<size_t>(baseAddr()) + pb)
            std::copy(aux->begin() + baseAddr(),
                      aux->begin() + baseAddr() + pb,
                      shadow.begin());
        else
            std::fill(shadow.begin(), shadow.begin() + pb, uint8_t{0});
        if (memory.size() >= static_cast<size_t>(baseAddr()) + pb)
            std::copy(memory.begin() + baseAddr(),
                      memory.begin() + baseAddr() + pb,
                      shadow.begin() + pb);
    } else if (memory.size() >= static_cast<size_t>(baseAddr()) + kHiresSize) {
        std::copy(memory.begin() + baseAddr(),
                  memory.begin() + baseAddr() + kHiresSize,
                  shadow.begin());
    }

}

void hgrpaint::HgrPaintEditor::renderCanvas()
{
    // Render the shadow page through the host NTSC pipeline (the same renderer the
    // emulator screen uses) so the canvas is pixel-identical. The shadow was just
    // refreshed from live RAM and reflects any pokes we made this frame. Upload it
    // through the host (crisp nearest-neighbour, like the GEN2 window).
    renderShadow(canvasRgba.data(), !ntscColor);
    if (host)
        texture = host->uploadTexture(texture, canvasRgba.data(),
                                      texW(), kHiresHeight, /*linear=*/false);

    float scale = static_cast<float>(kZoomLadder[zoomIdx]);

    ImGui::BeginChild("hgrcanvas", ImVec2(0, 0), false,
                      ImGuiWindowFlags_HorizontalScrollbar);

    // Apply a scroll requested by the minimap last frame (HGR-10).
    if (pendingScrollX >= 0) { ImGui::SetScrollX(pendingScrollX); pendingScrollX = -1; }
    if (pendingScrollY >= 0) { ImGui::SetScrollY(pendingScrollY); pendingScrollY = -1; }

    // Two-finger pinch (host-supplied): Fit, or ladder rungs about the fingers.
    int pinchSteps = 0;
    ImVec2 pinchAt(0.0f, 0.0f);
    bool pinchFit = false;
    if (pinchLadder(host, pinchAcc, pinchSteps, pinchAt, pinchFit) && pinchFit) wantFit = true;
    if (wantFit) { wantFit = false; fitToWindow = true; }

    // ── Fit: the page fills the window, and follows it ──────────────────────
    // The scale is whatever makes the page touch the window on one axis, not
    // the largest ladder rung below it: a rung left up to half the window
    // empty (840 px of page in a 1100 px window), which read as "Fit did
    // nothing". Measured on the child's own size, not on what the scrollbars
    // of the previous zoom leave, so it cannot oscillate with them.
    if (fitToWindow) {
        const ImVec2 win = ImGui::GetWindowSize();
        scale = std::max(1.0f, std::min((win.x - 1.0f) / kHiresWidth,
                                        (win.y - 1.0f) / kHiresHeight));
        // The rung a later step starts from: the largest one not above.
        for (int i = 0; i < kZoomLadderCount; ++i)
            if (static_cast<float>(kZoomLadder[i]) <= scale) zoomIdx = i;
    }
    fitScale = fitToWindow ? scale : 0.0f;
    ImVec2 imgSize(kHiresWidth * scale, kHiresHeight * scale);

    // ── Mouse-wheel zoom (HGR-09): step the ladder, recentre on the cursor ──
    // A pinch (above) takes the same path, anchored on the fingers.
    {
        ImGuiIO& io = ImGui::GetIO();
        int step = pinchSteps;
        ImVec2 anchor = pinchAt;
        if (step == 0 && ImGui::IsWindowHovered() && io.MouseWheel != 0.0f) {
            step = io.MouseWheel > 0 ? 1 : -1;
            anchor = io.MousePos;
        }
        if (step != 0) {
            const float oldZoom = scale;
            // Out of Fit, a step up lands on the next rung above the fitted
            // scale; a step down on the rung at or below it (zoomIdx).
            int ni = std::clamp(zoomIdx + step, 0, kZoomLadderCount - 1);
            if (fitToWindow && step < 0 &&
                static_cast<float>(kZoomLadder[zoomIdx]) < scale)
                ni = zoomIdx;
            if (ni != zoomIdx || fitToWindow) {
                fitToWindow = false;
                // The page origin on screen, in the OLD scale and scroll.
                const ImVec2 cur = ImGui::GetCursorScreenPos();
                zoomIdx = ni;
                const int newZoom = kZoomLadder[zoomIdx];
                scale = static_cast<float>(newZoom);
                imgSize = ImVec2(kHiresWidth * scale, kHiresHeight * scale);
                // Keep that logical pixel under the anchor after rescaling
                // (zoomAnchorScroll: the old scroll counts too).
                ImGui::SetScrollX(hgrpaint::zoomAnchorScroll(ImGui::GetScrollX(), anchor.x - cur.x,
                                                             oldZoom, static_cast<float>(newZoom)));
                ImGui::SetScrollY(hgrpaint::zoomAnchorScroll(ImGui::GetScrollY(), anchor.y - cur.y,
                                                             oldZoom, static_cast<float>(newZoom)));
            }
        }
    }

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    // The canvas is an InvisibleButton, NOT an Image: it captures the mouse so a
    // drag PAINTS instead of moving the editor window. ImGui moves a window when
    // you drag its background — an Image never consumes the drag, a button does.
    // It grabs left/right/middle so erase (RMB) and pan (MMB) also keep the window
    // put; the window now only moves from its title bar (HGR draw bug fix).
    ImGui::InvisibleButton("##hgrcanvasimg", imgSize,
                           ImGuiButtonFlags_MouseButtonLeft |
                           ImGuiButtonFlags_MouseButtonRight |
                           ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (host)
        dl->AddImage(host->textureToImTexture(texture), origin,
                     ImVec2(origin.x + imgSize.x, origin.y + imgSize.y));

    // ── Middle-button drag pans the canvas at any zoom. Start when pressed over
    // the canvas, continue via per-frame delta until release — robust while the
    // InvisibleButton owns the mouse. ───────────────────────────────────────────
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) panning = true;
    if (panning && ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
        const ImVec2 d = ImGui::GetIO().MouseDelta;
        ImGui::SetScrollX(ImGui::GetScrollX() - d.x);
        ImGui::SetScrollY(ImGui::GetScrollY() - d.y);
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Middle)) panning = false;

    // Each logical pixel is pxScreenW()× wider on screen than an HGR one (DHGR
    // paints 140 fat colour pixels across the same 280·zoom canvas footprint).
    const float xs = scale * pxScreenW();

    // Optional pixel grid (only at high zoom so it stays readable). HGR/GR mark
    // byte columns (7 px); DHGR marks the 140 colour pixels directly.
    if (showGrid && scale >= (dhgrMode ? 4.0f : 3.0f)) {
        const ImU32 gcol = IM_COL32(80, 80, 80, 90);
        const int step = dhgrMode ? 1 : 7;   // byte cols / colour px / DLGR blocks
        for (int x = 0; x <= logicalW(); x += step) {
            const float fx = origin.x + x * xs;
            dl->AddLine(ImVec2(fx, origin.y), ImVec2(fx, origin.y + imgSize.y), gcol);
        }
        const int rowStep = (grMode || dlgrMode) ? 4 : 8;   // block rows vs byte rows
        for (int y = 0; y <= kHiresHeight; y += rowStep) {
            const float fy = origin.y + y * scale;
            dl->AddLine(ImVec2(origin.x, fy), ImVec2(origin.x + imgSize.x, fy), gcol);
        }
    }

    // ── Palette-seam overlay (HGR-07): mark adjacent lit bytes that disagree
    // on the shared high bit — where NTSC artifact-colour bleed happens. Scan
    // only the visible/scrolled region for perf.
    // 280-HGR concept, and the scan reads the shadow at HGR interleave
    // offsets — out of bounds on DLGR's 0x800 shadow, once per frame for
    // as long as the overlay is on. Gated on sixteenMode() for the same
    // reason as paintPaletteByte (DLGR slipped through the old spelling).
    if (showConflicts && !sixteenMode()) {
        const float sx = ImGui::GetScrollX(), sy = ImGui::GetScrollY();
        const ImVec2 vis = ImGui::GetContentRegionAvail();
        const int y0 = std::clamp(static_cast<int>(sy / scale), 0, kHiresHeight - 1);
        const int y1 = std::clamp(static_cast<int>((sy + vis.y) / scale) + 1, 0, kHiresHeight - 1);
        const int bc0 = std::clamp(static_cast<int>((sx / xs) / 7) - 1, 0, 38);
        const int bc1 = std::clamp(static_cast<int>(((sx + vis.x) / xs) / 7) + 1, 0, 38);
        const ImU32 seamCol = IM_COL32(255, 0, 0, 110);
        for (int y = y0; y <= y1; ++y)
            for (int bc = bc0; bc <= bc1; ++bc)
                if (hgrpaint::byteHasPaletteSeam(shadow.data(), bc, y)) {
                    const float fx = origin.x + (bc + 1) * 7 * xs;  // seam at byte boundary
                    const float fy = origin.y + y * scale;
                    dl->AddRect(ImVec2(fx - xs, fy), ImVec2(fx + xs, fy + scale), seamCol);
                }
    }

    // ── DHGR fringing overlay: outline colour pixels whose RENDERED dots (the
    // canvas came through the real NTSC pipeline) deviate from their aligned
    // block colour — exactly where the sliding window bleeds across a colour
    // transition. Only meaningful on the colour canvas. The block colour is
    // the one the host painted with (a PAL //e's encoder), else kGrPalette.
    if (showConflicts && dhgrMode && ntscColor) {
        const uint32_t* blockColours = host ? host->canvasBlockColours() : nullptr;
        const float sx = ImGui::GetScrollX(), sy = ImGui::GetScrollY();
        const ImVec2 vis = ImGui::GetContentRegionAvail();
        const int y0 = std::clamp(static_cast<int>(sy / scale), 0, kHiresHeight - 1);
        const int y1 = std::clamp(static_cast<int>((sy + vis.y) / scale) + 1, 0, kHiresHeight - 1);
        const int x0 = std::clamp(static_cast<int>(sx / xs) - 1, 0, kDhgrWidth - 1);
        const int x1 = std::clamp(static_cast<int>((sx + vis.x) / xs) + 1, 0, kDhgrWidth - 1);
        const ImU32 seamCol = IM_COL32(255, 0, 0, 110);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const int c = hgrpaint::dhgrColorAt(shadow.data(), x, y);
                if (c < 0) continue;
                const uint32_t want = (blockColours ? blockColours[c] : kGrPalette[c]) & 0x00FFFFFF;
                bool fringed = false;
                for (int d = 0; d < 4 && !fringed; ++d)
                    fringed = (canvasRgba[static_cast<size_t>(y) * 560 + 4 * x + d]
                               & 0x00FFFFFF) != want;
                if (fringed) {
                    const float fx = origin.x + x * xs;
                    const float fy = origin.y + y * scale;
                    dl->AddRect(ImVec2(fx, fy), ImVec2(fx + xs, fy + scale), seamCol);
                }
            }
    }

    // Map mouse → logical pixel (DHGR: 140 fat colour pixels per line).
    const auto& io = ImGui::GetIO();
    ImVec2 mouse = io.MousePos;
    const auto lo = dl->GetClipRectMin(), hi = dl->GetClipRectMax();
    const bool havePoint = ImGui::IsMousePosValid(&mouse) && lo.x < hi.x && lo.y < hi.y;
    const bool drawing = dragging || rmbErase;
    const auto button = rmbErase ? ImGuiMouseButton_Right : ImGuiMouseButton_Left;
    // Let a stationary press near the edge stay a click. Once a drag has
    // started, the viewport keeps moving while the pointer holds at the edge.
    // A floating paste or sprite rides the pointer with no button held, so
    // it scrolls the same way while the pointer is over the canvas: held at
    // the edge of a zoomed view, the clip goes on into the hidden part.
    const bool pasteRides = pasting && hovered;
    const bool pasteScrolledLastFrame = std::exchange(pasteEdgeScrolled_, false);
    if (havePoint && !panning &&
        ((drawing && ImGui::IsMouseDragging(button)) || pasteRides)) {
        const auto scrollTarget = [&](float pos, float minPos, float maxPos, float scroll,
                                      float limit, float& carry) {
            const float edge = std::min(24.0f, (maxPos - minPos) * 0.25f);
            const float delta = pos - std::clamp(pos, minPos + edge, maxPos - edge);
            if (delta == 0.0f) { carry = 0.0f; return scroll; }
            const float step = std::clamp(delta, -40.0f, 40.0f) * 16.0f * io.DeltaTime;
            const float target = std::clamp(scroll + step + carry, 0.0f, limit);
            // ImGui rounds scroll positions to whole pixels. Retain the
            // fraction so slow motion still advances at high frame rates.
            const float snapped = std::min(std::round(target), limit);
            carry = target - snapped;
            return snapped;
        };
        const float sx = ImGui::GetScrollX(), sy = ImGui::GetScrollY();
        const float nextX = scrollTarget(mouse.x, lo.x, hi.x, sx, ImGui::GetScrollMaxX(), dragScrollCarryX);
        const float nextY = scrollTarget(mouse.y, lo.y, hi.y, sy, ImGui::GetScrollMaxY(), dragScrollCarryY);
        if (nextX != sx) ImGui::SetScrollX(nextX);
        if (nextY != sy) ImGui::SetScrollY(nextY);
        pasteEdgeScrolled_ = pasteRides && (nextX != sx || nextY != sy);
    } else {
        dragScrollCarryX = dragScrollCarryY = 0.0f;
    }
    // Apply the same visible edge to both the preview and the release.
    if (drawing && havePoint) {
        mouse.x = std::clamp(mouse.x, lo.x, std::max(lo.x, hi.x - 0.5f));
        mouse.y = std::clamp(mouse.y, lo.y, std::max(lo.y, hi.y - 0.5f));
    }
    const int lx = havePoint ? static_cast<int>(std::clamp((mouse.x - origin.x) / xs,
        0.0f, static_cast<float>(logicalW() - 1))) : lastX;
    const int ly = havePoint ? static_cast<int>(std::clamp((mouse.y - origin.y) / scale,
        0.0f, static_cast<float>(kHiresHeight - 1))) : lastY;
    if (hovered) { lastHoverX = lx; lastHoverY = ly; }

    const bool altDown = ImGui::GetIO().KeyAlt;
    const bool eyedrop = (tool == Tool::Eyedropper) || altDown;
    const HgrColor activeColor = (tool == Tool::Eraser) ? HgrColor::Black : color;

    if (compareHgr_ && hovered && !sixteenMode() && !pasting && !eyedrop) {
        if (!dragging && (tool == Tool::Pencil || tool == Tool::Eraser))
            previewHgr(lx, ly, activeColor);
        if (dragging && (tool == Tool::Line || tool == Tool::Rectangle || tool == Tool::Ellipse)) {
            const auto end = constrainedEnd(lx, ly);
            previewHgr(std::clamp(end.first, 0, 279), std::clamp(end.second, 0, 191), activeColor);
        }
    }

    // ── Brush-footprint + colour-snapped cursor preview (HGR-08) ────────────
    if (hovered && !dragging && !eyedrop && !grMode &&
        (tool == Tool::Pencil || tool == Tool::Eraser)) {
        // DHGR has no column parity: the ghost sits on the fat pixel as-is.
        const int snapped = sixteenMode() || activeColor == HgrColor::White || activeColor == HgrColor::Black
            ? lx : hgrpaint::snapColumn(lx | 1, activeColor);
        const ImU32 ghost = (swatchColor(activeColor) & 0x00FFFFFF) | 0x80000000;
        const int r = brushSize - 1;
        const float bx = origin.x + (snapped - r) * xs;
        const float by = origin.y + (ly - r) * scale;
        dl->AddRect(ImVec2(bx, by),
                    ImVec2(bx + (2 * r + 1) * xs, by + (2 * r + 1) * scale), ghost);
        // Marker showing parity nudge: actual click column vs snapped column.
        if (snapped != lx) {
            const float ax = origin.x + lx * xs;
            dl->AddLine(ImVec2(ax, by), ImVec2(ax, by + (2 * r + 1) * scale),
                        IM_COL32(255, 255, 0, 200));
        }
    }

    // ── Text tool: the caret, and the typed text as it would be stamped ─────
    if (tool == Tool::Text && textPlaced) drawTextPreview(dl, origin, xs, scale);

    // ── Selection marching-ants (HGR-06) ────────────────────────────────────
    if (hasSel && !pasting) {
        const int sx0 = std::min(selX0, selX1), sx1 = std::max(selX0, selX1);
        const int sy0 = std::min(selY0, selY1), sy1 = std::max(selY0, selY1);
        const ImVec2 a(origin.x + sx0 * xs, origin.y + sy0 * scale);
        const ImVec2 b(origin.x + (sx1 + 1) * xs, origin.y + (sy1 + 1) * scale);
        const bool phase = (static_cast<int>(ImGui::GetTime() * 4.0) & 1) != 0;
        dl->AddRect(a, b, phase ? IM_COL32(255,255,255,255) : IM_COL32(0,0,0,255));
        dl->AddRect(ImVec2(a.x-1,a.y-1), ImVec2(b.x+1,b.y+1),
                    phase ? IM_COL32(0,0,0,255) : IM_COL32(255,255,255,255));
    }

    if (pasting) {
        // ── Floating paste (HGR-06): clip follows the cursor; click commits ──
        const ImVec2 movement = ImGui::GetIO().MouseDelta;
        // …and when the view scrolled under a still pointer (the edge
        // scroll above): the clip stays under the pointer, not on the page.
        if (hovered && (movement.x || movement.y || pasteScrolledLastFrame ||
                        ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
            pasteX = lx;
            pasteY = ly;
        }
        if (clip.spritePalette >= 0) {
            constexpr int steps[] = {1, 2, 7, 14};
            pasteX -= pasteX % steps[spriteGrid_];
        }
        if (clip.blockMode) { pasteX -= pasteX % 7; pasteY -= pasteY % 4; }
        // One rect per horizontal RUN of one colour, not per pixel: a draw
        // list is addressed with 16-bit indices and the browser build's
        // renderer (WebGL2) has no vertex offset, so 65536 vertices — 16384
        // quads — is all one window gets, and a full-page clip is 53 760
        // pixels. Runs alone do not bound it (a dithered picture changes
        // colour every pixel or two), so past kPasteQuadBudget the preview
        // is ONE textured quad instead; a host with no textures (headless)
        // gets the runs that fit, under the outline that is always drawn.
        // 0 = the page shows through (a sprite's holes).
        std::vector<uint8_t> preview;
        if (!sixteenMode() && clipUsableHere()) {
            if (compareHgr_ && hovered) previewHgr(pasteX, pasteY, activeColor);
            preview = shadow;
            simulating_ = true;
            placeClip(pasteX, pasteY);
            simulating_ = false;
            preview.swap(shadow);
        }
        auto clipColor = [this, &preview](int cx, int cy) -> ImU32 {
            ImU32 col;
            if (clip.sixteen) {
                const int v = clip.idx[static_cast<size_t>(cy) * clip.w + cx];
                if (v == 0 && clip.seeThrough) return 0;
                col = grSwatch(v & 0x0F);
            } else {
                const HgrColor c = clip.px[static_cast<size_t>(cy) * clip.w + cx];
                const bool holes = clip.spritePalette >= 0 && spriteBlend_ != 1 && spriteBlend_ != 4;
                if (c == HgrColor::Black && (preview.empty() || holes)) return 0;
                if (!preview.empty() && (pasteX+cx >= kHiresWidth || pasteY+cy >= kHiresHeight)) return 0;
                col = swatchColor(preview.empty() ? c : colorAt(preview.data(), pasteX+cx, pasteY+cy));
            }
            return (col & 0x00FFFFFF) | 0xC0000000;
        };
        constexpr int kPasteQuadBudget = 12000;   // 48 000 of the 65 536 vertices
        int runs = 0;
        for (int cy = 0; cy < clip.h; ++cy) {
            ImU32 prev = 0;
            for (int cx = 0; cx < clip.w; ++cx) {
                const ImU32 col = clipColor(cx, cy);
                if (col != 0 && col != prev) ++runs;
                prev = col;
            }
        }
        bool drawn = false;
        if (runs > kPasteQuadBudget && host && clip.w > 0 && clip.h > 0) {
            pasteRgba.assign(static_cast<size_t>(clip.w) * clip.h, 0);
            for (int cy = 0; cy < clip.h; ++cy)
                for (int cx = 0; cx < clip.w; ++cx)
                    pasteRgba[static_cast<size_t>(cy) * clip.w + cx] = clipColor(cx, cy);
            pasteTex = host->uploadTexture(pasteTex, pasteRgba.data(),
                                           clip.w, clip.h, /*linear=*/false);
            if (pasteTex) {
                dl->AddImage(host->textureToImTexture(pasteTex),
                             ImVec2(origin.x + pasteX * xs, origin.y + pasteY * scale),
                             ImVec2(origin.x + (pasteX + clip.w) * xs,
                                    origin.y + (pasteY + clip.h) * scale));
                drawn = true;
            }
        }
        if (!drawn) {
            int budget = kPasteQuadBudget;
            for (int cy = 0; cy < clip.h && budget > 0; ++cy)
                for (int cx = 0; cx < clip.w && budget > 0; ) {
                    const ImU32 col = clipColor(cx, cy);
                    int end = cx + 1;
                    while (end < clip.w && clipColor(end, cy) == col) ++end;
                    if (col != 0) {
                        const float py = origin.y + (pasteY + cy) * scale;
                        dl->AddRectFilled(ImVec2(origin.x + (pasteX + cx) * xs, py),
                                          ImVec2(origin.x + (pasteX + end) * xs, py + scale),
                                          col);
                        --budget;
                    }
                    cx = end;
                }
        }
        dl->AddRect(ImVec2(origin.x + pasteX * xs, origin.y + pasteY * scale),
                    ImVec2(origin.x + (pasteX + clip.w) * xs, origin.y + (pasteY + clip.h) * scale),
                    IM_COL32(255, 255, 0, 230));
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            pasteFloatingAt(pasteX, pasteY);
            pasting = clip.spritePalette >= 0 && repeatSprite_;
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) pasting = false;   // cancel
    } else {
        // Right-button = secondary freehand colour for any drawing tool —
        // no need to switch to the Eraser. Runs only when no left-button op is open.
        if (!dragging && tool != Tool::Select && !eyedrop) {
            const HgrColor ink = sixteenMode() ? HgrColor::White : secondary_;
            if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                rmbErase = true; beginStroke();
                lastX = lx; lastY = ly;
                paintBrush(lx, ly, ink);
            } else if (rmbErase && (ImGui::IsMouseDown(ImGuiMouseButton_Right) ||
                                   ImGui::IsMouseReleased(ImGuiMouseButton_Right))) {
                if (lx != lastX || ly != lastY) {
                    paintLine(lastX, lastY, lx, ly, ink);   // interpolate
                    lastX = lx; lastY = ly;
                }
            }
        }
        // Terminate the RMB erase OUTSIDE the start guard, so holding Alt (eyedrop)
        // or switching tool/Select mid-drag still commits the stroke to undo and
        // clears the flag — otherwise rmbErase stranded true, losing undo and
        // blocking left-button drawing (the `!rmbErase` guard below).
        if (rmbErase && (ImGui::IsMouseReleased(ImGuiMouseButton_Right) ||
                         !ImGui::IsMouseDown(ImGuiMouseButton_Right))) {
            commitStroke(); rmbErase = false;
        }

        if (!rmbErase && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (eyedrop) {
                if (grMode) {
                    const int gi = hgrpaint::grBlockColorAt(shadow.data(), lx / 7, ly / 4);
                    if (gi >= 0) grColor = gi;
                } else if (dlgrMode) {
                    const int gi = hgrpaint::dlgrBlockColorAt(shadow.data(), lx / 7, ly / 4);
                    if (gi >= 0) grColor = gi;
                } else if (dhgrMode) {
                    const int gi = hgrpaint::dhgrColorAt(shadow.data(), lx, ly);
                    if (gi >= 0) grColor = gi;
                } else {
                    color = hgrpaint::colorAt(shadow.data(), lx, ly);
                }
                if (tool == Tool::Eyedropper) { tool = prevTool; }  // one-shot revert
            } else if (tool == Tool::Select) {
                dragging = true; hasSel = true;
                dragStartX = lx; dragStartY = ly;
                lastX = lx; lastY = ly;
                selX0 = selX1 = lx; selY0 = selY1 = ly;
            } else if (tool == Tool::Text && textToolUsable()) {
                // Place / move the caret; glyphs are stamped from the tool panel.
                // Grab keyboard focus into the text box next frame so typing lands
                // there instead of leaking to the emulated Apple-1 keyboard (the
                // host key path only yields when an ImGui text field WantTextInput).
                textPlaced = true; textX = lx; textY = ly; textHomeX = lx;
                focusTextBox();
            } else if (tool == Tool::Text) {
                // Text is glyph-based — too coarse for GR / DLGR; the panel
                // says "Text needs an HGR or DHGR page".
            } else {
                dragging = true;
                dragStartX = lx; dragStartY = ly;
                lastX = lx; lastY = ly;
                // Batch the bulk tools (shapes paint at release, fill floods many
                // bytes at once); leave freehand pencil/eraser/palette unbatched so
                // they keep updating the live host screen as you drag.
                const bool bulk = (tool == Tool::Line || tool == Tool::Rectangle ||
                                   tool == Tool::Ellipse || tool == Tool::Fill);
                beginStroke(bulk);
                if (tool != Tool::Eraser && tool != Tool::PaletteShift) rememberMix();
                if (tool == Tool::Pencil || tool == Tool::Eraser) paintBrush(lx, ly, activeColor);
                else if (tool == Tool::PaletteShift) paintPaletteByte(lx, ly);
                else if (tool == Tool::Fill) { floodFill(lx, ly, activeColor); commitStroke(); dragging = false; }
            }
        }

        const bool released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
        const bool held = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (dragging && (held || released)) {
            if (tool == Tool::Pencil || tool == Tool::Eraser) {
                if (lx != lastX || ly != lastY) {
                    paintLine(lastX, lastY, lx, ly, activeColor);   // interpolate fast drags
                }
            } else if (tool == Tool::PaletteShift) {
                if (lx / 7 != lastX / 7 || ly != lastY) {
                    paintPaletteByte(lx, ly);
                }
            } else if (tool == Tool::Select) {
                selX1 = lx; selY1 = ly;
            } else if (held && tool == Tool::Line) {
                const auto [ex, ey] = constrainedEnd(lx, ly);
                const ImVec2 a(origin.x + (dragStartX + 0.5f) * xs, origin.y + (dragStartY + 0.5f) * scale);
                const ImVec2 b(origin.x + (ex + 0.5f) * xs, origin.y + (ey + 0.5f) * scale);
                dl->AddLine(a, b, swatchColor(activeColor), 1.5f);
            } else if (held && tool == Tool::Rectangle) {
                const auto [ex, ey] = constrainedEnd(lx, ly);
                const ImVec2 a(origin.x + std::min(dragStartX, ex) * xs,
                               origin.y + std::min(dragStartY, ey) * scale);
                const ImVec2 b(origin.x + (std::max(dragStartX, ex) + 1) * xs,
                               origin.y + (std::max(dragStartY, ey) + 1) * scale);
                if (rectFilled) dl->AddRectFilled(a, b, (swatchColor(activeColor) & 0x00FFFFFF) | 0x80000000);
                else            dl->AddRect(a, b, swatchColor(activeColor), 0, 0, 1.5f);
            } else if (held && tool == Tool::Ellipse) {
                const auto [ex, ey] = constrainedEnd(lx, ly);
                const ImVec2 center(origin.x + (dragStartX + ex + 1) * 0.5f * xs,
                                    origin.y + (dragStartY + ey + 1) * 0.5f * scale);
                const ImVec2 radius(std::abs(ex - dragStartX) * 0.5f * xs + 0.5f,
                                    std::abs(ey - dragStartY) * 0.5f * scale + 0.5f);
                if (rectFilled) dl->AddEllipseFilled(center, radius, (swatchColor(activeColor) & 0x00FFFFFF) | 0x80000000);
                else            dl->AddEllipse(center, radius, swatchColor(activeColor), 0.0f, 0, 1.5f);
            }
            lastX = lx; lastY = ly;
        }

        // A drag whose release never arrives — the application lost focus
        // mid-drag, and ImGui then clears the button without a release event —
        // is closed here WITHOUT painting the shape. Left open, the stroke and
        // its host batch nested every later edit: nothing reached guest
        // memory or the undo stack again until a restart (bug hunt
        // 2026-11-18 round 2). Same shape as the right-button erase above.
        if (dragging && !released && !held) {
            commitStroke();
            dragging = false;
        }
        if (dragging && released) {
            const auto [ex, ey] = constrainedEnd(lx, ly);
            if (tool == Tool::Line) paintLine(dragStartX, dragStartY, ex, ey, activeColor);
            else if (tool == Tool::Rectangle) paintRect(dragStartX, dragStartY, ex, ey, activeColor, rectFilled);
            else if (tool == Tool::Ellipse) paintEllipse(dragStartX, dragStartY, ex, ey, activeColor, rectFilled);
            else if (tool == Tool::Select) { selX1 = lx; selY1 = ly; }
            // Commit the open stroke (no-op for Select, whose edits aren't a stroke,
            // and for Fill, which already committed on click).
            commitStroke();
            dragging = false;
        }
    }

    // Capture canvas scroll/view metrics so the navigator thumbnail in the left
    // tool panel (drawn earlier this frame, from last frame's values) can map the
    // visible viewport and recentre on click.
    canvasScrollX    = ImGui::GetScrollX();
    canvasScrollY    = ImGui::GetScrollY();
    canvasScrollMaxX = ImGui::GetScrollMaxX();
    canvasScrollMaxY = ImGui::GetScrollMaxY();
    canvasViewW      = ImGui::GetWindowSize().x;
    canvasViewH      = ImGui::GetWindowSize().y;
    canvasScale      = scale;        // screen px per 280-equivalent column
    canvasScaleY     = scale;

    ImGui::EndChild();
}

void hgrpaint::HgrPaintEditor::openFileBrowser(bool forSave, int saveKind, bool importMode)
{
    browserForSave = forSave;
    browserImport = importMode;
    browserSaveKind = saveKind;
    // Fonts have a folder of their own (issue #28 review: picking a font
    // moved the pictures' folder): the current font's, else the user's
    // font folder, else where the pictures are.
    if (!forSave && saveKind == kFontFile && fontDir.empty()) {
        std::error_code ec;
        if (!textFontPath.empty())
            fontDir = pom2::utf8(pom2::fsPath(textFontPath).parent_path());
        for (const FontFolder& f : hostFontFolders())
            if (fontDir.empty() && f.user && std::filesystem::is_directory(pom2::fsPath(f.path), ec))
                fontDir = f.path;
    }
    std::string& dirShown = browserFolder();
    if (dirShown.empty()) {
        // Prefer the host's context folder (POM1 → sdcard/HGR/), else the CWD.
        if (host) dirShown = host->browseDir();
        if (dirShown.empty()) {
            std::error_code ec;
            dirShown = pom2::utf8(std::filesystem::current_path(ec));
            if (ec || dirShown.empty()) dirShown = ".";
        }
    }
    // Seed a default filename for Save from the current path's basename.
    std::string defName;
    if (forSave) {
        std::string base = pom2::utf8(pom2::fsPath(filePath).filename());
        if (saveKind == 1) {                          // PNG export
            base = base.empty() ? "image.png"
                 : pom2::utf8(pom2::fsPath(withoutTag(base)).replace_extension(".png"));
        } else {                                      // raw HGR page → SD-card tag
            if (pom2::fsPath(base).extension() == ".png") base = pom2::utf8(pom2::fsPath(base).stem());
            base = sdCardDefaultName(withoutTag(base), baseAddr(), saveTagType());
        }
        std::snprintf(browserSaveName, sizeof(browserSaveName), "%s", base.c_str());
        defName = base;
    }

    // Prefer the host's OS-native file picker; fall back to the in-process ImGui
    // browser below when the host has none (WASM, Linux without zenity/kdialog,
    // or a headless/test host). Matches the MainWindow dialogs' native+fallback.
    if (host) {
        std::string title, desc, ext;
        if (!forSave && saveKind == kFontFile) {
            title = "Load font";
            desc  = "Fonts (TTF, BDF, or a picture of characters)";
            // .otf listed: one with TrueType outlines loads, and one with
            // PostScript outlines gets the reader's own message instead of
            // being hidden (issue #28 review).
            ext   = "ttf,ttc,otf,bdf,png,bmp,gif,tga";
        }
        else if (importMode)   { title = "Import picture";  desc = "Images (PNG, JPG, BMP)"; ext = "png,jpg,jpeg,bmp,gif,tga"; }
        else if (saveKind == 1){ title = "Export PNG";      desc = "PNG image";             ext = "png"; }
        else                   { title = forSave ? "Save HGR image" : "Load HGR image";
                                 // No extension filter: SD CARD OS images are named
                                 // NAME#062000 (no extension), so *.hgr would hide
                                 // them. Empty ext = all files, and on save it also
                                 // disables saveFile's single-extension auto-append
                                 // so the #06 tag isn't mangled into "...#062000.hgr".
                                 desc = forSave ? "HGR raw (saved as NAME#06xxxx)"
                                                : "HGR raw / SD-card image (NAME#06xxxx)";
                                 ext  = ""; }
        std::string picked;
        if (host->pickFilePath(forSave, title, desc, ext, dirShown, defName, picked)) {
            // Track where the user went so the next pick + the ImGui fallback
            // start there too.
            std::error_code ec;
            std::filesystem::path pp(pom2::fsPath(picked));
            std::string dir = pom2::utf8(pp.parent_path());
            if (!dir.empty()) dirShown = dir;
            // The OS dialog asked "replace?" about the name the user TYPED. A
            // raw page save retargets an untagged name to NAME#06xxxx, so the
            // file about to be replaced is one nobody confirmed: typing `PIC`
            // silently destroyed an existing `PIC#062000`. Ask about the real
            // target, with the same question the ImGui browser asks.
            if (forSave) {
                const std::string target = resolvedSaveTarget(picked);
                if (target != picked && std::filesystem::exists(pom2::fsPath(target), ec)) {
                    browserOverwritePath = target;
                    nativeOverwriteOpen = true;
                    return;
                }
                picked = target;
            }
            performFileAction(forSave, saveKind, importMode, picked);
            return;
        }
        // A native picker that returned false means the user CANCELLED (or it
        // errored) — stay put. Only fall back to the ImGui browser when the host
        // has no native picker at all (WASM, Linux without zenity/kdialog).
        if (host->nativeFilePickerAvailable()) return;
    }
    browserOpen = true;
}

bool hgrpaint::HgrPaintEditor::performFileAction(bool forSave, int saveKind,
                                                 bool importMode,
                                                 const std::string& fullPath)
{
    namespace fs = std::filesystem;
    const std::string name = pom2::utf8(pom2::fsPath(fullPath).filename());

    if (!forSave && saveKind == kFontFile) {
        (void)chooseFontFile(fullPath);   // sets the status, and the panel's error
        return true;
    }
    if (!forSave && importMode) {
        // Don't touch filePath: openImportPreview takes the path directly, and a
        // .jpg there would poison the next Save's default raw-HGR filename.
        openImportPreview(fullPath);
        return true;
    }
    if (!forSave) {                                       // Load raw page
        std::string err;
        std::vector<uint8_t> bytes;
        std::ifstream in(pom2::fsPath(fullPath), std::ios::binary);
        if (!in) {
            err = "cannot open " + fullPath;
        } else {
            // Stage and validate before touching VRAM. The old order cleared
            // an unsaved drawing first, so an empty/truncated replacement
            // destroyed it even though the UI reported "Load failed".
            bytes.resize(static_cast<size_t>(pageBytes()) + 1);
            in.read(reinterpret_cast<char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size()));
            bytes.resize(static_cast<size_t>(in.gcount()));
            if (bytes.empty()) err = "empty file";
            else if (dhgrMode && bytes.size() < static_cast<size_t>(pageBytes()))
                err = "not a 16 KB DHGR (A2FC) dump: " + fullPath;
            // A page of the wrong length is another kind of file: a short one
            // zero-filled the rest of the picture, a long one (an A2FC in HGR
            // mode, a PNG) was cut to its first bytes, and the undo history
            // went either way. 8184 is the classic HGR save that stops short
            // of the last screen hole.
            else if (bytes.size() != static_cast<size_t>(pageBytes()) &&
                     !(!dhgrMode && !grMode && !dlgrMode && bytes.size() == 8184))
                err = "not a " + std::to_string(pageBytes()) +
                      "-byte page for this mode: " + fullPath;
            else if (!host) err = "no emulator";
        }

        const bool ok = err.empty();
        if (ok) {
            bytes.resize(std::min(bytes.size(), static_cast<size_t>(pageBytes())));
            // The load is ONE undoable stroke, like "Apply to page" of an
            // import: a mistaken Load used to be final, because it bypassed
            // the history and then had to clear it (the older ByteEdits'
            // `old` values described the replaced picture). Recorded against
            // the shadow, the earlier steps stay valid underneath it — the
            // history is a chain again. Every byte is still POKED, changed or
            // not: the shadow is one frame old, and a running program may
            // have written the page since.
            flushOpenStroke();
            beginStroke(true);
            const int limit = std::min(pageBytes(), static_cast<int>(shadow.size()));
            for (int off = 0; off < limit; ++off) {
                if ((grMode || dlgrMode) && hgrpaint::grIsScreenHole(off & 0x3FF))
                    continue;
                const uint8_t value = static_cast<size_t>(off) < bytes.size()
                    ? bytes[static_cast<size_t>(off)] : 0;
                const uint8_t old = shadow[off];
                shadow[off] = value;
                if (old != value) emitShadowEdit(off, old);
                else              hostPoke(addrOfShadowOff(off), value);
            }
            commitStroke();
            std::snprintf(filePath, sizeof(filePath), "%s", fullPath.c_str());
        }
        if (ok) {
            char addr[8];
            std::snprintf(addr, sizeof(addr), "%04X", baseAddr());  // mode-aware
            status = "Loaded " + name + " into $" + addr;
            return true;
        }
        status = "Load failed: " + (err.empty() ? std::string("(bad file)") : err);
        return false;                                     // surface the failure
    }

    // Save (raw page dump or PNG export).
    std::snprintf(filePath, sizeof(filePath), "%s", fullPath.c_str());
    std::string err;
    bool ok = false;
    if (saveKind == 1) {                                  // PNG export
        ok = host && host->savePng(fullPath, canvasRgba.data(),
                                   texW(), kHiresHeight, err);
        status = ok ? ("Exported PNG: " + fullPath)
                    : ("PNG export failed: " + (err.empty() ? std::string("(error)") : err));
    } else {                                              // raw page dump
        const std::string& outPath = fullPath; // already resolved before overwrite confirmation
        std::snprintf(filePath, sizeof(filePath), "%s", outPath.c_str());

        // 280-HIRES only: bake the POM1HGR tag into the unused screen-hole bytes
        // ($1FF8-$1FFF) — past the last displayed byte, so invisible. The lo-res
        // page is just 1 KB and has no such screen hole; DHGR dumps stay pristine
        // A2FC (both planes' screen holes belong to the picture format). Same
        // sixteenMode() gate as the two other interleave sites: DLGR is a
        // lo-res pair too, and its 0x800 shadow ends well before $1FF8, so
        // the old `!grMode && !dhgrMode` spelling overran it by 8 bytes AND
        // stamped "POM1HGR" into live RAM at $3F8/$7F8 on every DLGR save.
        //
        // The tag has to be in RAM before the host reads the page back, so it
        // is poked first — but it is a real edit of the user's page, and it
        // used to be made behind the undo history's back AND kept even when
        // the save then failed (a full disk left "POM1HGR" welded into the
        // drawing with no way to take it out). Remember the bytes it
        // displaces: a failed save puts them back, a successful one records
        // the tag as an ordinary one-step edit the user can undo.
        std::vector<ByteEdit> tagEdits;
        if (!sixteenMode()) {
            for (int i = 0; i < static_cast<int>(sizeof(kHgrPageTag)); ++i) {
                const int off = kHgrPageTagOffset + i;
                const uint8_t old = shadow[off];
                shadow[off] = static_cast<uint8_t>(kHgrPageTag[i]);
                const uint32_t addr = addrOfShadowOff(off);
                if (old != shadow[off]) tagEdits.push_back({addr, old, shadow[off]});
                hostPoke(addr, shadow[off]);
            }
        }
        ok = host && (dhgrMode ? host->saveDhgrImage(outPath, baseAddr(), err)
                    : dlgrMode ? host->saveDlgrImage(outPath, baseAddr(), err)
                    : host->saveImage(outPath, baseAddr(), pageBytes(), err));
        if (!tagEdits.empty()) {
            if (ok) {
                refusedReplay_ = 0;     // a new step: a refusal before it is over
                undo.push_back(tagEdits);
                if (undo.size() > 64) undo.erase(undo.begin());
                redo.clear();
            } else {
                for (const auto& e : tagEdits) {          // roll the tag back
                    shadow[shadowOffOfAddr(e.addr)] = e.oldVal;
                    hostPoke(e.addr, e.oldVal);
                }
            }
        }
        const std::string outName = pom2::utf8(pom2::fsPath(outPath).filename());
        status = ok ? (dhgrMode ? ("Saved 16 KB DHGR (A2FC, aux+main): " + outName)
                     : dlgrMode ? ("Saved 2 KB DLGR pair (aux+main): " + outName)
                     : grMode   ? ("Saved 1 KB lo-res GR page: " + outName)
                                : ("Saved 8 KB HGR (+POM1HGR tag): " + outName))
                    : ("Save failed: " + (err.empty() ? std::string("(error)") : err));
    }
    return ok;
}

// The path a Save will really write: the raw-page kind appends the SD-CARD-OS
// "#06AAAA" tag to an untagged basename for new files, so
// an existence check on the typed name alone would miss the real target.
std::string hgrpaint::HgrPaintEditor::resolvedSaveTarget(const std::string& full) const
{
    namespace fs = std::filesystem;
    if (browserSaveKind != 0 || full.empty()) return full;
    fs::path outP(pom2::fsPath(full));
    std::error_code ec;
    if (fs::exists(outP, ec) || ec) return full;
    if (pom2::utf8(outP.filename()).find('#') != std::string::npos) return full;
    return pom2::utf8(outP.parent_path() /
            pom2::fsPath(sdCardDefaultName(pom2::utf8(outP.filename()), baseAddr(), saveTagType())));
}

void hgrpaint::HgrPaintEditor::handleShortcuts()
{
    // Keyboard shortcuts (HGR-02). Only act when the editor window (and its
    // children) is focused and no text widget wants input.
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return;
    // THE RULE (both editors, DEV.md): a focused editor window owns its own
    // keys — the ones it handles never also reach the guest, where Ctrl+C
    // breaks a BASIC program and Ctrl+V pastes the host clipboard (bug hunt
    // r5). The global chords (F11/F12, Ctrl+Alt+F/G, quick slots) still
    // pass (keychord::routeHostKey). To type to the Apple II, click its screen.
    layout::holdKeyboard();
    // A font popup (System fonts..., Characters...) owns the keys it is open with.
    if (fontPopupShown_) return;
    ImGuiIO& io = ImGui::GetIO();
    // The Text tool with a caret (or its box focused): the keys type, they
    // pick no tool (TextToolPolicy.h). A host that maps a modifier to
    // something else lets go of it while they do (layout::keysAreText).
    if (tool == Tool::Text && textToolUsable() && (textPlaced || textBoxActive_)) {
        if (textPlaced) layout::keysAreText();
        if (handleTextKeys()) return;
    }
    if (io.WantTextInput) return;

    auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
    // Only remember the genuine previous tool — a redundant same-tool keypress must
    // not set prevTool=Eyedropper, which would strand the one-shot eyedropper revert.
    auto pick = [&](Tool t) { if (t != tool) prevTool = tool; tool = t; };

    // Ctrl chords, not Ctrl+Alt (Windows' AltGr, a typing key). A Ctrl+Alt
    // or Super chord is nobody's here: it must not fall to the tool letters.
    if (io.KeyAlt || io.KeySuper || io.KeyCtrl) {
        if (!io.KeyCtrl || io.KeyAlt) return;
        // Ctrl+Z = undo, Ctrl+Y or Ctrl+Shift+Z = redo, Ctrl+C/X/V = clipboard.
        if (ImGui::IsKeyPressed(ImGuiKey_Z, refusedReplay_ == 0)) { if (io.KeyShift) doRedo(); else doUndo(); }
        if (ImGui::IsKeyPressed(ImGuiKey_Y, refusedReplay_ == 0)) doRedo();
        // Same flush as Ctrl+V below: a copy/cut fired mid-drag would nest a
        // second stroke inside the open one (Cut opens its own batch). A
        // Select rubber-band is NOT such a stroke — see flushOpenStroke().
        if (pressed(ImGuiKey_C)) {
            flushOpenStroke();
            copySelection(false);
        }
        if (pressed(ImGuiKey_X)) {
            flushOpenStroke();
            copySelection(true);
        }
        if (pressed(ImGuiKey_V) && clipUsableHere()) {
            flushOpenStroke();
            dragging = false;      // a Select drag ends here: the paste has the mouse
            pasting = true;
            pasteX = hasSel ? std::min(selX0, selX1) : 0;
            pasteY = hasSel ? std::min(selY0, selY1) : 0;
        }
        return;   // don't let Ctrl combos fall through to plain-key tools
    }
    // A drag belongs to the tool it began with: one picked during a Select
    // painted the rest of it with no stroke open, so with no undo.
    if (dragging || rmbErase) return;

    // Esc cancels a floating paste / clears the selection.
    if (pressed(ImGuiKey_Escape)) { pasting = false; hasSel = false; }
    // Arrow keys nudge a floating paste by 1px, or one block.
    if (pasting) {
        constexpr int steps[] = {1, 2, 7, 14};
        const int dx = clip.spritePalette >= 0 ? steps[spriteGrid_] : clip.blockMode ? 7 : 1;
        const int dy = clip.blockMode ? 4 : 1;
        if (pressed(ImGuiKey_LeftArrow))  pasteX = std::max(pasteX - dx, 0);
        if (pressed(ImGuiKey_RightArrow)) pasteX = std::min(pasteX + dx, logicalW() - dx);
        if (pressed(ImGuiKey_UpArrow))    pasteY = std::max(pasteY - dy, 0);
        if (pressed(ImGuiKey_DownArrow))  pasteY = std::min(pasteY + dy, kHiresHeight - dy);
        if (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter)) {
            pasteFloatingAt(pasteX, pasteY);
            pasting = clip.spritePalette >= 0 && repeatSprite_;
        }
    }

    if (pressed(ImGuiKey_P)) pick(Tool::Pencil);
    if (pressed(ImGuiKey_E)) pick(Tool::Eraser);
    if (pressed(ImGuiKey_L)) pick(Tool::Line);
    if (pressed(ImGuiKey_R)) pick(Tool::Rectangle);
    if (pressed(ImGuiKey_F)) pick(Tool::Fill);
    // (Ellipse on O, Eyedropper on I, Select on S, Palette-shift on M.)
    if (pressed(ImGuiKey_O)) pick(Tool::Ellipse);
    if (pressed(ImGuiKey_I)) pick(Tool::Eyedropper);
    if (pressed(ImGuiKey_S)) pick(Tool::Select);
    if (pressed(ImGuiKey_M)) pick(Tool::PaletteShift);
    if (pressed(ImGuiKey_T)) pick(Tool::Text);

    // Palette 1-6.
    const HgrColor palette[] = { HgrColor::Black, HgrColor::White, HgrColor::Violet,
                                 HgrColor::Green, HgrColor::Blue, HgrColor::Orange };
    const ImGuiKey numKeys[] = { ImGuiKey_1, ImGuiKey_2, ImGuiKey_3,
                                 ImGuiKey_4, ImGuiKey_5, ImGuiKey_6 };
    // In the 16-colour modes the colour bar drives grColor; skip the HGR
    // palette keys so '1' (Black) can't turn the pencil into an eraser (the
    // 16-colour plots read `color` only to detect the eraser).
    if (!sixteenMode())
        for (int i = 0; i < 6; ++i)
            if (pressed(numKeys[i])) color = palette[i];

    // X toggles Filled, but only for the tools that expose it — otherwise it
    // silently flips hidden state with no on-screen feedback.
    if (pressed(ImGuiKey_X) && (tool == Tool::Rectangle || tool == Tool::Ellipse))
        rectFilled = !rectFilled;
    if (pressed(ImGuiKey_G)) showGrid = !showGrid;

    // Zoom +/- (main row and keypad).
    if (pressed(ImGuiKey_Equal) || pressed(ImGuiKey_KeypadAdd))
        zoomStep(+1);
    if (pressed(ImGuiKey_Minus) || pressed(ImGuiKey_KeypadSubtract))
        zoomStep(-1);

    // Brush size [ ].
    if (pressed(ImGuiKey_LeftBracket))  brushSize = std::max(brushSize - 1, 1);
    if (pressed(ImGuiKey_RightBracket)) brushSize = std::min(brushSize + 1, 7);
}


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

// microSD "SD CARD OS" name tag: that firmware stores no header, so the type and
// load address live in the NAME, "NAME#TTAAAA" (TT = type, 06 = binary; AAAA =
// hex load address): "NAME#062000" loads at $2000 with `@L NAME` / `LOAD NAME`.
// See src/MicroSD.cpp::parseTag. `loadAddr` is the page base ($2000/$4000, or
// the lo-res $0400/$0800, type still 06).
std::string sdCardTag(uint16_t loadAddr, uint8_t type = 0x06)
{
    char t[8];
    std::snprintf(t, sizeof(t), "#%02X%04X", type, loadAddr);
    return std::string(t);
}

// Strip a trailing tag (HostFileTag.h's rule): a Save's default name takes the
// CURRENT page's tag, not that of a file loaded in another mode (an 8 KB HGR
// page saved as NAME#060400 would BLOAD over the text page).
std::string withoutTag(std::string base)
{
    base.resize(base.size() - pom2::hostFileTagLength(base));
    return base;
}

bool endsWithExtension(const std::string& name, const char* ext)
{
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string suffix = name.substr(dot);
    std::transform(suffix.begin(), suffix.end(), suffix.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return suffix == ext;
}

// A literal hash in a drawing's name is common. Only a complete host
// tag carries the file type and load address.
std::string sdCardDefaultName(std::string base, uint16_t loadAddr, uint8_t type = 0x06)
{
    if (endsWithExtension(base, ".hgr")) base.resize(base.size() - 4);
    if (base.empty()) base = "IMAGE";
    if (pom2::hostFileTagLength(base)) return base;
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
    s.magnifier = magnifier_;
    s.magnifierSplit = magnifierSplit_;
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
    // saving that would drop the HGR pen's shade.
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
    magnifier_ = s.magnifier;
    magnifierSplit_ = clampMagnifierSplit(s.magnifierSplit);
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
    // A shade textures Rows only, and the parser does not know which pattern is
    // Rows: left in, an edited "…,1,0,0,0,3" (50 % with a shade) draws as 50 %
    // in the Recent row but gives Rows shade 3 when clicked (applyPen).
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
    // Zeroing the handles makes the destructor's later call a no-op: by then the
    // GL context is dead. See HgrPaintEditor.h (releaseGL).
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

// beginStroke/commitStroke NEST (Ctrl+C/X during a shape drag, an undo replay
// mid-stroke): only the outermost bracket starts and pushes an undo step, and
// `strokeBatchMask_` records whether each level opened a host batch. A plain
// bool would lose the outer step and its endBatch(), leaving PaintCardBatcher
// at depth 1: later pokes queue in a batch nobody commits, and the canvas
// diverges from the Apple screen for the rest of the session.
void hgrpaint::HgrPaintEditor::beginStroke(bool batch)
{
    // A level the mask cannot record (>= 31) must not open a batch: commitStroke
    // reads the same mask and would skip its endBatch(). An outer batch is open
    // by then anyway.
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
// (colorAt: by column and palette; $2000 = $88 is one orange dot) and white is
// two lit dots side by side, so lighting it again changes nothing. Such a dot,
// lit BEFORE this stroke, gets its pair partner (x ^ 1, as applyPlotRaw). An
// unlit dot takes exactly one dot: artists edit single dots. A dot this stroke
// lit is never thickened when the drag passes again (paintLine restamps each
// segment's first point; the stroke's record says it was dark).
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
    // Mirrors, in the same stroke (one undo unwinds the set). The centre
    // column/row plots once: checked by identity, not parity.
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

    // (ex, ey) is relative to the centre. The outline stamps the brush (the
    // thickness slider applies, as for Line/Rectangle); the fill plots pixels.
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
    // 4-connected flood in BLOCK space (40×48).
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
    // 4-connected flood in colour-pixel space (140×192). No NTSC-perception pass:
    // the aligned block model is a flat grid like GR, only finer.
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
    // fillRegionMix mutates a page buffer directly: diff it against a snapshot
    // to get the per-byte edits that undo and the live RAM writes need.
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
    // forward = redo, in recorded order; else undo, in reverse order so repeated
    // touches of one byte unwind to its earliest value.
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
// and a byte something else has written since is kept. Otherwise one Stamp to
// page, or a program drawing (no undo of its own), blocks every older step.
bool hgrpaint::HgrPaintEditor::applyOpsOverChanges(const std::vector<ByteEdit>& ops, bool forward)
{
    // A stroke can touch a byte many times: what it found, and what it left.
    // Keep the auxiliary plane bit above the 16-bit guest address.
    std::map<uint32_t, std::pair<uint8_t, uint8_t>> bytes;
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
    // Bound by pageBytes(), not shadow.size(): a GR page is 0x400 bytes at $0400,
    // and the full 0x2000 shadow would poke $0400-$23FF, clobbering GR page 2,
    // user RAM and HIRES page 1.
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

void hgrpaint::HgrPaintEditor::startPaste()
{
    if (!clipUsableHere()) return;
    flushOpenStroke();
    dragging = false;  // A Select drag ends here. The paste now has the mouse.
    pasting = true;
    pasteX = hasSel ? std::min(selX0, selX1) : 0;
    pasteY = hasSel ? std::min(selY0, selY1) : 0;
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
    pasting = repeatSprite_ && isSpriteClip();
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
    // The per-byte palette bit is a 280-HGR concept, and on DLGR the gate is
    // memory safety: the code below indexes the shadow through the HGR
    // interleave (to 0x1FF7) while the DLGR shadow is the 0x800 aux+main pair.
    // Without it: an out-of-bounds read and write, then pokes across text page 2,
    // user RAM and HGR page 1. Gate on sixteenMode(), never a list of modes.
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
        // A fitted pen is relative to the glyph bearings, not the canvas.
        // Park it in low resolution and fit again on a text-capable page.
        bool fitted = textPlaced && !fittedText_.empty() && fittedText_ == textBuf;
        if (fitted && textToolUsable()) {
            const auto mark = singleTextMark();
            fitted = fontFace && mark >= 0 && fitTextToPage(static_cast<uint32_t>(mark));
        }
        if (!fitted) {
            fittedText_.clear();
            textX     = texttool::rescaleColumn(textX, oldW, logicalW());
            textHomeX = texttool::rescaleColumn(textHomeX, oldW, logicalW());
            textY     = std::clamp(textY, 0, kHiresHeight - 1);
        }
    }
    // Double-mode shadows carry BOTH planes (aux first); the single modes keep
    // the legacy 8 KB scratch. refreshShadow refills from live RAM.
    shadow.assign(dhgrMode ? kDhgrPairSize : dlgrMode ? kDlgrPairSize
                                                      : kHiresSize, 0);
    // The 16-colour plots read HgrColor::Black as "erase": a Black HGR pen must
    // not turn the chosen grColor into an eraser.
    if (sixteenMode() && color == HgrColor::Black) color = HgrColor::White;
}

void hgrpaint::HgrPaintEditor::refreshShadow(const std::vector<uint8_t>& memory,
                                            const std::vector<uint8_t>* aux)
{
    // From live RAM: a program's writes show, and read-modify-write paints start
    // from the current bytes. A double mode's shadow is [aux plane][main plane];
    // a missing aux snapshot reads as zeros.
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

void hgrpaint::HgrPaintEditor::renderCanvas(float paneW, float paneH)
{
    // Through the emulator screen's own renderer, so the canvas is pixel-identical;
    // uploaded nearest-neighbour.
    renderShadow(canvasRgba.data(), !ntscColor);
    if (host)
        texture = host->uploadTexture(texture, canvasRgba.data(),
                                      texW(), kHiresHeight, /*linear=*/false);

    float scale = static_cast<float>(kZoomLadder[zoomIdx]);

    ImGui::BeginChild("hgrcanvas", ImVec2(paneW, paneH), false,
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
    // The scale that makes the page touch the window on one axis, not the ladder
    // rung below it (a rung can leave up to half the window empty: 840 px of page
    // in a 1100 px window). Measured on the child's own size, not on what the
    // previous zoom's scrollbars leave, so it cannot oscillate with them.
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
    // An InvisibleButton, NOT an Image: ImGui moves a window dragged by its
    // background, and only a button consumes the drag. It grabs left, right and
    // middle, so painting, the secondary colour and the pan all keep it put.
    ImGui::InvisibleButton("##hgrcanvasimg", imgSize,
                           ImGuiButtonFlags_MouseButtonLeft |
                           ImGuiButtonFlags_MouseButtonRight |
                           ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (host)
        dl->AddImage(host->textureToImTexture(texture), origin,
                     ImVec2(origin.x + imgSize.x, origin.y + imgSize.y));

    // ── Middle-button drag pans, by per-frame delta until release: robust while
    // the InvisibleButton owns the mouse. ───────────────────────────────────────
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
    // on the shared high bit — where NTSC artifact-colour bleed happens. Scans
    // only the visible region, for speed. Gated on sixteenMode() as
    // paintPaletteByte: HGR interleave offsets overrun DLGR's 0x800 shadow.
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
    // Edge scroll: a stationary press near the edge stays a click; once a drag has
    // started, the view keeps moving while the pointer holds at the edge. A
    // floating paste or sprite rides the pointer with no button held, and scrolls
    // the same way into the hidden part while the pointer is over the canvas.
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
        // One rect per horizontal RUN of one colour, not per pixel: a draw list has
        // 16-bit indices and the browser build (WebGL2) no vertex offset, so a
        // window gets 65536 vertices (16384 quads) and a full-page clip is 53 760
        // pixels. Dithered pictures defeat runs too: past kPasteQuadBudget the
        // preview is ONE textured quad; a host with no textures (headless) gets
        // the runs that fit, under the outline. 0 = the page shows through.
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
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) pasting = false;   // cancel
    } else {
        // Right button = freehand in the secondary colour, for any drawing tool,
        // only when no left-button op is open.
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
        // Ended OUTSIDE the start guard: holding Alt (eyedrop) or switching to
        // Select mid-drag must still commit the stroke. A stranded rmbErase loses
        // the undo and blocks left-button drawing (the `!rmbErase` guard below).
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
                // The text box takes the keyboard next frame, or typing leaks to the
                // emulated keyboard (the host's key path only yields to an ImGui
                // text field's WantTextInput).
                fittedText_.clear();
                textPlaced = true; textX = lx; textY = ly; textHomeX = lx;
                focusTextBox();
            } else if (tool == Tool::Text) {
                // Text is glyph-based — too coarse for GR / DLGR; the panel
                // says "Text needs an HGR or DHGR page".
            } else {
                dragging = true;
                dragStartX = lx; dragStartY = ly;
                lastX = lx; lastY = ly;
                // Batch the bulk tools only: freehand pencil/eraser/palette must keep
                // updating the live host screen as you drag.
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

        // A drag whose release never arrives (the application lost focus: ImGui
        // clears the button without a release event) is closed here WITHOUT
        // painting the shape. Left open, its stroke and host batch nest every later
        // edit, and nothing reaches guest memory or the undo stack any more.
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

    // For the navigator thumbnail, drawn earlier in the frame from last frame's
    // values.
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
    // Fonts have a folder of their own, so picking one does not move the
    // pictures' (issue #28): the current font's, else the user's font folder,
    // else where the pictures are.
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
    // A cancelled picker or failed write must leave the previous suggestion intact.
    std::string defName;
    if (forSave) {
        std::string base = withoutTag(lastImageName);
        if (saveKind == 1) {                          // PNG export
            base = base.empty() ? "image.png"
                 : pom2::utf8(pom2::fsPath(base).replace_extension(".png"));
        } else {                                      // raw HGR page → SD-card tag
            if (endsWithExtension(base, ".png")) base.resize(base.size() - 4);
            base = sdCardDefaultName(base, baseAddr(), saveTagType());
        }
        std::snprintf(browserSaveName, sizeof(browserSaveName), "%s", base.c_str());
        defName = base;
    }

    // The host's native file picker, else the in-process ImGui browser (WASM,
    // Linux without zenity/kdialog, a headless/test host).
    if (host) {
        std::string title, desc, ext;
        if (!forSave && saveKind == kFontFile) {
            title = "Load font";
            desc  = "Fonts (TTF, BDF, or a picture of characters)";
            // .otf listed: one with TrueType outlines loads, one with PostScript
            // outlines gets the reader's message instead of being hidden (issue #28).
            ext   = "ttf,ttc,otf,bdf,png,bmp,gif,tga";
        }
        else if (importMode)   { title = "Import picture";  desc = "Images (PNG, JPG, BMP)"; ext = "png,jpg,jpeg,bmp,gif,tga"; }
        else if (saveKind == 1){ title = "Export PNG";      desc = "PNG image";             ext = "png"; }
        else                   { title = forSave ? "Save HGR image" : "Load HGR image";
                                 // No extension filter: *.hgr would hide NAME#062000.
                                 // On save, an empty ext also stops saveFile's
                                 // auto-append from making "...#062000.hgr".
                                 desc = forSave ? "HGR raw (saved as NAME#06xxxx)"
                                                : "HGR raw / SD-card image (NAME#06xxxx)";
                                 ext  = ""; }
        std::string picked;
        if (host->pickFilePath(forSave, title, desc, ext, dirShown, defName, picked)) {
            std::error_code ec;
            std::filesystem::path pp(pom2::fsPath(picked));
            std::string dir = pom2::utf8(pp.parent_path());
            if (!dir.empty()) dirShown = dir;
            // The OS dialog confirmed the name the user TYPED; a raw page save
            // retargets an untagged `PIC` to `PIC#062000`, which nobody confirmed.
            // Ask about the real target.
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
        // A native picker that returned false was CANCELLED (or errored): stay put.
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
        // Don't change lastImageName: openImportPreview takes the path directly, and a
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
            // Stage and validate before touching VRAM: an empty or truncated file
            // must not destroy an unsaved drawing.
            bytes.resize(static_cast<size_t>(pageBytes()) + 1);
            in.read(reinterpret_cast<char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size()));
            bytes.resize(static_cast<size_t>(in.gcount()));
            if (bytes.empty()) err = "empty file";
            else if (dhgrMode && bytes.size() < static_cast<size_t>(pageBytes()))
                err = "not a 16 KB DHGR (A2FC) dump: " + fullPath;
            // A wrong length is another kind of file (an A2FC in HGR mode, a PNG):
            // refused, neither zero-filled nor cut. 8184 is the classic HGR save
            // that stops short of the last screen hole.
            else if (bytes.size() != static_cast<size_t>(pageBytes()) &&
                     !(!dhgrMode && !grMode && !dlgrMode && bytes.size() == 8184))
                err = "not a " + std::to_string(pageBytes()) +
                      "-byte page for this mode: " + fullPath;
            else if (!host) err = "no emulator";
        }

        const bool ok = err.empty();
        if (ok) {
            bytes.resize(std::min(bytes.size(), static_cast<size_t>(pageBytes())));
            // ONE undoable stroke, like an import's "Apply to page": recorded
            // against the shadow, so the earlier steps stay valid under it. Every
            // byte is POKED, changed or not: the shadow is one frame old, and a
            // running program may have written the page since.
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
            lastImageName = name;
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
    std::string err;
    bool ok = false;
    if (saveKind == 1) {                                  // PNG export
        ok = host && host->savePng(fullPath, canvasRgba.data(),
                                   texW(), kHiresHeight, err);
        status = ok ? ("Exported PNG: " + fullPath)
                    : ("PNG export failed: " + (err.empty() ? std::string("(error)") : err));
    } else {                                              // raw page dump
        const std::string& outPath = fullPath; // already resolved before overwrite confirmation

        // 280-HIRES only: the POM1HGR tag goes into the last screen hole (page
        // offsets $1FF8-$1FFF), past the last displayed byte. DHGR dumps stay
        // pristine A2FC (the holes belong to the format); a lo-res page has no such
        // hole, and DLGR's 0x800 shadow ends before $1FF8, so an ungated tag
        // overruns it and lands in live RAM at $3F8/$7F8.
        //
        // The host reads the page back from RAM, so the tag is poked first: a real
        // edit of the user's page. A failed save puts the displaced bytes back; a
        // successful one records the tag as a one-step edit the user can undo.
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
    if (ok) lastImageName = name;
    return ok;
}

// The raw-page kind tags an untagged basename, for a new file only: an existing
// untagged file is saved under its own name.
std::string hgrpaint::HgrPaintEditor::resolvedSaveTarget(const std::string& full) const
{
    namespace fs = std::filesystem;
    if (browserSaveKind != 0 || full.empty()) return full;
    fs::path outP(pom2::fsPath(full));
    std::error_code ec;
    if (fs::exists(outP, ec) || ec || pom2::hostFileTagLength(pom2::utf8(outP.filename()))) return full;
    return pom2::utf8(outP.parent_path() /
            pom2::fsPath(sdCardDefaultName(pom2::utf8(outP.filename()), baseAddr(), saveTagType())));
}

void hgrpaint::HgrPaintEditor::handleShortcuts()
{
    // Keyboard shortcuts (HGR-02).
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return;
    // THE RULE, both editors: a focused editor window owns its own keys. They never
    // also reach the guest, where Ctrl+C breaks a BASIC program and Ctrl+V pastes
    // the host clipboard. The global chords (F11/F12, Ctrl+Alt+F/G, quick slots)
    // still pass (keychord::routeHostKey).
    // See docs/dev/ui-text-editor.md § Text editor: page, tools, files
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
        if (ImGui::IsKeyPressed(ImGuiKey_Z, refusedReplay_ == 0)) { if (io.KeyShift) doRedo(); else doUndo(); }
        if (ImGui::IsKeyPressed(ImGuiKey_Y, refusedReplay_ == 0)) doRedo();
        // Flushed first: a copy/cut mid-drag would nest in the open stroke. A
        // Select rubber-band is NOT one: see HgrPaintEditor.h (flushOpenStroke).
        if (pressed(ImGuiKey_C)) {
            flushOpenStroke();
            copySelection(false);
        }
        if (pressed(ImGuiKey_X)) {
            flushOpenStroke();
            copySelection(true);
        }
        if (pressed(ImGuiKey_V)) startPaste();
        return;   // don't let Ctrl combos fall through to plain-key tools
    }
    // A drag belongs to the tool it began with: one picked during a Select would
    // paint the rest of it with no stroke open, so with no undo.
    if (dragging || rmbErase) return;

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
        }
    }

    if (pressed(ImGuiKey_P)) pick(Tool::Pencil);
    if (pressed(ImGuiKey_E)) pick(Tool::Eraser);
    if (pressed(ImGuiKey_L)) pick(Tool::Line);
    if (pressed(ImGuiKey_R)) pick(Tool::Rectangle);
    if (pressed(ImGuiKey_F)) pick(Tool::Fill);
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
    // Not in the 16-colour modes: their plots read `color` only to detect the
    // eraser, so '1' (Black) would turn the pencil into one.
    if (!sixteenMode())
        for (int i = 0; i < 6; ++i)
            if (pressed(numKeys[i])) color = palette[i];

    // X toggles Filled, but only for the tools that expose it — otherwise it
    // silently flips hidden state with no on-screen feedback.
    if (pressed(ImGuiKey_X) && (tool == Tool::Rectangle || tool == Tool::Ellipse))
        rectFilled = !rectFilled;
    if (pressed(ImGuiKey_G)) showGrid = !showGrid;

    if (pressed(ImGuiKey_Equal) || pressed(ImGuiKey_KeypadAdd))
        zoomStep(+1);
    if (pressed(ImGuiKey_Minus) || pressed(ImGuiKey_KeypadSubtract))
        zoomStep(-1);

    if (pressed(ImGuiKey_LeftBracket))  brushSize = std::max(brushSize - 1, 1);
    if (pressed(ImGuiKey_RightBracket)) brushSize = std::min(brushSize + 1, 7);
}


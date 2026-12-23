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
// GEN2 HGR sprite editor — see HgrSpriteEditor.h. Sibling of tmssprite/TmsSpriteEditor.

#include "HgrSpriteEditor.h"
#include "HgrSpriteLayout.h"   // pure body layout: wide/narrow, arrangement, Fit
#include "PaintLayout.h"       // hgrpaint::layout::Flow (header-only, ImGui only)

#include "imgui.h"
#include "IconsFontAwesome6.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using hgrpaint::HgrColor;

namespace {

// Representative RGB for the six HGR artifact colours (crisp per-pixel grid +
// preview overlay). Order matches hgrpaint::HgrColor.
const ImU32 kSwatch[6] = {
    IM_COL32(  0,   0,   0, 255),   // Black
    IM_COL32(255, 255, 255, 255),   // White
    IM_COL32(212,  40, 255, 255),   // Violet
    IM_COL32( 40, 240,  70, 255),   // Green
    IM_COL32( 40, 130, 255, 255),   // Blue
    IM_COL32(255, 120,  40, 255),   // Orange
};
const char* kColorName[6] = { "Black", "White", "Violet", "Green", "Blue", "Orange" };

// The 16 Apple II lo-res colours for the DHGR-target picker (matches the
// paint editor's kGrPalette / Apple2Display::kLoResPalette components).
const ImU32 kDhgrSwatch[16] = {
    IM_COL32(0x00,0x00,0x00,255), IM_COL32(0xa7,0x0b,0x40,255),
    IM_COL32(0x40,0x1c,0xf7,255), IM_COL32(0xe6,0x28,0xff,255),
    IM_COL32(0x00,0x74,0x40,255), IM_COL32(0x80,0x80,0x80,255),
    IM_COL32(0x19,0x90,0xff,255), IM_COL32(0xbf,0x9c,0xff,255),
    IM_COL32(0x40,0x63,0x00,255), IM_COL32(0xe6,0x6f,0x00,255),
    IM_COL32(0x80,0x80,0x80,255), IM_COL32(0xff,0x8b,0xbf,255),
    IM_COL32(0x19,0xd7,0x00,255), IM_COL32(0xbf,0xe3,0x08,255),
    IM_COL32(0x58,0xf4,0xbf,255), IM_COL32(0xff,0xff,0xff,255),
};

} // namespace

namespace hgrsprite {

HgrSpriteEditor::HgrSpriteEditor(hgrpaint::IHgrPaintHost* host_)
    : host(host_),
      scratch(hgrpaint::kHiresSize, 0),
      colorRgba_(static_cast<size_t>(hgrpaint::kHiresWidth) * hgrpaint::kHiresHeight, 0)
{
}

HgrSpriteEditor::~HgrSpriteEditor() { releaseGL(); }

void HgrSpriteEditor::releaseGL()
{
    if (host && colorTex_) host->destroyTexture(colorTex_);
    if (host && shapeTex_) host->destroyTexture(shapeTex_);
    colorTex_ = shapeTex_ = nullptr;
}

void HgrSpriteEditor::clampGeom()
{
    wBytes_ = std::clamp(wBytes_, 1, kByteCols);
    hRows_  = std::clamp(hRows_, 1, kRows);
    frames_[current_].geo.fit(wpx(), hRows_);
    // This is the anchor on the destination page. Changing the active frame
    // must not move it, even when a wider frame clips against an edge.
    destByteCol_ = std::clamp(destByteCol_, 0, kByteCols - 1);
    destRow_ = std::clamp(destRow_, 0, kRows - 1);
}

// ── Undo primitives (scratch-only; no live poke — editor is non-destructive) ─

void HgrSpriteEditor::beginStroke() { stroke.clear(); }

void HgrSpriteEditor::commitStroke()
{
    if (stroke.empty()) return;
    undo.push_back(stroke);
    if (undo.size() > 64) undo.erase(undo.begin());   // cap history (matches paint editor)
    redo.clear();
    stroke.clear();
}

void HgrSpriteEditor::flushOpenStroke()
{
    if (!dragging) return;
    commitStroke();
    dragging = false;
    lastPx = lastPy = -1;
}

bool HgrSpriteEditor::recordPlot(int x, int y, HgrColor c)
{
    const int off = hgrpaint::targetOffset(x, y, c);
    if (off < 0) return false;
    const uint8_t old = scratch[off];
    if (hgrpaint::plotPage(scratch.data(), x, y, c) < 0) return false;   // unchanged
    stroke.push_back({static_cast<uint16_t>(off), old, scratch[off]});
    return true;
}

void HgrSpriteEditor::applyOps(const std::vector<ByteEdit>& ops, bool forward)
{
    if (forward) for (const auto& e : ops) scratch[e.addr] = e.newVal;
    // A stroke can touch one byte repeatedly (seven pixels share it).
    // Unwind in reverse order so the earliest old value wins on Undo.
    else for (auto it = ops.rbegin(); it != ops.rend(); ++it)
        scratch[it->addr] = it->oldVal;
}

void HgrSpriteEditor::doUndo()
{
    flushOpenStroke();
    if (undo.empty()) return;
    auto ops = undo.back(); undo.pop_back();
    applyOps(ops, false);
    redo.push_back(ops);
    status = "Undo";
}

void HgrSpriteEditor::doRedo()
{
    flushOpenStroke();
    if (redo.empty()) return;
    auto ops = redo.back(); redo.pop_back();
    applyOps(ops, true);
    undo.push_back(ops);
    if (undo.size() > 64) undo.erase(undo.begin());
    status = "Redo";
}

// ── Region-diff bulk-edit helpers ───────────────────────────────────────────

std::vector<std::pair<uint16_t, uint8_t>> HgrSpriteEditor::snapshotRegion() const
{
    return snapshotRegion(wBytes_, hRows_);
}

std::vector<std::pair<uint16_t, uint8_t>> HgrSpriteEditor::snapshotRegion(int wB, int hR) const
{
    std::vector<std::pair<uint16_t, uint8_t>> out;
    out.reserve(static_cast<size_t>(wB) * hR);
    for (int r = 0; r < hR; ++r)
        for (int b = 0; b < wB; ++b) {
            const int off = hgrpaint::hgrByteOffset(b * 7, r);
            if (off >= 0) out.emplace_back(static_cast<uint16_t>(off), scratch[off]);
        }
    return out;
}

void HgrSpriteEditor::commitRegionDiff(const std::vector<std::pair<uint16_t, uint8_t>>& before)
{
    // An open drag's edits precede the bulk op: keep them as their own group
    // instead of dropping them from the history.
    flushOpenStroke();
    stroke.clear();
    for (const auto& p : before)
        if (scratch[p.first] != p.second)
            stroke.push_back({p.first, p.second, scratch[p.first]});
    if (!stroke.empty()) {
        undo.push_back(stroke);
        if (undo.size() > 64) undo.erase(undo.begin());   // cap history (matches paint editor)
        redo.clear();
    }
    stroke.clear();
}

// ── Fill (bounded 4-connected flood over equal artifact colour) ─────────────

void HgrSpriteEditor::floodFill(int x, int y, HgrColor c)
{
    const int W = wpx(), H = hRows_;
    if (x < 0 || x >= W || y < 0 || y >= H) return;
    // RAW BITS, not artifact colour — the same rule the transforms follow. The
    // flood used colorAt() for connectivity, which calls a lit pixel with a
    // dark horizontal neighbour "Violet"/"Green": the shape's own edge columns
    // (column 0, whose left neighbour is off the page; column wpx()-1, whose
    // right neighbour is the blank byte PAST the sprite) never joined the
    // region, so a fill stopped one pixel short on each side (bug hunt #11).
    // The pure flood lives in HgrSpriteBlit so hgr_sprite_blit pins it.
    auto before = snapshotRegion();
    if (hgrsprite::floodFillMono(scratch.data(), W, H, x, y, c != HgrColor::Black) == 0)
        return;
    commitRegionDiff(before);
    status = "Filled";
}

// ── Whole-sprite transforms (pixel-level; chromatic snaps to HGR parity) ────

void HgrSpriteEditor::transformClear()
{
    auto before = snapshotRegion();
    for (const auto& p : before) scratch[p.first] = 0;
    commitRegionDiff(before);
    status = "Cleared";
}

// Rebuild the sprite region from a transformed colour grid.
static void rebuildFromGrid(std::vector<uint8_t>& scratch, int W, int H,
                            const std::vector<HgrColor>& g,
                            const std::vector<std::pair<uint16_t, uint8_t>>& region)
{
    for (const auto& p : region) scratch[p.first] = 0;   // clear region
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const HgrColor c = g[static_cast<size_t>(y) * W + x];
            if (c != HgrColor::Black) hgrpaint::plotPage(scratch.data(), x, y, c);
        }
}

void HgrSpriteEditor::transformInvert()
{
    const int W = wpx(), H = hRows_;
    auto before = snapshotRegion();
    std::vector<HgrColor> g(static_cast<size_t>(W) * H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            g[static_cast<size_t>(y) * W + x] =
                (hgrpaint::colorAt(scratch.data(), x, y) == HgrColor::Black)
                    ? HgrColor::White : HgrColor::Black;
    rebuildFromGrid(scratch, W, H, g, before);
    commitRegionDiff(before);
    status = "Inverted";
}

void HgrSpriteEditor::transformFlipH()
{
    const int W = wpx(), H = hRows_;
    auto before = snapshotRegion();
    std::vector<HgrColor> g(static_cast<size_t>(W) * H);
    // Sprites are a monochrome bit shape (pencil/fill draw White, which
    // plotPage writes without parity-snapping). Transform the raw bits, NOT
    // the artifact colour: colorAt() classifies isolated/edge pixels as a
    // chromatic Violet/Green, and re-plotting that through plotPage would snap
    // the pixel back onto the colour's required column parity — shifting it
    // ±1 whenever the flip changes its parity.
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            g[static_cast<size_t>(y) * W + x] =
                hgrpaint::pixelOn(scratch.data(), W - 1 - x, y)
                    ? HgrColor::White : HgrColor::Black;
    rebuildFromGrid(scratch, W, H, g, before);
    commitRegionDiff(before);
    status = "Flipped horizontally";
}

void HgrSpriteEditor::transformFlipV()
{
    const int W = wpx(), H = hRows_;
    auto before = snapshotRegion();
    std::vector<HgrColor> g(static_cast<size_t>(W) * H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            g[static_cast<size_t>(y) * W + x] =
                hgrpaint::pixelOn(scratch.data(), x, H - 1 - y)
                    ? HgrColor::White : HgrColor::Black;   // raw bits, not artifact colour
    rebuildFromGrid(scratch, W, H, g, before);
    commitRegionDiff(before);
    status = "Flipped vertically";
}

void HgrSpriteEditor::transformShift(int dx, int dy)
{
    const int W = wpx(), H = hRows_;
    auto before = snapshotRegion();
    std::vector<HgrColor> g(static_cast<size_t>(W) * H, HgrColor::Black);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const int sx = x - dx, sy = y - dy;
            if (sx < 0 || sx >= W || sy < 0 || sy >= H) continue;
            g[static_cast<size_t>(y) * W + x] =
                hgrpaint::pixelOn(scratch.data(), sx, sy)   // raw bits, not artifact colour
                    ? HgrColor::White : HgrColor::Black;
        }
    rebuildFromGrid(scratch, W, H, g, before);
    commitRegionDiff(before);
    status = "Shifted";
}

// Rotate 90° clockwise. Unlike TMS sprites the geometry is not square, so W and
// H swap: new width = ceil(H px / 7) bytes, new height = old width in px. Only
// allowed while the rotated height fits the page (button disabled otherwise).
// Like loadDevSprite, the geometry change itself is not undoable — undo restores
// the bytes of the union of the old + new regions.
void HgrSpriteEditor::transformRotateCW()
{
    const int W = wpx(), H = hRows_;
    const int nW = (H + 6) / 7;          // new byte width  = ceil(H px / 7)
    const int nH = W;                    // new height (rows) = old width (px)
    if (nW > kByteCols || nH > kRows) return;
    std::vector<HgrColor> src(static_cast<size_t>(W) * H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            src[static_cast<size_t>(y) * W + x] =
                hgrpaint::pixelOn(scratch.data(), x, y)   // raw bits, not artifact colour
                    ? HgrColor::White : HgrColor::Black;
    auto before = snapshotRegion(std::max(wBytes_, nW), std::max(hRows_, nH));
    for (const auto& p : before) scratch[p.first] = 0;
    wBytes_ = nW;
    hRows_  = nH;
    clampGeom();
    // dest(x,y) = src(y, H-1-x); columns past H-1 are the rounded-up byte padding.
    for (int y = 0; y < nH; ++y)
        for (int x = 0; x < nW * 7; ++x) {
            const int sx = y, sy = H - 1 - x;
            if (sy < 0) continue;
            const HgrColor c = src[static_cast<size_t>(sy) * W + sx];
            if (c != HgrColor::Black) hgrpaint::plotPage(scratch.data(), x, y, c);
        }
    commitRegionDiff(before);
    status = "Rotated 90\xC2\xB0";
}

// ── Live-card actions + files ───────────────────────────────────────────────

// ── Sprite bytes: mono shape (×1) or single-colour doubled clock pattern (×2) ─
//
// The sprite is authored as a MONOCHROME shape in `scratch` (white pixels). At
// ×2 the whole sprite takes a single chosen colour `color_`: each lit pixel is
// doubled into a 2-aligned NTSC colour clock (light one column of the pair + the
// palette high bit), so the doubled sprite reads as that one artifact colour
// instead of the solid white two-adjacent-dots would otherwise give.
void HgrSpriteEditor::buildSpriteBytes(std::vector<uint8_t>& out, int& wB, int& hR) const
{
    rasterize(scratch, wBytes_, hRows_, mag2_, color_, palGroup1_, out, wB, hR);
}

void HgrSpriteEditor::rasterize(const std::vector<uint8_t>& image, int width, int rows, bool doubled,
                                HgrColor ink, bool palette,
                                std::vector<uint8_t>& out, int& wB, int& hR)
{
    if (doubled) {
        const int W = width * 7;
        std::vector<HgrColor> cells(static_cast<size_t>(W) * rows, HgrColor::Black);
        for (int y = 0; y < rows; ++y)
            for (int x = 0; x < W; ++x)
                if (hgrpaint::pixelOn(image.data(), x, y))
                    cells[static_cast<size_t>(y) * W + x] = ink;
        wB = width * 2;
        hR = rows * 2;
        out.assign(static_cast<size_t>(wB) * hR, 0);
        magnifyColor2x(cells.data(), width, rows, out.data());
    } else {
        wB = width;
        hR = rows;
        out.assign(static_cast<size_t>(wB) * hR, 0);
        extract(image.data(), 0, 0, width, rows, out.data());
        // ×1 palette group selector (Woz's bit 7): group 1 shifts the whole
        // sprite's artifact family Violet→Blue / Green→Orange. Palette is per-byte
        // on HGR. Replace any palette bits from loaded/grabbed bytes with the
        // selected group; empty shape bytes stay $00 in either group.
        for (auto& byte : out) {
            byte &= 0x7Fu;
            if (palette && byte) byte |= 0x80u;
        }
    }
}

// ── DHGR target ──────────────────────────────────────────────────────────────

void HgrSpriteEditor::buildDhgrPair(std::vector<uint8_t>& pair, int px0) const
{
    pair.assign(hgrpaint::kDhgrPairSize, 0);
    for (int y = 0; y < hRows_; ++y)
        for (int x = 0; x < wpx(); ++x)
            if (hgrpaint::pixelOn(scratch.data(), x, y))
                hgrpaint::plotDhgrPixel(pair.data(), px0 + x, y, dhgrColor_);
}

void HgrSpriteEditor::snapshotDhgrPair(const std::vector<uint8_t>& memory,
                                       std::vector<uint8_t>& pair) const
{
    pair.assign(hgrpaint::kDhgrPairSize, 0);
    const uint16_t base = pageBase();
    if (auxMem_ && auxMem_->size() >= static_cast<size_t>(base) + hgrpaint::kHiresSize)
        std::copy(auxMem_->begin() + base,
                  auxMem_->begin() + base + hgrpaint::kHiresSize, pair.begin());
    if (memory.size() >= static_cast<size_t>(base) + hgrpaint::kHiresSize)
        std::copy(memory.begin() + base,
                  memory.begin() + base + hgrpaint::kHiresSize,
                  pair.begin() + hgrpaint::kHiresSize);
}

void HgrSpriteEditor::stampToDhgrPage(const std::vector<uint8_t>& memory)
{
    if (!host) return;
    // Plot the lit shape pixels (transparent background) over a copy of the
    // live pair, then poke only the changed bytes of each plane.
    std::vector<uint8_t> cur;
    snapshotDhgrPair(memory, cur);
    std::vector<uint8_t> mod = cur;
    for (int y = 0; y < hRows_; ++y)
        for (int x = 0; x < wpx(); ++x)
            if (hgrpaint::pixelOn(scratch.data(), x, y))
                hgrpaint::plotDhgrPixel(mod.data(), destPxX_ + x - frames_[current_].geo.px,
                                        destRow_ + y - frames_[current_].geo.py,
                                        dhgrColor_);
    const uint16_t base = pageBase();
    host->beginBatch();
    for (int off = 0; off < hgrpaint::kDhgrPairSize; ++off) {
        if (mod[off] == cur[off]) continue;
        if (off < hgrpaint::kHiresSize)
            host->pokeAuxByte(static_cast<uint16_t>(base + off), mod[off]);
        else
            host->pokeByte(static_cast<uint16_t>(base + off - hgrpaint::kHiresSize),
                           mod[off]);
    }
    host->endBatch();
    status = "Stamped to DHGR page";
}

void HgrSpriteEditor::grabFromDhgrPage(const std::vector<uint8_t>& memory)
{
    // Shape = non-black DHGR pixels of the W×H rectangle; the sprite colour
    // becomes the dominant non-black index under it.
    std::vector<uint8_t> cur;
    snapshotDhgrPair(memory, cur);
    int histogram[16] = {0};
    auto before = snapshotRegion();
    for (const auto& p : before) scratch[p.first] = 0;
    for (int y = 0; y < hRows_; ++y)
        for (int x = 0; x < wpx(); ++x) {
            const auto& g = frames_[current_].geo;
            const int c = hgrpaint::dhgrColorAt(cur.data(), destPxX_ + x - g.px,
                                                destRow_ + y - g.py);
            if (c > 0) {
                ++histogram[c & 0x0F];
                hgrpaint::plotPage(scratch.data(), x, y, HgrColor::White);
            }
        }
    int best = dhgrColor_, bestN = 0;
    for (int c = 1; c < 16; ++c)
        if (histogram[c] > bestN) { bestN = histogram[c]; best = c; }
    if (bestN > 0) dhgrColor_ = best;
    commitRegionDiff(before);
    status = "Grabbed from DHGR page";
}

bool HgrSpriteEditor::takePaintStamp(hgrpaint::PaintClip& clip, bool& secondPage)
{
    if (!sendToPaint_) return false;
    sendToPaint_ = false;
    secondPage = page2_;
    clip = {};
    clip.sixteen = dhgrTarget_;
    if (dhgrTarget_) {
        clip.w = std::min(wpx(), hgrpaint::kDhgrWidth);
        clip.h = hRows_;
        for (int y = 0; y < clip.h; ++y)
            for (int x = 0; x < clip.w; ++x)
                clip.idx.push_back(hgrpaint::pixelOn(scratch.data(), x, y) ? dhgrColor_ : 0);
    } else {
        std::vector<uint8_t> bytes;
        int columns, rows;
        buildSpriteBytes(bytes, columns, rows);
        std::vector<uint8_t> page(hgrpaint::kHiresSize);
        stamp(bytes.data(), columns, rows, 0, 0,
              [&](int off, uint8_t value) { page[off] = value; });
        clip.spritePalette = mag2_ ? int(color_ == HgrColor::Blue || color_ == HgrColor::Orange)
                                    : int(palGroup1_);
        clip.w = std::min(columns * 7, hgrpaint::kHiresWidth);
        clip.h = std::min(rows, hgrpaint::kHiresHeight);
        for (int y = 0; y < clip.h; ++y)
            for (int x = 0; x < clip.w; ++x)
                clip.px.push_back(hgrpaint::colorAt(page.data(), x, y));
    }
    return true;
}

void HgrSpriteEditor::stampToPage(const std::vector<uint8_t>* memory)
{
    if (!host) return;
    std::vector<uint8_t> bytes; int wB = 0, hR = 0;
    buildSpriteBytes(bytes, wB, hR);
    const uint16_t base = pageBase();
    host->beginBatch();
    const auto& g = frames_[current_].geo;
    const int left = destByteCol_ * 7 - g.px * magF();
    const int top = destRow_ - g.py * magF();
    const int shift = (left % 7 + 7) % 7;
    const int col = (left - shift) / 7;
    if (!shift) {
        stamp(bytes.data(), wB, hR, col, top,
              [&](int off, uint8_t v) { host->pokeByte(uint16_t(base + off), v); });
    } else {
        const auto shifted = shiftSprite(bytes, wB, hR, shift, 7, true);
        for (int r = 0; r < hR; ++r) {
            if (top + r < 0 || top + r >= kRows) continue;
            for (int b = 0; b <= wB; ++b) {
                if (col + b < 0 || col + b >= kByteCols) continue;
                const int addr = base + hgrpaint::hgrByteOffset((col+b)*7, top+r);
                const auto i = size_t(r)*(wB+1)+b;
                const uint8_t old = memory && size_t(addr) < memory->size() ? (*memory)[addr] : 0;
                host->pokeByte(uint16_t(addr), uint8_t((old & shifted.mask[i]) | shifted.pixels[i]));
            }
        }
    }
    host->endBatch();
    status = mag2_ ? "Stamped to HGR page (\xC3\x97""2 " + std::string(kColorName[static_cast<int>(color_)]) + ")"
                   : "Stamped to HGR page";
}

// Inverse of Stamp: extract the wBytes×hRows rectangle at (Byte X, Row Y) from
// the live HGR page into the scratch canvas — grab from screen, edit as sprite.
void HgrSpriteEditor::grabFromPage(const std::vector<uint8_t>& memory)
{
    const uint16_t base = pageBase();
    const size_t need = static_cast<size_t>(base) + hgrpaint::kHiresSize;
    if (memory.size() < need) { status = "Page out of RAM"; return; }
    std::vector<uint8_t> spr(static_cast<size_t>(wBytes_) * hRows_, 0);
    const auto& g = frames_[current_].geo;
    const int left = destByteCol_*7 - g.px, top = destRow_ - g.py;
    if (left % 7 == 0) {
        extract(memory.data() + base, left/7, top, wBytes_, hRows_, spr.data());
    } else {
        for (int y = 0; y < hRows_; ++y)
            for (int x = 0; x < wpx(); ++x) {
                if (left+x < 0 || left+x >= 280 || top+y < 0 || top+y >= kRows) continue;
                if (hgrpaint::pixelOn(memory.data()+base, left+x, top+y))
                    spr[y*wBytes_+x/7] |= uint8_t(1 << (x%7));
            }
    }
    auto before = snapshotRegion();
    for (const auto& p : before) scratch[p.first] = 0;
    stamp(spr.data(), wBytes_, hRows_, 0, 0,
          [&](int off, uint8_t v) { scratch[off] = v; });
    commitRegionDiff(before);
    status = "Grabbed from HGR page";
}

// ── Files (native picker first; ImGui browser fallback — mirrors the paint
//    editor's openFileBrowser / performFileAction / renderFileBrowser split) ──

void HgrSpriteEditor::openFileBrowser(FileAction a)
{
    browserAction = a;
    if (browserDir.empty()) {
        std::error_code ec;
        browserDir = pom2::utf8(std::filesystem::current_path(ec));
        if (ec || browserDir.empty()) browserDir = ".";
    }
    const bool forSave = (a != FileAction::LoadSprite && a != FileAction::LoadSet && a != FileAction::LoadSheet);
    std::string title, desc, defName;
    switch (a) {
    case FileAction::LoadSheet:
        title = "Import sprite sheet"; desc = "Image"; browserExts = "png,bmp,jpg,jpeg"; break;
    case FileAction::Tables:
        title = "Export sprite tables"; desc = "Sprite data";
        browserExts = format_ == 3 ? "bin" : "asm";
        defName = sanitizeAsmName(asmName_) + "_tables." + browserExts;
        break;
    case FileAction::LoadSet:
    case FileAction::SaveSet:
        title = forSave ? "Save sprite frames" : "Open sprite frames";
        desc = "POM2 sprite frames"; browserExts = "p2spr";
        if (forSave) defName = sanitizeAsmName(asmName_) + ".p2spr";
        break;
    case FileAction::LoadSprite:
        title = "Load HGR sprite";   desc = "HGR sprite bytes"; browserExts = "hgrspr,bin"; break;
    case FileAction::SaveSprite:
        title = "Save HGR sprite";   desc = "HGR sprite bytes"; browserExts = "hgrspr,bin";
        defName = "sprite.hgrspr"; break;
    case FileAction::SavePng:
        title = "Export sprite PNG"; desc = "PNG image";        browserExts = "png";
        defName = "sprite.png"; break;
    case FileAction::ExportAsm:
        title = "Export ca65 sprite"; desc = "ca65 assembly";   browserExts = "asm";
        defName = sanitizeAsmName(asmName_) + ".asm"; break;
    }
    if (host) {
        std::string picked;
        if (host->pickFilePath(forSave, title, desc, browserExts, browserDir, defName, picked)) {
            // Track where the user went so the next pick starts there too.
            const std::string dir = pom2::utf8(pom2::fsPath(picked).parent_path());
            if (!dir.empty()) browserDir = dir;
            performFileAction(a, picked);
            return;
        }
        // A native picker that returned false means the user CANCELLED — stay
        // put. Only fall back to the ImGui browser when the host has no native
        // picker at all (WASM, Linux without zenity/kdialog).
        if (host->nativeFilePickerAvailable()) return;
    }
    std::snprintf(browserSaveName, sizeof(browserSaveName), "%s", defName.c_str());
    browserOpen = true;
}

// Shared by the native picker and the ImGui browser. Returns false only on a
// failed save (so the ImGui browser keeps its popup open); true otherwise.
bool HgrSpriteEditor::performFileAction(FileAction a, const std::string& fullPath)
{
    switch (a) {
    case FileAction::LoadSheet:
        return loadSheet(fullPath);
    case FileAction::SaveSet:
    case FileAction::Tables: {
        const std::string data = a == FileAction::SaveSet ? encodeProject() : pendingExport_;
        std::string err;
        if (!host || data.empty() || !host->saveBytes(fullPath, data.data(), data.size(), err)) {
            status = "Save failed: " + err;
            return false;
        }
        status = "Saved " + fullPath;
        return true;
    }
    case FileAction::LoadSet: {
        std::FILE* file = pom2::fopenUtf8(fullPath, "rb");
        if (!file) { status = "Cannot open sprite frames"; return true; }
        std::string data(1 + 16 + maxFrames * (18 + kByteCols*kRows), 0);
        const size_t count = std::fread(data.data(), 1, data.size(), file);
        const bool ok = std::ferror(file) == 0;
        std::fclose(file);
        data.resize(count);
        if (!ok || !decodeProject(data)) status = "Invalid sprite frames file";
        return true;
    }
    case FileAction::LoadSprite: {
        std::FILE* f = pom2::fopenUtf8(fullPath, "rb");
        if (!f) { status = "Cannot open file"; return true; }
        std::vector<uint8_t> spr(static_cast<size_t>(wBytes_) * hRows_, 0);
        // Short, nonempty files are zero-padded.
        const size_t got = std::fread(spr.data(), 1, spr.size(), f);
        const bool readError = std::ferror(f) != 0;
        const int closeResult = std::fclose(f);
        if (readError || closeResult != 0) {
            status = "Cannot read sprite file";
            return true;
        }
        if (got == 0) {
            status = "Sprite file is empty";
            return true;
        }
        auto before = snapshotRegion();
        for (const auto& p : before) scratch[p.first] = 0;
        stamp(spr.data(), wBytes_, hRows_, 0, 0,
              [&](int off, uint8_t v) { scratch[off] = v; });
        commitRegionDiff(before);
        status = "Loaded sprite (current W\xC3\x97H)";
        return true;
    }
    case FileAction::SaveSprite: {
        // Raw bytes follow the active regime: mono ×1, or the doubled single-
        // colour ×2 pattern (buildSpriteBytes). A raw ×2 file has no geometry
        // header, so reload it with the matching W×H — or use Export ASM for a
        // labelled, self-describing form.
        std::vector<uint8_t> spr; int wB = 0, hR = 0;
        buildSpriteBytes(spr, wB, hR);
        // Through the host's commit (temp + rename, fsync on POM2): fopen("wb")
        // truncated the user's previous sprite before the first byte was
        // written, and neither fwrite's count nor fclose's return was checked,
        // so a full disk still said "Saved sprite".
        if (!host) { status = "Cannot write file: no host"; return false; }
        std::string err;
        const bool ok = host->saveBytes(fullPath, spr.data(), spr.size(), err);
        status = ok ? (mag2_ ? "Saved sprite (\xC3\x97""2)" : "Saved sprite")
                    : ("Save failed: " + (err.empty() ? std::string("(error)") : err));
        return ok;
    }
    case FileAction::SavePng: {
        // WYSIWYG image: decode the sprite's real bytes (mono ×1 / single-colour
        // ×2) through the NTSC pipeline and crop to the sprite region — matches
        // the colour view, unlike the raw .hgrspr which stays the mono source.
        if (!host) { status = "PNG failed: no host"; return false; }
        std::vector<uint8_t> bytes; int wB = 0, hR = 0;
        buildSpriteBytes(bytes, wB, hR);
        std::vector<uint8_t> pg(hgrpaint::kHiresSize, 0);
        stamp(bytes.data(), wB, hR, 0, 0,
              [&](int off, uint8_t v) { pg[off] = v; });
        std::vector<uint32_t> full(static_cast<size_t>(hgrpaint::kHiresWidth) *
                                   hgrpaint::kHiresHeight, 0);
        host->renderHgrPage(pg.data(), full.data(), false, false);
        // Clip to the page the host just rendered. `stamp` above already
        // dropped every byte past column kByteCols / row kRows (byteAddr
        // returns -1), and renderHgrPage's contract is exactly
        // kHiresWidth x kHiresHeight — so cropping to the UNCLIPPED sprite
        // size walked off the end of `full`: a ×2 sprite wider than 20 bytes
        // stitched the next scanline into its right edge, and one taller than
        // 96 rows read past the buffer outright (ASan, bug hunt #7).
        const int W = std::min(wB * 7, hgrpaint::kHiresWidth);
        const int H = std::min(hR, hgrpaint::kHiresHeight);
        std::vector<uint32_t> rgba(static_cast<size_t>(W) * H, 0);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                rgba[static_cast<size_t>(y) * W + x] =
                    full[static_cast<size_t>(y) * hgrpaint::kHiresWidth + x];
        std::string err;
        const bool ok = host->savePng(fullPath, rgba.data(), W, H, err);
        status = ok ? "Saved PNG" : (std::string("PNG failed: ") + err);
        return ok;
    }
    case FileAction::ExportAsm: {
        // DHGR target: two tables per sprite — the aux-plane bytes then the
        // main-plane bytes of the rasterised shape (colour baked in), rows ×
        // ceil(byteCols/2) bytes each. Rasterised at dot 0, and DHGR colour
        // follows the dot's phase mod 4 while a byte-column pair is 14 dots
        // (14 mod 4 = 2): the tables are right only at an EVEN plane-byte
        // column (every 28 dots). At an odd one every colour cell straddles
        // two shape pixels and the hue changes.
        if (dhgrTarget_) {
            std::vector<uint8_t> pair;
            buildDhgrPair(pair, 0);
            // One lit shape pixel rasterises to ONE DHGR colour pixel, and a DHGR
            // line holds only kDhgrWidth (140) of them — buildDhgrPair already
            // drops the rest (plotDhgrPixel range-checks x). The export has to
            // clip with it, which is what dhgrExportRowBytes does. Deriving the
            // row length from the un-clipped wpx() here instead put it above the
            // 40 bytes a plane row actually has, so every row read on past its
            // own end (garbage tables from W = 21 bytes up), and on the last
            // row — y = 191, page offset $1FD0 — it ran past the end of
            // the 16 KB pair itself: a heap over-read from W = 25 bytes, up to 32
            // bytes at the UI maximum W = 40 / H = 192.
            const int nPer = dhgrExportRowBytes(wpx());        // bytes per plane/row
            std::vector<uint8_t> auxB(static_cast<size_t>(nPer) * hRows_, 0);
            std::vector<uint8_t> mainB(auxB.size(), 0);
            extractDhgrPlanes(pair.data(), nPer, hRows_, auxB.data(), mainB.data());
            const std::string name = sanitizeAsmName(asmName_);
            const bool clipped = wpx() > hgrpaint::kDhgrWidth;
            const std::string note =
                "DHGR pair; colour " + std::to_string(dhgrColor_) +
                "; blit aux+main at an EVEN plane byte column (28-dot steps; "
                "odd columns shift the colour phase)" +
                (clipped ? "; CLIPPED to the " +
                           std::to_string(hgrpaint::kDhgrWidth) +
                           "-pixel DHGR line width"
                         : "");
            const std::string text =
                formatSpriteAsm(name + "_aux",  nPer, hRows_, auxB.data(),  note) +
                "\n" +
                formatSpriteAsm(name + "_main", nPer, hRows_, mainB.data(), note) +
                frames_[current_].geo.assembly(name + "_geo", 0, 1);
            if (!host) { status = "Cannot write file: no host"; return false; }
            std::string err;
            const bool ok = host->saveBytes(fullPath, text.data(), text.size(), err);
            status = !ok ? ("Export failed: " + (err.empty() ? std::string("(error)") : err))
                   : clipped ? "Exported ca65 DHGR sprite (aux+main) \xE2\x80\x94 clipped to 140 px"
                             : "Exported ca65 DHGR sprite (aux+main)";
            return ok;
        }
        // Write the dev-catalogue ca65 format — parseable back by the host's
        // dev-sprite library loader (round-trip pinned by sprite_asm_export_smoke).
        // Regime-aware: mono ×1 (48 B for a 3×16), or the doubled single-colour ×2
        // block (4× the bytes) whose colour is baked into the colour-clock +
        // palette bit. The ×2 form gets a `_x2` label + a colour/parity/mode note.
        std::vector<uint8_t> spr; int wB = 0, hR = 0;
        buildSpriteBytes(spr, wB, hR);
        std::string name = sanitizeAsmName(asmName_);
        std::string note;
        if (mag2_) {
            name += "_x2";
            const bool clear = (color_ == HgrColor::Black);
            note = std::string("x2 colour = ") + kColorName[static_cast<int>(color_)] +
                   "; doubled colour-clock, place at even x, blit " +
                   (clear ? "CLEAR (black punch)" : "SET");
        } else if (palGroup1_) {
            note = "x1 palette group 1 (blue/orange), bit 7 set";
        }
        const std::string text = formatSpriteAsm(name, wB, hR, spr.data(), note) +
            frames_[current_].geo.assembly(name + "_geo", 0, magF());
        if (!host) { status = "Cannot write file: no host"; return false; }
        std::string err;
        const bool ok = host->saveBytes(fullPath, text.data(), text.size(), err);
        status = ok ? (mag2_ ? "Exported ca65 sprite (\xC3\x97""2)" : "Exported ca65 sprite")
                    : ("Export failed: " + (err.empty() ? std::string("(error)") : err));
        return ok;
    }
    }
    return true;
}

void HgrSpriteEditor::renderFileBrowser()
{
    namespace fs = std::filesystem;
    if (browserOpen) { ImGui::OpenPopup("HGR Sprite File##browser"); browserOpen = false; }

    const ImVec2 vpCenter = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(vpCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(600, 460), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("HGR Sprite File##browser", nullptr, ImGuiWindowFlags_NoCollapse))
        return;

    const bool forSave = (browserAction != FileAction::LoadSprite && browserAction != FileAction::LoadSet && browserAction != FileAction::LoadSheet);
    switch (browserAction) {
    case FileAction::LoadSheet: ImGui::TextUnformatted("Import sprite sheet"); break;
    case FileAction::LoadSet: ImGui::TextUnformatted("Open sprite frames"); break;
    case FileAction::SaveSet: ImGui::TextUnformatted("Save sprite frames"); break;
    case FileAction::Tables: ImGui::TextUnformatted("Export sprite tables"); break;
    case FileAction::LoadSprite: ImGui::TextUnformatted("Load raw HGR sprite bytes (current W\xC3\x97H)"); break;
    case FileAction::SaveSprite: ImGui::TextUnformatted("Save raw HGR sprite bytes"); break;
    case FileAction::SavePng:    ImGui::TextUnformatted("Export sprite PNG"); break;
    case FileAction::ExportAsm:  ImGui::TextUnformatted("Export ca65 sprite (.byte block, dev-library format)"); break;
    }
    ImGui::TextDisabled("%s", browserDir.c_str());
    ImGui::Separator();

    // ── Directory + file listing ─────────────────────────────────────────────
    ImGui::BeginChild("##fblist", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 2.0f), true);
    if (ImGui::Selectable("../", false)) {
        fs::path up = pom2::fsPath(browserDir).parent_path();
        if (!up.empty()) browserDir = pom2::utf8(up);
    }
    std::vector<fs::directory_entry> dirs, files;
    try {
        for (const auto& e : fs::directory_iterator(pom2::fsPath(browserDir),
                 fs::directory_options::skip_permission_denied)) {
            std::error_code ec;
            if (e.is_directory(ec)) dirs.push_back(e);
            else if (e.is_regular_file(ec)) files.push_back(e);
        }
    } catch (...) {
        ImGui::TextDisabled("(cannot read this directory)");
    }
    auto byName = [](const fs::directory_entry& a, const fs::directory_entry& b) {
        return pom2::utf8(a.path().filename()) < pom2::utf8(b.path().filename());
    };
    std::sort(dirs.begin(), dirs.end(), byName);
    std::sort(files.begin(), files.end(), byName);

    for (const auto& d : dirs) {
        const std::string name = pom2::utf8(d.path().filename());
        if (ImGui::Selectable((name + "/").c_str(), false))
            browserDir = pom2::utf8(d.path());
    }
    // Highlight files whose extension matches the pending action's filter.
    auto extRelevant = [this](std::string ext) {
        if (!ext.empty() && ext[0] == '.') ext.erase(0, 1);
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        size_t pos = 0;
        while (pos <= browserExts.size()) {
            const size_t comma = browserExts.find(',', pos);
            const std::string tok = browserExts.substr(pos, comma - pos);
            if (tok == ext) return true;
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        return false;
    };
    for (const auto& f : files) {
        std::error_code ec;
        const std::uintmax_t sz = f.file_size(ec);
        const std::string name = pom2::utf8(f.path().filename());
        const bool relevant = extRelevant(pom2::utf8(f.path().extension()));
        char label[320];
        std::snprintf(label, sizeof(label), "%-28s %8llu B", name.c_str(),
                      static_cast<unsigned long long>(sz));
        if (!relevant) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(150, 150, 150, 255));
        if (ImGui::Selectable(label, false)) {
            if (forSave) {
                std::snprintf(browserSaveName, sizeof(browserSaveName), "%s", name.c_str());
            } else {                       // Load: act immediately
                performFileAction(browserAction, pom2::utf8(f.path()));
                ImGui::CloseCurrentPopup();
            }
        }
        if (!relevant) ImGui::PopStyleColor();
    }
    ImGui::EndChild();

    // ── Action row ───────────────────────────────────────────────────────────
    if (forSave) {
        ImGui::SetNextItemWidth(-160);
        ImGui::InputText("##fbname", browserSaveName, sizeof(browserSaveName));
        ImGui::SameLine();
        if (ImGui::Button("Save", ImVec2(70, 0)) && browserSaveName[0]) {
            const std::string full = pom2::utf8(pom2::fsPath(browserDir) / pom2::fsPath(browserSaveName));
            // Ask before replacing somebody's file. The native dialog asks by
            // itself; this browser is the only picker in the browser build and
            // on a Linux box with no zenity/kdialog, and it wrote straight over
            // an existing sprite, PNG or .asm. (No name is retargeted here,
            // unlike the paint editor's NAME#06xxxx: what is typed is written.)
            std::error_code ec;
            if (fs::exists(pom2::fsPath(full), ec)) {
                browserOverwritePath = full;
                ImGui::OpenPopup("Overwrite?##sproverwrite");
            } else if (performFileAction(browserAction, full)) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
    }
    const bool cancel = ImGui::Button("Cancel", ImVec2(70, 0));

    // Stacked on the browser modal, so a "Cancel" comes back to the file list
    // with the name still typed in. Closing the BROWSER has to happen after
    // this popup's EndPopup(): inside it, CloseCurrentPopup() closes only it.
    bool closeBrowserAfterOverwrite = false;
    if (ImGui::BeginPopupModal("Overwrite?##sproverwrite", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("This file already exists:");
        ImGui::TextDisabled("%s",
            pom2::utf8(pom2::fsPath(browserOverwritePath).filename()).c_str());
        ImGui::TextUnformatted("Replace its contents?");
        ImGui::Separator();
        if (ImGui::Button("Overwrite", ImVec2(100, 0))) {
            const bool ok = performFileAction(browserAction, browserOverwritePath);
            browserOverwritePath.clear();
            ImGui::CloseCurrentPopup();
            if (ok) closeBrowserAfterOverwrite = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100, 0))) {
            browserOverwritePath.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (closeBrowserAfterOverwrite || cancel) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// ── Dev sprite library (dev/lib/gen2/sprites via the host) ──────────────────

void HgrSpriteEditor::loadDevSprite(const hgrpaint::DevSprite& s)
{
    wBytes_ = s.wBytes;
    hRows_  = s.hRows;
    clampGeom();
    auto before = snapshotRegion();
    for (const auto& p : before) scratch[p.first] = 0;
    stamp(s.bytes.data(), wBytes_, hRows_, 0, 0,
          [&](int off, uint8_t v) { scratch[off] = v; });
    commitRegionDiff(before);
    status = "Loaded dev sprite: " + s.name;
}

// The library section exists only when the host serves one: a host with none
// (POM2 today) shows no header, no path and no "not found" line.
bool HgrSpriteEditor::hasDevSprites()
{
    if (!host) return false;
    if (!devLoaded_) { devCats_ = host->devSprites(); devLoaded_ = true; }
    for (const auto& c : devCats_)
        if (!c.sprites.empty()) return true;
    return false;
}

void HgrSpriteEditor::renderDevSprites()
{
    if (!hasDevSprites()) return;
    devCat_ = std::clamp(devCat_, 0, static_cast<int>(devCats_.size()) - 1);

    ImGui::SetNextItemWidth(180);
    if (ImGui::BeginCombo("Category", devCats_[devCat_].name.c_str())) {
        for (int i = 0; i < static_cast<int>(devCats_.size()); ++i)
            if (ImGui::Selectable(devCats_[i].name.c_str(), devCat_ == i))
                devCat_ = i;
        ImGui::EndCombo();
    }

    const auto& cat = devCats_[devCat_];
    if (cat.sprites.empty()) return;

    // Uniform thumbnail size per category (one file = one geometry: ×1 3×16, or a
    // per-project ×2 6×32). Geometry comes from the loader's header parse.
    const int    W  = cat.sprites[0].wBytes * 7;
    const int    H  = cat.sprites[0].hRows;
    const float  th = 3.0f;                              // px per sprite pixel
    const ImVec2 sz(W * th, H * th);
    const float  cellW = sz.x + ImGui::GetStyle().ItemSpacing.x + 6.0f;
    const float  avail = ImGui::GetContentRegionAvail().x;
    const int    perRow = std::max(1, static_cast<int>(avail / cellW));

    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < static_cast<int>(cat.sprites.size()); ++i) {
        const auto& s = cat.sprites[i];
        ImGui::PushID(i);
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##thumb", sz);
        const bool hov = ImGui::IsItemHovered();
        dl->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), IM_COL32(20,20,20,255));
        for (int y = 0; y < s.hRows; ++y)
            for (int x = 0; x < s.wBytes * 7; ++x) {
                const int b = x / 7, bit = x % 7;
                if ((s.bytes[static_cast<size_t>(y) * s.wBytes + b] >> bit) & 1) {
                    const ImVec2 a(p0.x + x * th, p0.y + y * th);
                    dl->AddRectFilled(a, ImVec2(a.x + th, a.y + th), IM_COL32(230,230,230,255));
                }
            }
        dl->AddRect(p0, ImVec2(p0.x + sz.x, p0.y + sz.y),
                    hov ? IM_COL32(255,255,0,255) : IM_COL32(90,90,90,255));
        // Regime badge: a hue chip in the top-left corner marks a ×2 (doubled,
        // chosen-colour) sprite; ×1 mono/artifact sprites carry none.
        if (s.x2) {
            ImU32 chip = IM_COL32(255, 255, 0, 255);        // unknown hue → yellow
            for (int c = 0; c < 6; ++c) if (s.colour == kColorName[c]) chip = kSwatch[c];
            dl->AddRectFilled(p0, ImVec2(p0.x + 7, p0.y + 7), chip);
            dl->AddRect(p0, ImVec2(p0.x + 7, p0.y + 7), IM_COL32(0, 0, 0, 200));
        }
        if (hov) {
            const std::string tag = s.x2
                ? (s.colour.empty() ? std::string("\xC3\x97""2")
                                    : "\xC3\x97""2 " + s.colour)
                : std::string("\xC3\x97""1 (artifact)");
            ImGui::SetTooltip("%s\n%s", s.name.c_str(), tag.c_str());
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) loadDevSprite(s);
        }
        ImGui::PopID();
        if ((i % perRow) != perRow - 1 && i != static_cast<int>(cat.sprites.size()) - 1)
            ImGui::SameLine();
    }
}

// ── Shortcuts ───────────────────────────────────────────────────────────────

void HgrSpriteEditor::handleShortcuts()
{
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return;
    hgrpaint::layout::holdKeyboard();   // its keys are not typed on the Apple II too
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    const bool ctrl = io.KeyCtrl || io.KeySuper;
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z, false)) { io.KeyShift ? doRedo() : doUndo(); }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y, false)) doRedo();
    if (!ctrl) {
        if (ImGui::IsKeyPressed(ImGuiKey_B, false)) tool = Tool::Pencil;
        if (ImGui::IsKeyPressed(ImGuiKey_E, false)) tool = Tool::Eraser;
        if (ImGui::IsKeyPressed(ImGuiKey_G, false)) tool = Tool::Fill;
    }
}

// ── UI ──────────────────────────────────────────────────────────────────────

static float buttonWidth(const char* label)
{
    return ImGui::CalcTextSize(label, nullptr, true).x + 2.0f * ImGui::GetStyle().FramePadding.x;
}

// A width `px` at the 14 px base font, grown with the UI scale.
static float em(float px) { return std::round(ImGui::GetFontSize() * (px / 14.0f)); }

static float textWidth(const char* s) { return ImGui::CalcTextSize(s, nullptr, true).x; }

// A framed item `w` wide with `label` after it.
static float labelledWidth(const char* label, float w)
{
    const float t = textWidth(label);
    return w + (t > 0.0f ? ImGui::GetStyle().ItemInnerSpacing.x + t : 0.0f);
}

// Both toolbar rows FLOW (hgrpaint::layout::Flow): an item that would cross
// the right edge starts a new line, and the groups that belong together
// (W, H, undo/redo, the shift arrows, Fit + Zoom) wrap as one.
void HgrSpriteEditor::renderTopBar()
{
    namespace pl = hgrpaint::layout;
    const ImGuiStyle& st = ImGui::GetStyle();
    const float sp = st.ItemSpacing.x;
    const float intW = em(90.0f);
    char pxText[24];
    std::snprintf(pxText, sizeof pxText, "(%d px)", wpx());

    pl::Flow geo;
    geo.keep(textWidth("W:") + sp + labelledWidth("bytes", intW) + sp + textWidth(pxText));
    geo.next(textWidth("W:"));
    ImGui::TextUnformatted("W:");
    geo.next(labelledWidth("bytes", intW));
    ImGui::SetNextItemWidth(intW);
    if (ImGui::InputInt("bytes", &wBytes_)) clampGeom();
    geo.next(textWidth(pxText));
    ImGui::TextDisabled("%s", pxText);
    geo.keep(textWidth("H:") + sp + labelledWidth("rows", intW));
    geo.next(textWidth("H:"));
    ImGui::TextUnformatted("H:");
    geo.next(labelledWidth("rows", intW));
    ImGui::SetNextItemWidth(intW);
    if (ImGui::InputInt("rows", &hRows_)) clampGeom();

    const char* undoLabel = ICON_FA_ROTATE_LEFT "##undo";
    const char* redoLabel = ICON_FA_ROTATE_RIGHT "##redo";
    geo.keep(buttonWidth(undoLabel) + sp + buttonWidth(redoLabel));
    geo.next(buttonWidth(undoLabel));
    if (ImGui::Button(undoLabel)) doUndo();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Undo (Ctrl+Z)");
    geo.next(buttonWidth(redoLabel));
    if (ImGui::Button(redoLabel)) doRedo();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Redo (Ctrl+Y)");

    // Transform row.
    const float lineW = ImGui::GetContentRegionAvail().x;
    pl::Flow row;
    const char* fhLabel  = ICON_FA_ARROWS_LEFT_RIGHT "##fh";
    const char* fvLabel  = ICON_FA_ARROWS_UP_DOWN "##fv";
    const char* rotLabel = ICON_FA_ROTATE "##rot";
    row.next(buttonWidth("Clear"));
    if (ImGui::Button("Clear")) transformClear();
    row.next(buttonWidth("Invert"));
    if (ImGui::Button("Invert")) transformInvert();
    row.next(buttonWidth(fhLabel));
    if (ImGui::Button(fhLabel)) transformFlipH();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Flip horizontally");
    row.next(buttonWidth(fvLabel));
    if (ImGui::Button(fvLabel)) transformFlipV();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Flip vertically");
    // Rotate swaps W and H, so the rotated height (old width in px) must fit.
    const bool rotOk = (wpx() <= kRows);
    row.next(buttonWidth(rotLabel));
    ImGui::BeginDisabled(!rotOk);
    if (ImGui::Button(rotLabel)) transformRotateCW();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip(rotOk ? "Rotate 90\xC2\xB0 clockwise (W and H swap)"
                                : "Too wide to rotate (rotated height would exceed 192 rows)");
    const float arrow = ImGui::GetFrameHeight();
    row.keep(4.0f * arrow + 3.0f * sp);
    row.next(arrow);
    if (ImGui::ArrowButton("##sl", ImGuiDir_Left))  transformShift(-1, 0);
    row.next(arrow);
    if (ImGui::ArrowButton("##sr", ImGuiDir_Right)) transformShift(1, 0);
    row.next(arrow);
    if (ImGui::ArrowButton("##su", ImGuiDir_Up))    transformShift(0, -1);
    row.next(arrow);
    if (ImGui::ArrowButton("##sd", ImGuiDir_Down))  transformShift(0, 1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shift sprite pixels");

    row.keep(pl::checkboxWidth("Grid"));
    row.next(pl::checkboxWidth("Grid"));
    ImGui::Checkbox("Grid", &showGrid_);
    // Zoom = the cell size in screen pixels. "Fit" (the default) recomputes it
    // every frame so the canvases fill the window; the slider still shows the
    // size in use, and moving it takes over from Fit. The slider narrows to
    // the room a line has rather than pushing its label past the edge.
    const float zoomW = std::max(em(40.0f),
        std::min(em(120.0f), lineW - buttonWidth("Fit") - sp
                             - st.ItemInnerSpacing.x - textWidth("Zoom")));
    const float fitZoomW = buttonWidth("Fit") + sp + labelledWidth("Zoom", zoomW);
    row.keep(fitZoomW);
    row.next(buttonWidth("Fit"));
    if (zoomFit_) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool fitClicked = ImGui::Button("Fit");
    if (zoomFit_) ImGui::PopStyleColor();
    if (fitClicked) { zoomFit_ = true; pinchAcc_ = 0.0f; }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Size the cells so both canvases fill the space available");
    row.next(labelledWidth("Zoom", zoomW));
    ImGui::SetNextItemWidth(zoomW);
    if (ImGui::SliderInt("Zoom", &zoom_, kZoomMin, kZoomMax, "%d", ImGuiSliderFlags_AlwaysClamp)) zoomFit_ = false;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Cell size in screen pixels (moving it turns Fit off)");
}

// Captions of the left bar's two swatch groups. They also size the bar
// (leftBarWidth), so a caption is never cut, whatever the UI scale.
const char* const kColourCaption  = "\xC3\x97""2 colour";
const char* const kPaletteCaption = "\xC3\x97""1 palette";
const char* const kColourTip =
    "Sprite colour at \xC3\x97""2 (magnify on).\n"
    "The whole shape takes this one colour: each lit pixel becomes a\n"
    "2-dot NTSC colour clock, so it reads as this hue instead of white.\n"
    "Unused at \xC3\x97""1, where the sprite is the mono shape and its\n"
    "colours are artifacts (see \xC3\x97""1 palette).";
const char* const kPaletteTip =
    "Palette bit (bit 7) of every sprite byte at \xC3\x97""1.\n"
    "Violet / Green = bit 7 off, Blue / Orange = bit 7 on: which pair\n"
    "of artifact colours the shape's isolated dots show.\n"
    "Unused at \xC3\x97""2, where the \xC3\x97""2 colour sets the bit.";

// Width of the left bar: its widest caption plus the child's padding.
static float leftBarWidth()
{
    const ImGuiStyle& st = ImGui::GetStyle();
    const float text = std::max({ ImGui::CalcTextSize("Tools").x,
                                  ImGui::CalcTextSize(kColourCaption).x,
                                  ImGui::CalcTextSize(kPaletteCaption).x,
                                  ImGui::GetFrameHeight() * 1.6f });
    return std::ceil(text + 2.0f * st.WindowPadding.x + 2.0f * st.ChildBorderSize);
}

// A caption that explains its group when hovered (also while it is greyed).
static void groupCaption(const char* caption, const char* tip, bool active)
{
    if (active) ImGui::TextUnformatted(caption);
    else        ImGui::TextDisabled("%s", caption);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
}

// Vertical tool bar down the left edge of the window: drawing tools stacked
// over the two colour levers — the ×2 sprite colour and the ×1 palette bit.
// Exactly one of the two is live at a time, following the ×2 (magnify) box.
void HgrSpriteEditor::renderLeftBar()
{
    const char* toolIcon[3] = { ICON_FA_PENCIL, ICON_FA_ERASER, ICON_FA_FILL_DRIP };
    const char* toolName[3] = { "Pencil (B)", "Eraser (E)", "Fill (G)" };
    ImGui::TextUnformatted("Tools");
    const float btnW = ImGui::GetContentRegionAvail().x;   // full-width toolbar buttons
    for (int i = 0; i < 3; ++i) {
        const bool sel = (static_cast<int>(tool) == i);
        if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(toolIcon[i], ImVec2(btnW, 0))) tool = static_cast<Tool>(i);
        if (sel) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", toolName[i]);
    }

    ImGui::Separator();

    // The sprite is MONOCHROME: a single chosen colour for the whole shape, and
    // it only reads as colour at ×2 (two adjacent ×1 dots make white — see the
    // colour view). So this group picks the sprite's one colour and is active
    // only in ×2 mode; the shape itself is drawn in black & white.
    groupCaption(kColourCaption, kColourTip, mag2_);
    ImGui::BeginDisabled(!mag2_);
    const float swW = ImGui::GetContentRegionAvail().x;    // full-width swatches
    const float swH = ImGui::GetFrameHeight();
    for (int i = 1; i < 6; ++i) {
        ImGui::PushID(2000 + i);
        const bool sel = (static_cast<int>(color_) == i);
        if (ImGui::ColorButton(kColorName[i], ImGui::ColorConvertU32ToFloat4(kSwatch[i]),
                               ImGuiColorEditFlags_NoTooltip, ImVec2(swW, swH)))
            color_ = static_cast<HgrColor>(i);
        if (sel) {
            ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddRect(mn, mx, IM_COL32(255,255,0,255), 0, 0, 2.0f);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(mag2_ ? "%s: the sprite's colour at \xC3\x97""2"
                                    : "%s: the sprite's colour at \xC3\x97""2\n"
                                      "(tick \xC3\x97""2 (magnify) to use it)",
                              kColorName[i]);
        ImGui::PopID();
    }
    ImGui::EndDisabled();

    // ×1 palette group (Woz's bit 7): the ONLY colour lever at ×1 — it flips the
    // whole sprite's artifact family Violet/Green ↔ Blue/Orange. Active in ×1.
    // Each swatch shows both hues of its pair.
    ImGui::Separator();
    groupCaption(kPaletteCaption, kPaletteTip, !mag2_);
    ImGui::BeginDisabled(mag2_);
    const float pgW = ImGui::GetContentRegionAvail().x;    // full-width group buttons
    const struct { const char* label; int hue, hue2; bool grp1; } kPg[2] = {
        { "Violet / Green", 2, 3, false },   // bit 7 = 0
        { "Blue / Orange",  4, 5, true  },   // bit 7 = 1
    };
    for (int i = 0; i < 2; ++i) {
        ImGui::PushID(3000 + i);
        const bool sel = (palGroup1_ == kPg[i].grp1);
        if (ImGui::ColorButton(kPg[i].label, ImGui::ColorConvertU32ToFloat4(kSwatch[kPg[i].hue]),
                               ImGuiColorEditFlags_NoTooltip, ImVec2(pgW, swH)))
            palGroup1_ = kPg[i].grp1;
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        // Second hue of the pair on the right half (dimmed with the group).
        ImGui::GetWindowDrawList()->AddRectFilled(
            ImVec2(std::floor((mn.x + mx.x) * 0.5f), mn.y), mx,
            ImGui::GetColorU32(ImGui::ColorConvertU32ToFloat4(kSwatch[kPg[i].hue2])),
            ImGui::GetStyle().FrameRounding, ImDrawFlags_RoundCornersRight);
        if (sel)
            ImGui::GetWindowDrawList()->AddRect(mn, mx, IM_COL32(255,255,0,255), 0, 0, 2.0f);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(mag2_ ? "%s  (bit 7 = %d) at \xC3\x97""1\n"
                                      "(untick \xC3\x97""2 (magnify) to use it)"
                                    : "%s  (bit 7 = %d) at \xC3\x97""1",
                              kPg[i].label, kPg[i].grp1 ? 1 : 0);
        ImGui::PopID();
    }
    ImGui::EndDisabled();
}

// Width of the placement pane's combo + sliders (150 px at the 14 px base
// font, growing with the UI scale like their labels do).
static float placeItemWidth() { return em(150.0f); }
// The DHGR target's colour swatches (18 x 16 px at the base font).
static ImVec2 dhgrSwatchSize() { return ImVec2(em(18.0f), em(16.0f)); }

// One id for the long and the short form of the Stamp button.
const char* const kStampLabel      = ICON_FA_STAMP " Stamp to page###stamp";
const char* const kStampLabelShort = ICON_FA_STAMP " Stamp###stamp";
const char* const kGrabLabel       = ICON_FA_EYE_DROPPER " Grab";

// The placement pane's width when it stands beside the canvases: its widest
// row, so nothing in it is cut.
static float placementWidth()
{
    const ImGuiStyle& st = ImGui::GetStyle();
    const float labelled = placeItemWidth() + st.ItemInnerSpacing.x +
                           std::max({ ImGui::CalcTextSize("Byte X").x,
                                      ImGui::CalcTextSize("Px X").x,
                                      ImGui::CalcTextSize("Row Y").x,
                                      ImGui::CalcTextSize("Page").x });
    const float buttons = buttonWidth(kStampLabel) + st.ItemSpacing.x + buttonWidth(kGrabLabel);
    const float swatches = 8.0f * dhgrSwatchSize().x + 7.0f * st.ItemSpacing.x;   // DHGR picker
    return std::ceil(std::max({ labelled, buttons, swatches }) + st.ScrollbarSize);
}

// A combo or slider in a pane `paneW` wide, its label after it as usual —
// the control narrowed to leave the label room when the pane is narrower
// than both, and the label on the line ABOVE the control when even a
// narrowed control (5 font sizes) would not leave it room. The ImGui id is
// `id` ("###..."), the same in both forms. Returns what `draw` returns.
template <class Draw>
static bool labelledControl(hgrpaint::layout::Flow& flow, const char* text, const char* id,
                            float paneW, Draw&& draw)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    const float want = placeItemWidth();
    const float labelW = textWidth(text);
    const float after = paneW - st.ItemInnerSpacing.x - labelW;
    const bool above = after < std::min(want, ImGui::GetFontSize() * 5.0f);
    const float ctrlW = above ? std::min(want, paneW) : std::min(want, after);
    flow.next(above ? std::max(ctrlW, labelW) : ctrlW + st.ItemInnerSpacing.x + labelW);
    ImGui::BeginGroup();
    if (above) ImGui::TextUnformatted(text);
    ImGui::SetNextItemWidth(ctrlW);
    const std::string label = above ? std::string(id) : std::string(text) + id;
    const bool changed = draw(label.c_str());
    ImGui::EndGroup();
    return changed;
}

// Placement on the live page (stamp position / magnify / stamp / grab):
// beside the canvases on a wide body, under them on a narrow one, where its
// items flow on as few lines as the width allows.
void HgrSpriteEditor::renderPlacementPanel(const std::vector<uint8_t>& memory)
{
    namespace pl = hgrpaint::layout;
    const float paneW = ImGui::GetContentRegionAvail().x;
    ImGui::TextUnformatted("Stamp position");
    pl::Flow flow;
    // DHGR target (hosts with an aux bank): the shape stamps as 16-colour fat
    // pixels on the DHGR page instead of HGR bytes.
    if (host && host->supportsDhgr()) {
        flow.next(pl::checkboxWidth("DHGR target"));
        ImGui::Checkbox("DHGR target", &dhgrTarget_);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Stamp/Grab/preview/export the shape as 140-px 16-colour\n"
                              "pixels on the DHGR page (aux+main pair). Only lit pixels\n"
                              "stamp (transparent background).");
        if (dhgrTarget_) {
            // 16-colour picker for the lit pixels: rows of 8 when they fit,
            // else as many as the pane takes.
            const ImVec2 sw = dhgrSwatchSize();
            const float sp = ImGui::GetStyle().ItemSpacing.x;
            const int perRow = std::clamp(static_cast<int>((paneW + sp) / (sw.x + sp)), 1, 8);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            for (int i = 0; i < 16; ++i) {
                if (i % perRow != 0) ImGui::SameLine();
                ImGui::PushID(500 + i);
                ImGui::PushStyleColor(ImGuiCol_Button, kDhgrSwatch[i]);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kDhgrSwatch[i]);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, kDhgrSwatch[i]);
                if (ImGui::Button("##dsw", sw)) dhgrColor_ = i;
                ImGui::PopStyleColor(3);
                if (i == dhgrColor_)
                    dl->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                IM_COL32(255, 220, 60, 255), 0, 0, 2.0f);
                ImGui::PopID();
            }
            flow = pl::Flow();   // the swatches end their lines
        }
    } else {
        dhgrTarget_ = false;
    }
    int pageIdx = page2_ ? 1 : 0;
    if (labelledControl(flow, "Page", "###page", paneW, [&](const char* l) {
            return ImGui::Combo(l, &pageIdx, dhgrTarget_
                                ? "DHGR1 (aux+main $2000)\0DHGR2 (aux+main $4000)\0"
                                : "HGR1 ($2000)\0HGR2 ($4000)\0"); }))
        page2_ = (pageIdx == 1);
    if (dhgrTarget_) {
        // DHGR stamps at colour-pixel granularity (no byte alignment).
        labelledControl(flow, "Px X", "###pxx", paneW, [&](const char* l) {
            return ImGui::SliderInt(l, &destPxX_, 0, hgrpaint::kDhgrWidth - 1,
                                    "%d", ImGuiSliderFlags_AlwaysClamp); });
    } else if (labelledControl(flow, "Byte X", "###bytex", paneW, [&](const char* l) {
                   return ImGui::SliderInt(l, &destByteCol_, 0,
                                           kByteCols - 1, "%d", ImGuiSliderFlags_AlwaysClamp); })) {
        clampGeom();
    }
    // ×2 colour is parity-locked: EVEN byte columns keep the chosen hue, ODD ones
    // flip it. We DON'T force even (advanced placement stays possible) — instead
    // the colour view reflects the live parity and an odd column is flagged.
    if (mag2_ && ImGui::IsItemHovered())
        ImGui::SetTooltip("\xC3\x97""2 colour is parity-locked: EVEN byte columns keep the\n"
                          "chosen hue; ODD columns flip Violet\xE2\x86\x94Green / Blue\xE2\x86\x94Orange.\n"
                          "The colour view reflects the current parity (honest).");
    if (mag2_ && !dhgrTarget_ && (destByteCol_ & 1)) {
        const char* odd = "odd \xE2\x86\x92 hue flipped";
        flow.next(textWidth(odd));
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), "%s", odd);
    }
    if (labelledControl(flow, "Row Y", "###rowy", paneW, [&](const char* l) {
            return ImGui::SliderInt(l, &destRow_, 0, kRows - 1, "%d", ImGuiSliderFlags_AlwaysClamp); }))
        clampGeom();
    if (!dhgrTarget_) {
        const char* magLabel = "\xC3\x97""2 (magnify)";
        flow.next(pl::checkboxWidth(magLabel));
        if (ImGui::Checkbox(magLabel, &mag2_)) clampGeom();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Double the sprite (each pixel \xE2\x86\x92 2\xC3\x97""2) when stamping / previewing");
    }
    flow.next(buttonWidth("Paste in Paint"));
    if (ImGui::Button("Paste in Paint")) sendToPaint_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Move the floating stamp in Paint before placing it");
    // "Stamp to page" shortens to "Stamp" in a pane too narrow for it.
    const char* stampLabel = buttonWidth(kStampLabel) <= paneW ? kStampLabel : kStampLabelShort;
    flow.keep(buttonWidth(stampLabel) + ImGui::GetStyle().ItemSpacing.x + buttonWidth(kGrabLabel));
    flow.next(buttonWidth(stampLabel));
    if (ImGui::Button(stampLabel)) {
        if (dhgrTarget_) stampToDhgrPage(memory);
        else             stampToPage(&memory);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(dhgrTarget_
            ? "Plot the lit shape pixels in the chosen colour onto the live\n"
              "DHGR page (transparent background, destructive)"
            : "Write the sprite bytes onto the live HGR page (destructive)");
    flow.next(buttonWidth(kGrabLabel));
    if (ImGui::Button(kGrabLabel)) {
        if (dhgrTarget_) grabFromDhgrPage(memory);
        else             grabFromPage(memory);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(dhgrTarget_
            ? "Shape = the non-black DHGR pixels of the W\xC3\x97H rectangle at\n"
              "Px X / Row Y; the sprite colour picks up the dominant hue"
            : "Copy the W\xC3\x97H rectangle at Byte X / Row Y from the live page\n"
              "into the canvas (inverse of Stamp \xE2\x80\x94 grab from screen, edit as sprite)");
}

// Files row under the canvases: Load / Save / PNG and the ca65 export. Each
// item wraps to the next line when it would not fit, so nothing is cut. (A
// Flow decides BEFORE the SameLine: SameLine-then-NewLine, the first form,
// left the line's content one spacing wider than its last item.)
void HgrSpriteEditor::renderFilesRow()
{
    const float rowW = ImGui::GetContentRegionAvail().x;
    hgrpaint::layout::Flow flow;
    flow.next(buttonWidth("Load"));
    if (ImGui::Button("Load")) openFileBrowser(FileAction::LoadSprite);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Load raw sprite bytes into the current W\xC3\x97H");
    flow.next(buttonWidth("Save"));
    if (ImGui::Button("Save")) openFileBrowser(FileAction::SaveSprite);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Save the raw sprite bytes (no header; reload with the same W\xC3\x97H)");
    flow.next(buttonWidth("PNG"));
    if (ImGui::Button("PNG"))  openFileBrowser(FileAction::SavePng);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Export the HGR colour view as a PNG");
    // ca65 export: label + Export ASM (round-trips through the dev-library parser).
    const float nameW = std::min(em(110.0f), rowW);
    flow.next(nameW);
    ImGui::SetNextItemWidth(nameW);
    ImGui::InputText("##asmname", asmName_, sizeof(asmName_));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("ca65 label for the ASM export (sanitized to [a-z0-9_])");
    const char* exportLabel = ICON_FA_FILE_EXPORT " Export ASM";
    flow.next(buttonWidth(exportLabel));
    if (ImGui::Button(exportLabel)) openFileBrowser(FileAction::ExportAsm);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Write the sprite as a ca65 .byte block\n"
                          "(the dev sprite library format \xE2\x80\x94 loadable back by POM1).\n"
                          "Follows the \xC3\x97""1/\xC3\x97""2 toggle: \xC3\x97""2 bakes the chosen\n"
                          "colour into the doubled colour-clock (4\xC3\x97 the bytes).");
    char frames[48];
    std::snprintf(frames, sizeof frames, "Frames %d/%d", current_+1, int(frames_.size()));
    flow.next(buttonWidth(frames));
    if (ImGui::Button(frames)) framesOpen_ = true;
    flow.next(buttonWidth("Tables..."));
    ImGui::BeginDisabled(dhgrTarget_);
    if (ImGui::Button("Tables...")) exportOpen_ = true;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("HGR masks and pre-shifted tables. Use Export ASM for DHGR.");
    // Regime indicator so Save/Export intent is unambiguous.
    char regime[48];
    if (mag2_)
        std::snprintf(regime, sizeof(regime), "\xE2\x86\x92 \xC3\x97""2 %s",
                      kColorName[static_cast<int>(color_)]);
    else
        std::snprintf(regime, sizeof(regime), "\xE2\x86\x92 \xC3\x97""1 %s",
                      palGroup1_ ? "Blue/Orange" : "Violet/Green");
    flow.next(ImGui::CalcTextSize(regime).x);
    ImGui::TextDisabled("%s", regime);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("What Save, PNG and Export ASM write: the \xC3\x97""1 shape with\n"
                          "this palette bit, or the \xC3\x97""2 doubled sprite in this colour.\n"
                          "With the DHGR target on, Export ASM writes the aux+main\n"
                          "tables in the DHGR colour instead.");
}

// The lit pixels of the sprite region as horizontal runs [x0, x1) per row, in
// row order — what the canvas draws (see renderCanvas for why).
void HgrSpriteEditor::litRuns(std::vector<LitRun>& out) const
{
    out.clear();
    const int W = wpx(), H = hRows_;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ) {
            if (!hgrpaint::pixelOn(scratch.data(), x, y)) { ++x; continue; }
            int end = x + 1;
            while (end < W && hgrpaint::pixelOn(scratch.data(), end, y)) ++end;
            out.push_back({x, end, y});
            x = end;
        }
}

void HgrSpriteEditor::renderCanvas()
{
    const int W = wpx(), H = hRows_;
    const float cell = static_cast<float>(zoom_);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 sz(W * cell, H * cell);
    ImGui::InvisibleButton("##hgrspritecanvas", sz,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hov = ImGui::IsItemHovered();

    // Pixels — strictly black & white (the shape). Colour is a whole-sprite
    // attribute shown in the colour view, not per pixel here.
    //
    // One black rect for the ground, then one white rect per horizontal RUN of
    // lit pixels — not a quad per pixel. A draw list is addressed with 16-bit
    // indices and the browser build's renderer (WebGL2) has no vertex offset,
    // so one window gets 65536 vertices, 16384 quads; the largest sprite is
    // 280 x 192 = 53 760 pixels. Runs alone do not bound it — a full-size
    // checkerboard is 140 x 192 = 26 880 of them — so past kCanvasQuadBudget
    // the shape is ONE textured quad (same pixels, nearest filtering). A host
    // with no textures (headless) draws the runs that fit.
    constexpr size_t kCanvasQuadBudget = 12000;   // 48 000 vertices; the grid, the
                                                  // tools and the rest keep 17 000
    dl->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), IM_COL32(0,0,0,255));
    litRuns(canvasRuns_);
    bool drawn = false;
    if (canvasRuns_.size() > kCanvasQuadBudget && host) {
        shapeRgba_.assign(static_cast<size_t>(W) * H, IM_COL32(0,0,0,255));
        for (const LitRun& r : canvasRuns_)
            std::fill(shapeRgba_.begin() + static_cast<size_t>(r.y) * W + r.x0,
                      shapeRgba_.begin() + static_cast<size_t>(r.y) * W + r.x1,
                      IM_COL32(255,255,255,255));
        shapeTex_ = host->uploadTexture(shapeTex_, shapeRgba_.data(), W, H, false);
        if (shapeTex_) {
            dl->AddImage(host->textureToImTexture(shapeTex_), p0,
                         ImVec2(p0.x + sz.x, p0.y + sz.y));
            drawn = true;
        }
    }
    if (!drawn) {
        const size_t n = std::min(canvasRuns_.size(), kCanvasQuadBudget);
        for (size_t i = 0; i < n; ++i) {
            const LitRun& r = canvasRuns_[i];
            dl->AddRectFilled(ImVec2(p0.x + r.x0 * cell, p0.y + r.y * cell),
                              ImVec2(p0.x + r.x1 * cell, p0.y + (r.y + 1) * cell),
                              IM_COL32(255,255,255,255));
        }
    }

    if (onion_ && current_ > 0) renderOnion(p0.x, p0.y, cell);

    // Grid: light every pixel, heavier on 7-pixel byte boundaries.
    if (showGrid_) {
        for (int x = 0; x <= W; ++x) {
            const bool major = (x % 7) == 0;
            const float gx = p0.x + x * cell;
            dl->AddLine(ImVec2(gx, p0.y), ImVec2(gx, p0.y + sz.y),
                        major ? IM_COL32(120,120,120,255) : IM_COL32(70,70,70,150),
                        major ? 2.0f : 1.0f);
        }
        for (int y = 0; y <= H; ++y) {
            const float gy = p0.y + y * cell;
            dl->AddLine(ImVec2(p0.x, gy), ImVec2(p0.x + sz.x, gy),
                        IM_COL32(70,70,70,150), 1.0f);
        }
    }
    dl->AddRect(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), IM_COL32(200,200,200,255));

    const auto& g = frames_[current_].geo;
    if (g.defined()) {
        if (g.w) dl->AddRect({p0.x+g.x*cell,p0.y+g.y*cell},
            {p0.x+(g.x+g.w)*cell,p0.y+(g.y+g.h)*cell}, IM_COL32(69,224,161,255), 0, 0, 2.f);
        const float ax = p0.x+g.px*cell, ay = p0.y+g.py*cell;
        dl->AddLine({ax-5,ay},{ax+5,ay},IM_COL32(255,131,75,255),2.f);
        dl->AddLine({ax,ay-5},{ax,ay+5},IM_COL32(255,131,75,255),2.f);
    }

    // Mouse.
    ImGuiIO& io = ImGui::GetIO();
    int cx = -1, cy = -1;
    if (hov) {
        cx = static_cast<int>((io.MousePos.x - p0.x) / cell);
        cy = static_cast<int>((io.MousePos.y - p0.y) / cell);
        if (cx >= 0 && cx < W && cy >= 0 && cy < H) {
            const ImVec2 a(p0.x + cx * cell, p0.y + cy * cell);
            dl->AddRect(a, ImVec2(a.x + cell, a.y + cell), IM_COL32(255,255,0,255), 0, 0, 2.0f);
        } else { cx = cy = -1; }
    }

    const bool L = io.MouseDown[0], R = io.MouseDown[1];
    if (tool == Tool::Fill) {
        // Shape is authored monochrome; the sprite's single colour is chosen
        // separately and applied at ×2 (see buildSpriteBytes / the colour view).
        if (hov && cx >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            floodFill(cx, cy, HgrColor::White);
        if (hov && cx >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            floodFill(cx, cy, HgrColor::Black);
    } else {
        if (!dragging && hov && cx >= 0 && (L || R)) {
            beginStroke();
            dragging = true;
            eraseDrag = R || (tool == Tool::Eraser);
            lastPx = lastPy = -1;
        }
        if (dragging && cx >= 0) {
            const HgrColor c = eraseDrag ? HgrColor::Black : HgrColor::White;
            if (lastPx < 0) { recordPlot(cx, cy, c); }
            else {
                int x0 = lastPx, y0 = lastPy, x1 = cx, y1 = cy;
                const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
                const int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
                int err = dx + dy;
                for (;;) {
                    recordPlot(x0, y0, c);
                    if (x0 == x1 && y0 == y1) break;
                    const int e2 = 2 * err;
                    if (e2 >= dy) { err += dy; x0 += sx; }
                    if (e2 <= dx) { err += dx; y0 += sy; }
                }
            }
            lastPx = cx; lastPy = cy;
        }
    }
    if (dragging && !L && !R) {
        commitStroke();
        dragging = false;
        lastPx = lastPy = -1;
    }
}

const char* const kShapeTitle      = "Black & white (shape)";
const char* const kShapeTitleShort = "Shape";

const char* HgrSpriteEditor::colourTitle(bool shortForm) const
{
    if (dhgrTarget_ && host) return shortForm ? "DHGR" : "Colour (DHGR)";
    if (shortForm) return mag2_ ? "Colour \xC3\x97""2" : "Colour";
    return mag2_ ? "Colour (\xC3\x97""2 NTSC)" : "Colour (NTSC)";
}

// A canvas title; its long form in a tooltip when the short one is shown.
static void canvasTitle(const char* shown, const char* full)
{
    ImGui::TextUnformatted(shown);
    if (std::strcmp(shown, full) != 0 && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", full);
}

// Read-only colour view: the sprite decoded through the real GEN2 NTSC pipeline
// (mono ×1 or single-colour ×2), shown at the same on-screen size as the B&W
// shape canvas so the two sit side by side and the colour bascules are legible.
void HgrSpriteEditor::renderColorCanvas()
{
    const int W = wpx(), H = hRows_;
    const float cell = static_cast<float>(zoom_);
    ImGui::BeginGroup();

    // DHGR target: preview the shape as fat 16-colour pixels through the real
    // DHGR pipeline. Rasterised at pixel 0 — and it has a placement parity
    // too: colour is the dot phase mod 4, a byte-column pair is 14 dots, so
    // the exported tables are right only at an even plane byte column.
    if (dhgrTarget_ && host) {
        canvasTitle(colourTitle(shortTitles_), colourTitle(false));
        std::vector<uint8_t> pair;
        buildDhgrPair(pair, 0);
        colorRgba_.assign(static_cast<size_t>(2 * hgrpaint::kHiresWidth)
                          * hgrpaint::kHiresHeight, 0);
        host->renderDhgrPage(pair.data(), pair.data() + hgrpaint::kHiresSize,
                             colorRgba_.data(), false);
        colorTex_ = host->uploadTexture(colorTex_, colorRgba_.data(),
                                        2 * hgrpaint::kHiresWidth,
                                        hgrpaint::kHiresHeight, false);
        // Crop to the sprite's dots (W px × 4 dots each) and show at the B&W
        // canvas footprint.
        const float u1 = std::min(1.0f, static_cast<float>(W * 4)
                                        / (2.0f * hgrpaint::kHiresWidth));
        const float v1 = static_cast<float>(H) / hgrpaint::kHiresHeight;
        ImGui::Image(host->textureToImTexture(colorTex_),
                     ImVec2(W * cell, H * cell), ImVec2(0, 0), ImVec2(u1, v1));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The shape as DHGR colour pixels (lit \xE2\x86\x92 the picked\n"
                              "colour) through the real DHGR pipeline.");
        ImGui::EndGroup();
        return;
    }

    canvasTitle(colourTitle(shortTitles_), colourTitle(false));
    if (host) {
        // Build the sprite's real bytes and stamp them into a blank page, then
        // decode through the host NTSC pipeline (identical to the live card).
        std::vector<uint8_t> bytes; int wB = 0, hR = 0;
        buildSpriteBytes(bytes, wB, hR);
        // Honest preview: stamp at the SAME column parity as the live Byte X
        // (byte col 0 when even, 1 when odd) so the NTSC decode shows the real
        // artifact hue — an odd Byte X flips Violet↔Green / Blue↔Orange exactly as
        // it will on the page, instead of the always-even (colour-perfect) lie.
        const int parityCol = destByteCol_ & 1;
        std::vector<uint8_t> pg(hgrpaint::kHiresSize, 0);
        stamp(bytes.data(), wB, hR, parityCol, 0,
              [&](int off, uint8_t v) { pg[off] = v; });
        host->renderHgrPage(pg.data(), colorRgba_.data(), false, false);
        colorTex_ = host->uploadTexture(colorTex_, colorRgba_.data(),
                                        hgrpaint::kHiresWidth, hgrpaint::kHiresHeight, false);
        // Crop the full-page texture to the sprite's decoded region (wB*7 × hR px)
        // starting at the parity column, and scale it to the B&W canvas footprint.
        const int px0 = parityCol * 7;
        const int pw = wB * 7, ph = hR;
        const ImVec2 uv0(static_cast<float>(px0) / hgrpaint::kHiresWidth, 0.0f);
        const ImVec2 uv1(std::min(1.0f, static_cast<float>(px0 + pw) / hgrpaint::kHiresWidth),
                         static_cast<float>(ph) / hgrpaint::kHiresHeight);
        ImGui::Image(host->textureToImTexture(colorTex_),
                     ImVec2(W * cell, H * cell), uv0, uv1);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                mag2_ ? "The ×2 sprite in its single colour (%s). Each source pixel\n"
                        "becomes a 2-dot NTSC colour clock: one dot of the pair lit +\n"
                        "the palette high bit pick the hue instead of solid white."
                      : "×1 decodes monochrome. Enable ×2 to colour the sprite —\n"
                        "two adjacent dots read white, so colour needs the doubled clock.",
                kColorName[static_cast<int>(color_)]);
    } else {
        ImGui::Dummy(ImVec2(W * cell, H * cell));
    }
    ImGui::EndGroup();
}

void HgrSpriteEditor::render(const std::vector<uint8_t>& memory,
                             const std::vector<uint8_t>* aux)
{
    auxMem_ = aux;
    if (destPxX_ >= hgrpaint::kDhgrWidth)
        destPxX_ = hgrpaint::kDhgrWidth - 1;
    clampGeom();
    handleShortcuts();

    renderTopBar();
    ImGui::Separator();

    const ImGuiStyle& st = ImGui::GetStyle();
    // The status line keeps its place at the foot of the window: every pane
    // stops above it (separator + one line of text).
    const float footH = ImGui::GetTextLineHeightWithSpacing() + st.ItemSpacing.y + 1.0f;

    // Vertical tool bar (drawing tools + colour swatches) down the left edge,
    // as wide as its widest caption — plus a scroll bar when it scrolled
    // last frame (a short window at a large UI scale), so no caption is cut.
    const float barW = leftBarWidth() + (leftBarScrolls_ ? st.ScrollbarSize : 0.0f);

    // The body's layout, decided from the widths (HgrSpriteLayout.h): WIDE =
    // the Stamp pane beside the canvases, NARROW = under them.
    layout::BodyMetrics m;
    m.font         = ImGui::GetFontSize();
    m.spacingX     = st.ItemSpacing.x;
    m.spacingY     = st.ItemSpacing.y;
    m.scrollbar    = st.ScrollbarSize;
    m.toolBarW     = barW;
    m.stampPaneW   = placementWidth();
    m.shapeTitleW  = textWidth(kShapeTitle);
    m.colourTitleW = textWidth(colourTitle(false));
    m.titleH       = ImGui::GetTextLineHeightWithSpacing();
    m.canvasGap    = em(16.0f);
    const float bodyW = ImGui::GetContentRegionAvail().x;
    shortTitles_ = layout::needShortTitles(m, bodyW, wpx());
    if (shortTitles_) {
        m.shapeTitleW  = textWidth(kShapeTitleShort);
        m.colourTitleW = textWidth(colourTitle(true));
    }

    ImGui::BeginChild("##hgrleftbar", ImVec2(barW, -footH), true);
    renderLeftBar();
    // Scrolls when its content (padding included) is taller than the child.
    leftBarScrolls_ = ImGui::GetCursorPosY() - st.ItemSpacing.y + st.WindowPadding.y
                      > ImGui::GetWindowHeight() + 0.5f;
    ImGui::EndChild();

    ImGui::SameLine();

    // Everything to the right of the tool bar. The canvas column: the
    // canvases, then (narrow) the Stamp pane, then the files row (and the dev
    // library, when the host has one). Wide: the Stamp pane on the right, as
    // wide as its widest row.
    ImGui::BeginChild("##hgrmain", ImVec2(0, -footH));

    // What sits under the canvases, measured last frame in the same layout;
    // a first guess before that.
    const float colH = ImGui::GetContentRegionAvail().y;
    const float belowWide = belowCanvasH_[1] > 0.0f
        ? belowCanvasH_[1] : ImGui::GetFrameHeightWithSpacing() + st.ItemSpacing.y + 1.0f;
    const float belowNarrow = belowCanvasH_[0] > 0.0f
        ? belowCanvasH_[0] : ImGui::GetFrameHeightWithSpacing() * 7.0f;
    const layout::BodyPlan plan = layout::planBody(m, bodyW, std::floor(colH),
                                                   belowWide, belowNarrow, wpx(), hRows_,
                                                   kZoomMin, kZoomMax, zoomFit_ ? 0 : zoom_);
    if (zoomFit_) zoom_ = plan.fit.cell;
    // Wide: the canvas pane fills the column's room (the files row at its
    // foot, as before). Narrow: it is as tall as the canvases, so the Stamp
    // pane sits right under them. Fit grows it past the room rather than
    // shrink the canvases below the minimum cell; the column then scrolls.
    const float paneH = std::max(ImGui::GetFrameHeight() * 3.0f,
                                 std::floor(plan.wide ? plan.fit.paneH
                                                      : std::min(plan.fit.paneH, plan.fit.needH)));

    ImGui::BeginChild("##hgrleftcol", ImVec2(plan.wide ? plan.columnW : 0.0f, 0));

    ImGui::BeginChild("##hgrcanvaspane", ImVec2(0, paneH), false,
                      ImGuiWindowFlags_HorizontalScrollbar);
    // Two-finger pinch over the canvases (host-supplied): the cell size
    // follows the gesture, the fraction of a pixel it cannot take yet carried
    // to the next frame; a smart magnify returns to Fit.
    if (host) {
        hgrpaint::IHgrPaintHost::Pinch pg;
        const ImVec2 wmin = ImGui::GetWindowPos();
        const ImVec2 wmax(wmin.x + ImGui::GetWindowSize().x, wmin.y + ImGui::GetWindowSize().y);
        if (host->takePinch(wmin, wmax, pg)) {
            if (pg.fit) {
                zoomFit_ = true;
                pinchAcc_ = 0.0f;
            } else {
                const float want = static_cast<float>(zoom_) * std::exp(pinchAcc_ + pg.logScale);
                const int z = std::clamp(static_cast<int>(std::lround(want)), kZoomMin, kZoomMax);
                pinchAcc_ = std::clamp(std::log(want / static_cast<float>(z)), -0.1f, 0.1f);
                zoom_ = z;
                zoomFit_ = false;
            }
        }
    }
    // Side by side, or one above the other when that gives the larger cell
    // (or the two titles would not fit next to each other).
    ImGui::BeginGroup();
    canvasTitle(shortTitles_ ? kShapeTitleShort : kShapeTitle, kShapeTitle);
    renderCanvas();
    ImGui::EndGroup();
    if (!plan.fit.stacked) ImGui::SameLine(0.0f, m.canvasGap);
    renderColorCanvas();
    ImGui::EndChild();

    const float belowY0 = ImGui::GetCursorPosY();
    if (!plan.wide) {
        ImGui::Separator();
        renderPlacementPanel(memory);
    }
    ImGui::Separator();
    renderFilesRow();

    // Built-in GEN2 HGR sprite library — only when the host serves one.
    if (hasDevSprites()) {
        ImGui::Separator();
        if (ImGui::CollapsingHeader("Dev sprite library", ImGuiTreeNodeFlags_DefaultOpen)) {
            const float libH = std::max(colH * 0.35f, ImGui::GetTextLineHeightWithSpacing() * 8.0f);
            ImGui::BeginChild("##hgrdevlib", ImVec2(0, libH));
            renderDevSprites();
            ImGui::EndChild();
        }
    }
    belowCanvasH_[plan.wide ? 1 : 0] = ImGui::GetCursorPosY() - belowY0;

    ImGui::EndChild();   // canvas column

    if (plan.wide) {
        ImGui::SameLine();
        ImGui::BeginChild("##hgrplacepane", ImVec2(0, 0));
        renderPlacementPanel(memory);
        ImGui::EndChild();
    }

    ImGui::EndChild();   // main

    renderStudio();
    renderFileBrowser();

    // A long status (a file path) is elided in the middle, never cut.
    ImGui::Separator();
    hgrpaint::layout::textFitted(status, ImGui::GetContentRegionAvail().x, false);
}

} // namespace hgrsprite

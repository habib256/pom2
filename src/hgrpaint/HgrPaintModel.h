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
// HGR paint model — the emulator-agnostic bit-plotting logic behind the HGR
// Paint editor. Pure (no GL / ImGui / emulator), so it unit-tests standalone
// (hgr_paint_plot_smoke) and ports verbatim to POM2.
//
// The HGR colour model is faithful: 7 pixels per byte share one high bit
// (palette select), so the six artifact colours obey column parity and the
// per-byte high-bit constraint. The Apple II non-linear row interleave + the
// 280×192 / 8 KB constants live here too — they are Apple II hardware facts,
// identical on any host, so the module carries its own copy rather than
// reaching into a host renderer for them.

#ifndef HGRPAINT_MODEL_H
#define HGRPAINT_MODEL_H

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace hgrpaint {

// Apple II HIRES geometry (host-independent).
constexpr int      kHiresWidth  = 280;
constexpr int      kHiresHeight = 192;
constexpr int      kHiresSize   = 0x2000;   // 8 KB page
constexpr uint16_t kHiresBase   = 0x2000;   // page 1 ($2000); page 2 = $4000

// Address of the first byte of HIRES scanline `y` (Apple II non-linear
// interleave), page 1 ($2000). Page 2 differs only by base, so the model works
// page-relative and adds the base at the call site.
uint16_t hgrRowAddress(int y);

// The six Apple II HGR artifact colours. Black/White are palette-agnostic;
// the four chromatic colours split by per-byte high bit (Violet/Green =
// palette 0, Blue/Orange = palette 1) and by column parity.
enum class HgrColor : uint8_t { Black = 0, White, Violet, Green, Blue, Orange };

/// A hue lights one dot of an even/odd pair; black and white are per dot.
inline bool isPairHue(HgrColor c) { return c != HgrColor::Black && c != HgrColor::White; }

// A copied region, stored as LOGICAL colours (not raw bytes) so paste
// re-snaps column parity correctly at any destination. Two colour spaces:
// HGR clips carry HgrColor per pixel; GR/DHGR clips carry a 16-colour
// index (`sixteen` = true; index 0 = black = transparent, mirroring the
// HGR Black-is-transparent convention). A 16-colour clip pastes into
// either 16-colour mode (the coordinates just rescale with the grid).
struct PaintClip {
    int w = 0, h = 0;
    bool sixteen = false;
    // True when the samples are BLOCK replicas: GR / DLGR copy one index per
    // canvas pixel but a block is 7 px wide and 4 rows tall, so any geometry
    // op has to work on the block grid (rotateClipCW's `blockMode`). DHGR
    // clips carry one sample per drawable pixel and must NOT. All three
    // modes are `sixteen`, so the flag cannot be derived from that, and the
    // clip outlives the mode that made it: taking `blockMode` from the
    // CURRENT mode ran the wrong branch on a clip copied in the other one
    // (bug hunt #17).
    bool blockMode = false;
    // A sprite carries a dot mask (non-black px) and one shared palette.
    // Moving by one dot changes artifact colours, never the mask geometry.
    int spritePalette = -1;
    std::vector<HgrColor> px;    // HGR logical colours (sixteen == false)
    std::vector<int8_t> idx;     // 16-colour indices  (sixteen == true)
};

// A function that renders an 8 KB HGR page (page-relative bytes) to a
// kHiresWidth×kHiresHeight RGBA buffer through the host's real NTSC pipeline —
// the same renderer the host screen uses. Used by fillRegion so flood
// connectivity matches what the eye sees. (POM1 wraps GraphicsCard.)
using RenderPageFn = std::function<void(const uint8_t* page8k, uint32_t* outRgba)>;

// Page-relative byte offset (0..0x1FFF) of logical pixel (x,y), x in 0..279,
// y in 0..191. Page-independent (page 1 and 2 share the layout, only the base
// differs).
int hgrByteOffset(int x, int y);

// Bit within the byte for column x (0 = leftmost pixel of the 7-pixel group).
int hgrBit(int x);

// Snap column x to a parity valid for colour c (chromatic colours only live
// on one parity of columns). Black/White are returned unchanged.
int snapColumn(int x, HgrColor c);

// Final page byte offset a plot of colour c at (x,y) would touch (after column
// snapping), or -1 if (x,y) is out of range.
int targetOffset(int x, int y, HgrColor c);

// Apply colour c at logical pixel (x,y) to an 8 KB page buffer. Returns the
// changed byte offset, or -1 if nothing changed / out of range. Setting a
// chromatic colour also flips the byte's shared high bit — the real NTSC
// behaviour that recolours the other pixels in the same byte.
int plotPage(uint8_t* page, int x, int y, HgrColor c);

// True if the logical pixel (x,y) is lit in the given 8 KB page buffer.
bool pixelOn(const uint8_t* page, int x, int y);

// Classify the artifact colour visible at logical pixel (x,y): Black if off,
// White if its same-byte horizontal neighbours fill it in, else the chromatic
// colour implied by the byte's high bit (palette) and the column parity.
HgrColor colorAt(const uint8_t* page, int x, int y);

// True if byte column `byteCol` (0..38) at row y starts a "palette seam": it and
// its right neighbour both have lit pixels but disagree on the shared high bit,
// the boundary where NTSC artifact-colour bleed occurs.
bool byteHasPaletteSeam(const uint8_t* page, int byteCol, int y);

// Flip only the shared high bit (palette) of byte column `byteCol` (0..39) at
// row y — recolours its 7 pixels without touching any pixel bit. msb: 0=clear,
// 1=set, else toggle. Returns the changed page offset, or -1 if unchanged / out
// of range.
int setBytePalette(uint8_t* page, int byteCol, int y, int msb);

// Flood-fill the connected region of equal *perceived* artifact colour at (x,y)
// and recolour it to c, mutating the 8 KB page in place. Returns the number of
// pixels in the filled region (0 if out of range). `render` paints the current
// page so connectivity follows what the eye SEES, not the raw pixel on/off bits:
// an HGR colour area is bit-dithered (a solid violet field is the byte pattern
// $55, so its odd columns are *off*), so a naive raw-bit flood leaks straight
// through every chromatic region via those off sub-pixels. Recolour = clear the
// whole region first, then stamp c's parity pattern, so an old colour's bits
// can't combine with the new ones into white (green $2A | violet $55 = $7F).
// `pattern` (optional) is the editor's MacPaint 8x8 fill pattern, sampled in
// PAGE coordinates: a pixel whose pattern bit is clear stays black instead of
// taking `c`, exactly like the pattern-gated brush (applyPlotPat). Default-
// constructed = solid, so existing callers are unchanged (bug hunt #11: the
// HGR fill was the one tool that ignored the pattern the panel offered).
int fillRegion(uint8_t* page, int x, int y, HgrColor c, const RenderPageFn& render,
               const std::function<bool(int, int)>& pattern = {});

// Rotate a selection clip 90 degrees clockwise, in place. `blockMode` says the
// clip is a lo-res (GR / DLGR) one stored at CANVAS-PIXEL resolution: one
// sample is a block 7 canvas px wide and 4 rows tall, so the rotation has to
// happen on the block grid and be re-expanded at the block pitch — swapping w
// and h in sample space turned every 7x4 block into a 4x7 one and paste's
// /7,/4 re-quantisation dropped a whole source column (bug hunt #11). HGR /
// DHGR clips carry one sample per drawable pixel and take the plain transpose:
// (x, y) -> (h-1-y, x), dims swapped.
void rotateClipCW(int& w, int& h, bool sixteen, bool blockMode,
                  std::vector<HgrColor>& px, std::vector<int8_t>& idx);

// ── Apple II lo-res (GR) block model ─────────────────────────────────────────
// GR is 40 columns × 48 block-rows of 16-colour blocks stored in the TEXT page
// ($0400 page 1 / $0800 page 2). Each text byte holds TWO vertically-stacked
// blocks: low nibble = upper block (even block-row), high nibble = lower block
// (odd block-row). Rows use the same DRAM-refresh interleave as text, NOT the
// HIRES one. The editor maps the 280×192 canvas to blocks (bx = px/7, by = py/4)
// so GR shares the canvas with HGR. Page-relative (base added at the call site).
constexpr int kGrCols = 40;
constexpr int kGrRows = 48;

// Page-relative byte offset of block (bx,by), or -1 if out of range.
int grBlockOffset(int bx, int by);

// Set block (bx,by) to colourIndex (0..15) in a lo-res page buffer. Returns the
// changed byte offset, or -1 if unchanged / out of range. Only the block's own
// nibble is touched; the other block sharing the byte is preserved.
int plotGrBlock(uint8_t* page, int bx, int by, int colorIndex);

// Colour index (0..15) of block (bx,by), or -1 if out of range.
int grBlockColorAt(const uint8_t* page, int bx, int by);

// True when page-relative text-page offset `off` (0..0x3FF) is a SCREEN HOLE:
// the last 8 bytes of each 128-byte group ($x78-$x7F / $xF8-$xFF), which the
// display never shows and peripheral firmware (SmartPort, mouse, 80-col) uses
// as per-slot scratch. Bulk editor operations must leave them untouched on a
// live machine; grBlockOffset never maps a visible block onto one.
inline bool grIsScreenHole(int off) { return (off & 0x7F) >= 0x78; }

// ── Apple IIe DHGR (double hi-res) block model ───────────────────────────────
// DHGR interleaves TWO 8 KB planes over the HIRES row layout: dot d (0..559) of
// a line lives in byte-column d/7 — EVEN byte-columns come from the AUX plane,
// ODD ones from MAIN — at bit d%7 (LSB = leftmost). Aligned groups of 4 dots
// form one of 140 colour pixels per line. The editor stores a page as one
// 16 KB "pair" buffer: aux plane first, then main (page-relative, both planes
// share the HIRES interleave), matching the A2FC file order.
//
// Colour model (block/aligned): nibble v = dot(4x)·1 + dot(4x+1)·2 +
// dot(4x+2)·4 + dot(4x+3)·8 displays as lo-res palette index rotl4(v, 1).
// Derived from MAME's DHGR decode (apple2video.cpp square-filter path — POM2's
// Apple2Display::renderDhgr port): every output dot of an aligned group decodes
// to rotl4(v, 1) regardless of its in-group phase. Pinned by the
// dhgr_paint_model test against the real renderDhgr.
constexpr int kDhgrWidth    = 140;               // colour pixels per line
constexpr int kDhgrPairSize = 2 * kHiresSize;    // aux 8 KB + main 8 KB

// nibble (bits in dot order) ↔ lo-res colour index (0..15).
inline int dhgrNibbleToColor(int v) { return ((v << 1) | (v >> 3)) & 0x0F; }
inline int dhgrColorToNibble(int c) { return ((c >> 1) | (c << 3)) & 0x0F; }

// Pair-buffer offsets (0..kDhgrPairSize) the 4-dot pixel (x,y) touches — one
// or two bytes (a group can straddle a byte-column boundary, crossing planes).
// Returns the count (1 or 2), or 0 if out of range.
int dhgrPixelOffsets(int x, int y, int outOff[2]);

// Set colour pixel (x,y) (x in 0..139) to colourIndex (0..15) in a 16 KB pair
// buffer. Returns the number of modifying byte writes (0 = already that
// colour), or -1 if out of range. Bit 7 of the touched bytes is preserved.
int plotDhgrPixel(uint8_t* pagePair, int x, int y, int colorIndex);

// Colour index (0..15) of pixel (x,y), or -1 if out of range.
int dhgrColorAt(const uint8_t* pagePair, int x, int y);

// ── Apple IIe double lo-res (DLGR) block model ───────────────────────────────
// DLGR interleaves TWO 1 KB text pages: display block column bx (0..79) —
// EVEN columns come from the AUX page, ODD from MAIN, at text column bx/2.
// The hardware displays the AUX nibble rotated left by one bit (MAME/POM2
// renderLoResDouble), so the model stores rotr4(colour) in aux nibbles and
// plain colour in main ones. A page is one 2 KB pair buffer [aux 1 KB]
// [main 1 KB] — same plane order as the DHGR pair / A2FC convention.
constexpr int kDlgrCols     = 80;       // block columns (rows = kGrRows)
constexpr int kDlgrPairSize = 0x800;    // aux 1 KB + main 1 KB

// Pair-buffer byte offset of block (bx,by), or -1 if out of range.
int dlgrBlockOffset(int bx, int by);

// Set block (bx,by) to colourIndex (0..15). Returns the changed pair offset,
// or -1 if unchanged / out of range. Aux nibbles store the pre-rotated value.
int plotDlgrBlock(uint8_t* pair, int bx, int by, int colorIndex);

// Colour index (0..15) of block (bx,by) as DISPLAYED, or -1 if out of range.
int dlgrBlockColorAt(const uint8_t* pair, int bx, int by);

// ── Page monitor: which page the machine scans ───────────────────────────
// Modes as the editor numbers them: 0 HGR, 1 GR, 2 DHGR, 3 DLGR, 4 TEXT.
struct VideoPage { int mode = 4; bool page2 = false; };

// The page on screen for these video switches. [B] Sather, Understanding the
// Apple IIe, Table 8.7 (p. 8-21): PAGE2 selects the scanned page only with
// 80STORE off — with it on, PAGE2 switches page 1 between main and aux RAM
// and page 1 stays on screen. The double modes need 80COL with AN3 low
// (DHIRES), on a //e. Mixed mode shows the graphics page (its last four text
// rows come from the text page of the same number).
VideoPage scannedVideoPage(bool text, bool hires, bool page2, bool col80,
                           bool an3Off, bool store80, bool iie);

/// Whether putting `page2` on the screen needs 80STORE switched off first.
/// [B] Sather, Understanding the Apple IIe, Table 8.7 (the rule above) and
/// Apple IIe Technical Reference, 80STORE ($C000 off / $C001 on; Memory.h's
/// table): with 80STORE on, PAGE2 switches page 1 between main and aux RAM
/// and page 1 stays on screen — in every mode, text, lo-res, hi-res, 80
/// columns and the double modes alike. So only a //e-class machine, only
/// with 80STORE on, and only for page 2; page 1 shows either way (the
/// editors' page rows leave 80STORE alone then).
inline bool pagePickNeeds80StoreOff(bool page2, bool store80, bool iie)
{
    return iie && store80 && page2;
}

/// Why a page an editor was asked to SHOW is no longer the one on screen —
/// the running program changed a switch behind it. The editors never fight
/// it (no switch re-applied behind the program's back); they say so and
/// offer to show the page again. `None` = it is on screen.
enum class ShownPageLoss : uint8_t {
    None = 0,
    Store80,   ///< page 2 wanted, 80STORE on again (a //e only): PAGE2 is a memory switch now
    Page,      ///< the other page of the same mode
    Mode,      ///< another mode altogether (TEXT / GR / HGR / the double modes)
    Columns,   ///< TEXT, but 40 columns where 80 were wanted, or the reverse
};

/// The live switches against the pick (`wantMode` as VideoPage numbers it;
/// `wantCol80` matters for TEXT only, on a //e). MIXED is not a loss: the
/// graphics page is still the one shown. 80STORE is reported first when it
/// alone would keep page 2 off the screen whatever PAGE2 says.
inline ShownPageLoss shownPageLoss(int wantMode, bool wantPage2, bool wantCol80,
                                   bool text, bool hires, bool page2, bool col80,
                                   bool an3Off, bool store80, bool iie)
{
    const VideoPage on = scannedVideoPage(text, hires, page2, col80, an3Off, store80, iie);
    if (on.mode != wantMode) return ShownPageLoss::Mode;
    if (on.page2 != wantPage2)
        return pagePickNeeds80StoreOff(wantPage2, store80, iie) ? ShownPageLoss::Store80
                                                                : ShownPageLoss::Page;
    if (wantMode == 4 && iie && col80 != wantCol80) return ShownPageLoss::Columns;
    return ShownPageLoss::None;
}

/// Whether every switch a pick of `wantMode` / `wantPage2` (`wantCol80` for
/// TEXT) writes already has its value — the set Pom2HgrPaintHost's
/// applyDisplayLocked writes: TEXT/GRAPHICS, MIXED off, 80STORE off when
/// page 2 needs it, PAGE2, LORES/HIRES (not for TEXT) and, on a //e, 80COL
/// and AN3 (DHIRES on for the double modes only). A pick that would write
/// nothing but the values already there changes nothing, so it must not
/// count as a change by hand (end an input recording, add a replay
/// barrier) — re-clicking the page on screen did (bug hunt round 6).
/// `an3Off` = DHIRES on ($C05E), as LiveVideo reports it.
inline bool pickAlreadyShown(int wantMode, bool wantPage2, bool wantCol80,
                             bool text, bool mixed, bool hires, bool page2, bool col80,
                             bool an3Off, bool store80, bool iie)
{
    const bool dbl = wantMode == 2 || wantMode == 3;
    if (text != (wantMode == 4) || mixed || page2 != wantPage2) return false;
    if (pagePickNeeds80StoreOff(wantPage2, store80, iie)) return false;
    if (wantMode != 4 && hires != (wantMode == 0 || wantMode == 2)) return false;
    if (iie && (col80 != (dbl || (wantMode == 4 && wantCol80)) || an3Off != dbl)) return false;
    return true;
}

/// Zooming a scrolled canvas about a point (the wheel under the mouse, a
/// pinch under the fingers): the scroll that keeps that point of the page
/// where it is when the scale goes `oldScale` -> `newScale`.
/// `anchorFromOrigin` = anchor - the page origin on screen (ImGui's cursor
/// screen position, which already has the scroll taken off); the origin is
/// at window + padding - scroll, so the new scroll is the old one plus the
/// growth of the distance. Without `+ scroll` (the Paint editor's formula
/// until 2026-12-02) every zoom of an already scrolled canvas jumped by
/// that scroll (bug hunt r5 paint 1).
inline float zoomAnchorScroll(float scroll, float anchorFromOrigin, float oldScale, float newScale)
{
    return anchorFromOrigin / oldScale * newScale - anchorFromOrigin + scroll;
}

/// The editors' opt-in "Keep this page on screen". OFF by default and never
/// saved: it changes how the running machine behaves (the program's own page
/// flips are overridden), so the user arms it deliberately each time. Armed,
/// it redoes the pick on a LOSS only — never a write while the page is shown
/// (and so never for 80STORE on a ][ / ][+, where shownPageLoss has no such
/// loss) — and only while the machine runs free (the host decides that:
/// not stopped, not in a rewind scrub, no input recording or playback).
/// Released at once by: unticking, the window closing, and any machine
/// restart — a reset, a profile switch (it resets), a session or snapshot
/// load, a rewind, Step Back / Run Back (MachineRestartEpoch.h counts them).
struct PageHold {
    bool armed = false;
    uint64_t restartsAtArm = 0;

    void arm(uint64_t restarts) { armed = true; restartsAtArm = restarts; }
    void release() { armed = false; }
    /// Once a frame, with the restart count now: true when it let go because
    /// the machine restarted since it was armed.
    bool releasedByRestart(uint64_t restarts)
    {
        if (!armed || restarts == restartsAtArm) return false;
        armed = false;
        return true;
    }
    /// Whether to redo the pick this frame.
    bool shouldAct(ShownPageLoss loss) const { return armed && loss != ShownPageLoss::None; }
};

// The hold's three steps, shared by the Paint and Text editors. `Host` is
// IHgrPaintHost (a template so a test can drive them with a fake host and
// no ImGui): machineRestarts(), holdOwner() / setHoldOwner() — ONE hold per
// host, the editor that armed it last owns it — and holdShownPage(), which
// re-reads the switches under the host's lock and writes only on a loss.
// `self` is the editor.
template <class Host>
void armPageHold(Host* host, PageHold& hold, const void* self)
{
    if (!host) return;
    hold.arm(host->machineRestarts());
    host->setHoldOwner(self);           // the other editor's hold lets go
}
template <class Host>
void releasePageHold(Host* host, PageHold& hold, const void* self)
{
    hold.release();
    if (host && host->holdOwner() == self) host->setHoldOwner(nullptr);
}
/// One frame of it. `loss` = shownPageLoss for the picked page this frame.
/// Returns the steady status to show while armed ("" when not), and puts a
/// one-time message in `released` when it let go by itself (the other
/// editor took the hold, the machine restarted). holdShownPage is called
/// ONLY on a loss: a shown page costs no write and no lock.
template <class Host>
std::string stepPageHold(Host* host, PageHold& hold, const void* self, ShownPageLoss loss,
                         int mode, bool page2, bool col80, std::string& released)
{
    if (!host || !hold.armed) return {};
    if (host->holdOwner() != self) {
        hold.release();
        released = "Keep on screen released: the other editor holds its page now";
        return {};
    }
    if (hold.releasedByRestart(host->machineRestarts())) {
        host->setHoldOwner(nullptr);
        released = "Keep on screen released: the machine was reset or jumped in time";
        return {};
    }
    if (hold.shouldAct(loss)) {
        std::string why;
        if (host->holdShownPage(mode, page2, col80, hold.restartsAtArm, why) == Host::HoldResult::Suspended)
            return "Hold paused: " + why;
    }
    return "Held on screen (overriding the program)";
}

} // namespace hgrpaint

#endif // HGRPAINT_MODEL_H

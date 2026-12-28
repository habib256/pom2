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
    // Colour 0 leaves the page as it is (a DHGR sprite's holes). A copied
    // selection replaces everything under it, its black included.
    bool seeThrough = false;
    std::vector<HgrColor> px;    // HGR logical colours (sixteen == false)
    // Bit 7 of the byte each px came from (readHgrClip), empty = not known. A
    // hue implies its own; white does not, and its fringes depend on it.
    std::vector<int8_t> pal;
    std::vector<int8_t> idx;     // 16-colour indices  (sixteen == true)
};

// Older hosts pass their HGR renderer here. Fill reads the page bits directly
// and never calls it: an empty one fills the same.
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
// White if a horizontal neighbour is lit too (across bytes as well), else the
// chromatic colour implied by the byte's high bit (palette) and the column parity.
HgrColor colorAt(const uint8_t* page, int x, int y);

// Copy the clip.w x clip.h dots at (x0,y0), all on the page, into clip.px and
// clip.pal.
void readHgrClip(const uint8_t* page, int x0, int y0, PaintClip& clip);

// Put an HGR clip back dot for dot at (x0,y0), what falls off the page left
// out: every dot under it is replaced, the unlit ones too. The dots keep
// their columns, so a hue pasted an odd distance away shows as the other hue
// of its pair (blue / orange, violet / green), as the byte copy of a paint
// program on the machine does. Bit 7 is shared by seven dots: a byte takes
// the one most of the clip's lit dots in it came with; a byte the clip lights
// nothing in takes the clip's when the clip covers it all, else keeps its own.
// `record` is told each byte changed, with its old value.
void placeHgrClip(uint8_t* page, const PaintClip& clip, int x0, int y0,
                  const std::function<void(int off, uint8_t old)>& record);

// The clip's mirrors and its clockwise quarter turn, whatever its mode: a
// GR / DLGR clip (its own flag, not the mode in use) turns by whole blocks.
// An HGR selection keeps its hues: a mirror or a turn puts hue dots on the
// other columns, where they would show the other hue, or white side by side,
// so they go back to columns of the parity the clip had them on. White dots
// stay where they land, and a sprite, a dot mask, moves nothing.
void flipClipH(PaintClip& clip);
void flipClipV(PaintClip& clip);
void turnClipCW(PaintClip& clip);

// True if byte column `byteCol` (0..38) at row y starts a "palette seam": it and
// its right neighbour both have lit pixels but disagree on the shared high bit,
// the boundary where NTSC artifact-colour bleed occurs.
bool byteHasPaletteSeam(const uint8_t* page, int byteCol, int y);

// Flip only the shared high bit (palette) of byte column `byteCol` (0..39) at
// row y — recolours its 7 pixels without touching any pixel bit. msb: 0=clear,
// 1=set, else toggle. Returns the changed page offset, or -1 if unchanged / out
// of range.
int setBytePalette(uint8_t* page, int byteCol, int y, int msb);

// Four-connected HGR memory fill. Adjacent lit dots are white. Matching
// isolated colour dots include their alternating gaps. Composite fringes
// never change membership. The renderer argument is not read (kept so the
// hosts' calls compile; an empty one gives the same fill).
// Returns the number of dots in the region, zero for invalid input.
// `pattern` (optional) is the editor's MacPaint 8x8 fill pattern, sampled in
// PAGE coordinates: a pixel whose pattern bit is clear stays black instead of
// taking `c`, exactly like the pattern-gated brush (applyPlotPat). Default-
// constructed = solid, so existing callers are unchanged (bug hunt #11: the
// HGR fill was the one tool that ignored the pattern the panel offered).
int fillRegion(uint8_t* page, int x, int y, HgrColor c, const RenderPageFn& render,
               const std::function<bool(int, int)>& pattern = {});

// ── Two-colour patterns (the brush, the shapes and Fill) ────────────────
// A pattern bit that is SET paints the primary colour, a CLEAR one the
// secondary colour, or nothing at all when the secondary is "none" (the
// page shows through). The secondary defaults to black, which is what a
// clear bit always painted before 2026-12-16, so the default output is
// unchanged byte for byte.
//
// WHY a white 25 % came out orange: a pattern is read per DOT for black
// and white, and the 25 % pattern's set bits ($88/$22, bit x = dot x & 7)
// all fall on ODD dots. A lone lit dot is not white on an HGR screen: it is
// the colour of its column — odd = green or orange, even = violet or blue,
// by the byte's bit 7 — and a white run needs two neighbouring dots lit.
// [B] Baudville, Blazing Paddles manual for the Apple II (1984), "Apple
// Hi-Res Color Primer" p. 26-27 (read from archive.org's OCR text of item
// BlazingPaddlesBaudvilleAppleII): "Odd numbered dots on a line may be
// either green or orange. Even numbered dots may be either purple or blue
// [...] When two or more adjacent dots on a line are lit, the colors blend
// to form whites or pastels." So that pattern can only ever light odd
// dots; shifted one dot (`shift`) it lights even ones: the blue (or
// violet) twin of the same 25 %.
//
// The CELL a pattern bit covers follows the two colours:
//   Dot  — black and white only: one bit per dot (as before).
//   Pair — a hue is involved: a hue lights one dot of an even/odd pair, so
//          one bit per pair (as before for a hue over black).
//   Byte — two hues of DIFFERENT groups (violet/green = bit 7 clear,
//          blue/orange = bit 7 set): a byte has one bit 7 for its seven
//          dots, so a pair-level mix would force one hue into the other
//          group and show a third colour (the "clashing" the Blazing
//          Paddles manual, p. 27, tells its users to dodge by "mixing the
//          colors in the opposite order"). POM2 dithers whole bytes there
//          instead: each byte takes one of the two hues, bit 7 included, so
//          both stay true whatever the order. Blazing Paddles' own MIX,
//          seen running (2026-12-16), never puts the two in one line: the
//          first colour on the even lines, the second on the odd ones — the
//          editor's "Rows" pattern, which with this rule gives the same
//          bytes (each line is one colour, so the byte cell never splits).
// White in a mix with a hue takes that hue's bit 7 in the bytes it writes,
// so the edges of its runs fringe toward the same group instead of the
// page's old one. Where cells of two hues of opposite columns meet (green
// then violet, or a byte seam), their dots can be neighbours, and two lit
// dots side by side blend toward white — the screen's own rule above. The
// mix does not light that pair: the SECONDARY's dot stays dark (the primary
// wins, the order the Blazing Paddles manual makes matter), so two hues
// never show a white sliver between them (hgrMixYields).
enum class MixCell : uint8_t { Dot, Pair, Byte };

struct HgrMix {
    HgrColor primary = HgrColor::White;
    HgrColor secondary = HgrColor::Black;
    bool secondaryNone = false;   ///< clear bits leave the page alone
    int shift = 0;                ///< pattern(cell + shift): the pattern moved this many cells LEFT
    /// Black and white read the pattern once a dot PAIR, as a hue does:
    /// "##.." runs instead of lone dots, so a white/black mix makes GREYS
    /// rather than violet/green stripes (the "Greys" box). A lone lit dot is
    /// a colour (above); a lit pair beside a dark pair has the period of two
    /// colour cycles, which the screen shows with little chroma. [B]
    /// Blazing Paddles manual p. 27: "What appears to be solid blue on the
    /// screen turns out to be alternating pixels of blue and black", and "over
    /// 200 hues can be obtained by using textured patterns". Seen
    /// running it (2026-12-16, POM2): its white and black textured hues are
    /// such paired runs, their phase moving two dots every other line.
    bool pairCells = false;
    /// 1..kShadeLevels: a FOUR-INK shade of the two colours (the "Rows"
    /// pattern textured, inspired by Blazing Paddles' textured hues): the
    /// primary on the even lines, the secondary on the odd ones, each line
    /// with its own texture of white or black dots (hgrShadeDot). The
    /// pattern and `pairCells` are not read then; `shift` moves the texture
    /// one colour pixel (two dots) right; "none" leaves the odd lines alone
    /// and gives the even ones the primary's own shade. 0 = no shade.
    int shade = 0;
};

// ── Four-ink shades (Blazing Paddles' "textured hues", 2026-12-16) ──────
// The rule was read off the program running in POM2, black-box only: six
// boxes per pair, all 72 colour choices (8 primaries alone + 64 ordered
// MIX pairs) dumped from $2000 — no code, no table of the program read.
// POM2 GENERATES each line from its own colour; DEV.md "Four-ink shades"
// states the rule in words and what it does not reproduce. Notation:
// a colour pixel is the dot pair (2X, 2X+1); green/orange light the odd dot,
// violet/blue the even one; the texture repeats every eight dots and four
// lines, anchored to the screen; h = (y >> 1) & 1.
//   Two hues — each line its own hue, Lightened (white on every other
//     colour pixel), Plain, or Darkened (black on every other pixel):
//     level 1 L/L, 2 L/P, 3 L/D, 4 P/D, 5 D/D, 6 D/D (even/odd lines);
//     a colour with ITSELF has black odd lines at levels 3 and 6.
//   Black with a hue — a ramp: both lines show only some of the hue's
//     dots (3/4, 3/8, 1/2, 1/4, 1/8, 1/16 of them, level 1 to 6).
//   White with a hue — the hue's line L, D or plain, the white line in
//     grey bars (two dots of four), or one colour pixel in four.
//   Black, white, or the two — greys of two-dot bars, or two dots of eight.
// Light to dark for the hues; for black and white levels 4-6 are 1-3 one
// dot to the right.
constexpr int kShadeLevels = 6;

/// Whether dot (x, y) is lit when `first` fills the even lines and `second`
/// the odd ones, at shade `level` (1..kShadeLevels; anything else: false).
/// x may be any integer (the texture repeats in eight dots).
bool hgrShadeDot(HgrColor first, HgrColor second, int level, int x, int y);

/// The bit 7 line y of that shade gives the bytes it lights: the line's hue
/// group, a black or white line its hue partner's, else -1 (the byte keeps
/// its own, as the white pen does). POM2 has one black and one white, not
/// Blazing Paddles' two tints of each.
int hgrShadeGroup(HgrColor first, HgrColor second, int y);

/// The ink of dot (x, y) for a mix with `shade` set: Black (unlit), the
/// line's hue on its own dot, or White (any other lit dot), and the bit 7
/// group to give a White dot's byte. False: an odd line under a "none"
/// secondary — leave the dot alone.
bool hgrShadeInk(const HgrMix& m, int x, int y, HgrColor& ink, int& whiteGroup);

/// 0 = violet/green (bit 7 clear), 1 = blue/orange (bit 7 set), -1 = black/white.
inline int hueGroup(HgrColor c)
{
    if (c == HgrColor::Violet || c == HgrColor::Green) return 0;
    if (c == HgrColor::Blue || c == HgrColor::Orange) return 1;
    return -1;
}

MixCell hgrMixCell(const HgrMix& m);

/// The colour the mix gives dot (x, y), `pattern` read once a cell with
/// the shift added (an empty pattern = solid). False: a clear bit over a
/// "none" secondary — leave the dot alone.
bool hgrMixAt(const HgrMix& m, const std::function<bool(int, int)>& pattern, int x, int y,
              HgrColor& out);

/// The bit 7 a White dot of this mix gives its byte: the hue partner's
/// group, or -1 (black or none: the byte keeps its own, as the white pen does).
int hgrMixWhiteGroup(const HgrMix& m);

/// True when dot (x, y) is lit by the mix's SECONDARY hue and a neighbour
/// is lit by the PRIMARY hue: the two would read white, so this dot stays
/// dark. False for anything else (black, white, the primary, an unlit dot).
bool hgrMixYields(const HgrMix& m, const std::function<bool(int, int)>& pattern, int x, int y);

/// Write colour c at dot (x, y) the way Fill does: no column snapping — a
/// hue lights the dot only on its own column parity (and sets the byte's
/// bit 7), and clears it on the other; white lights it (and sets bit 7 to
/// `whiteGroup` when that is 0 or 1); black clears it.
void hgrSetDot(uint8_t* page, int x, int y, HgrColor c, int whiteGroup = -1);

/// fillRegion with a two-colour mix: the same region, each of its dots
/// written with hgrSetDot in the colour hgrMixAt gives it (black where
/// hgrMixYields). fillRegion(c) is this with {c, Black}.
int fillRegionMix(uint8_t* page, int x, int y, const HgrMix& m, const RenderPageFn& render,
                  const std::function<bool(int, int)>& pattern);

/// The swatch of a mix: `rows` scanlines of 40 bytes (row-major), each
/// byte preset to `bit7` and every dot written as Fill would. `none`
/// (optional, rows x 280) marks the dots a "none" secondary leaves alone.
void hgrMixStrip(const HgrMix& m, const std::function<bool(int, int)>& pattern, uint8_t bit7,
                 int rows, std::vector<uint8_t>& bytes, std::vector<uint8_t>* none = nullptr);

// ── The pens as one value: a mix to remember and to give back ───────────
// The two colours, the pattern and its options, for the HGR palette
// (`sixteen` false: HgrColor values) or the 16 colours (true: indexes).
// The Paint editor keeps the last mixes painted with (the "Recent" row)
// and offers shades of the primary built from these.
struct PenMix {
    bool sixteen = false;
    int primary = 1, secondary = 0;   ///< HgrColor values, or 0..15
    int pattern = 0, shift = 0;
    bool none = false, greys = false;
    int shade = 0;   ///< HgrMix::shade (HGR, the Rows pattern); 0 = none
    bool operator==(const PenMix& o) const
    {
        return sixteen == o.sixteen && primary == o.primary && secondary == o.secondary &&
               pattern == o.pattern && shift == o.shift && none == o.none && greys == o.greys &&
               shade == o.shade;
    }
    bool operator!=(const PenMix& o) const { return !(*this == o); }
};

/// Put `p` at the front of `list`, dropping an equal entry and anything past
/// `cap`.
void rememberPenMix(std::vector<PenMix>& list, const PenMix& p, size_t cap);

/// One settings string: "s,p,q,pat,shift,none,greys" entries joined by ';',
/// with ",shade" added only to an entry that has one (so a list without
/// shades is written exactly as before 2026-12-16).
std::string formatPenMixes(const std::vector<PenMix>& list);
/// Its reverse. A malformed entry is skipped; values are clamped (HGR colours
/// 0..5, indexes 0..15, `patternCount` patterns, shift 0..1, shade
/// 0..kShadeLevels, none for the 16 colours); at most `cap`. Seven fields
/// (the older form) or eight.
std::vector<PenMix> parsePenMixes(const std::string& text, int patternCount, size_t cap);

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
// [B] Apple IIe Technical Note #3 (Nov. 1988), Table 2 "The Sixteen Colors"
// (text): magenta = $08 $11 $22 $44 (aux1, main1, aux2, main2), and so on; all
// 16 rows give rotl4(v, 1). Pinned by dhgr_paint_model against renderDhgr.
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

/// Why the page an editor edits is not the one on screen — the running
/// program shows another. Only the opt-in hold (PageHold) acts on it; the
/// Text editor says it in its top bar. `None` = it is on screen.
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

/// The video switches the "Keep this page on screen" hold may write, and
/// the ones a program reads back at $C018 (80STORE), $C01A-$C01D (TEXT,
/// MIXED, PAGE2, HIRES), $C01F (80COL) and $C07F (DHIRES) — ALTCHARSET and
/// the annunciators are never the hold's. `dhgr` = DHIRES on ($C05E),
/// LiveVideo's `an3Off`. A ][ / ][+ has no 80COL, DHIRES or 80STORE: they
/// stay false there.
struct DisplaySwitches {
    bool text = true, mixed = false, page2 = false, hires = false;
    bool col80 = false, dhgr = false, store80 = false;
};
inline bool sameSwitches(const DisplaySwitches& a, const DisplaySwitches& b)
{
    return a.text == b.text && a.mixed == b.mixed && a.page2 == b.page2 && a.hires == b.hires &&
           a.col80 == b.col80 && a.dhgr == b.dhgr && a.store80 == b.store80;
}

/// The switches that put page `mode` (VideoPage numbering; `col80` for
/// TEXT) on the screen, from `live`: TEXT/GRAPHICS, MIXED off, PAGE2,
/// LORES/HIRES (left alone for TEXT), 80STORE off only when page 2 needs it
/// (pagePickNeeds80StoreOff) and, on a //e, 80COL and DHIRES (on for the
/// double modes only). A switch the pick does not name keeps its value. The
/// host writes only the switches that differ from `live`, as a program
/// setting that mode would — no write of a value already there (POM2's Le
/// Chat Mauve model takes every AN3 and 80COL access to its mode FIFO:
/// Memory.cpp, SlotBus::broadcastVideoSwitch).
inline DisplaySwitches pickSwitches(int mode, bool page2, bool col80, const DisplaySwitches& live,
                                    bool iie)
{
    const bool dbl = mode == 2 || mode == 3;
    DisplaySwitches s = live;
    s.text = mode == 4;
    s.mixed = false;
    if (pagePickNeeds80StoreOff(page2, live.store80, iie)) s.store80 = false;
    s.page2 = page2;
    if (mode != 4) s.hires = mode == 0 || mode == 2;
    if (iie) { s.col80 = dbl || (mode == 4 && col80); s.dhgr = dbl; }
    return s;
}

/// What the program last set, kept while the hold overrides it — so that
/// letting go puts the PROGRAM's display back, not the editor's page and not
/// the screen as it was when the hold was armed (the program may have
/// changed mode meanwhile). The record starts at the hold's first write
/// (`beforeWrite`: the switches then are all the program's) and follows the
/// program: a switch that is no longer what the hold's last write left
/// there was written by the program since, and its value is the program's
/// (`fold`). The one write it cannot see is a program setting a switch to
/// the value the hold already put there — the latch does not move, and
/// nothing outside Memory sees the access; that switch then goes back to
/// the program's earlier value on release. A restart (a reset, a profile
/// switch, a session or snapshot load, a time jump) ends the record without
/// a write: the machine's state is then the restart's. After a //e reset
/// that is the text screen anyway: the RESET line clears every switch but
/// TEXT and MIXED ([B] Sather, Understanding the Apple IIe, p. 7-3, note 1
/// to Fig. 7.1), and the ROM's RESET handler sets LORES, page 1 and TEXT
/// ([C] //e Enhanced ROM $FA62 JSR $FB2F INIT: LDA $C056 / $C054 / $C051,
/// read off roms/apple2e.rom). One record per host, whichever editor
/// holds: the other editor taking the hold keeps it.
struct HeldDisplay {
    bool active = false;
    uint64_t restarts = 0;          ///< the host's restart count when the record began
    DisplaySwitches program;        ///< what the program last set
    DisplaySwitches left;           ///< what the hold's last write left

    void fold(const DisplaySwitches& live)
    {
        auto take = [](bool now, bool wrote, bool& prog) { if (now != wrote) prog = now; };
        take(live.text, left.text, program.text);
        take(live.mixed, left.mixed, program.mixed);
        take(live.page2, left.page2, program.page2);
        take(live.hires, left.hires, program.hires);
        take(live.col80, left.col80, program.col80);
        take(live.dhgr, left.dhgr, program.dhgr);
        take(live.store80, left.store80, program.store80);
    }
    /// Just before the hold writes, with the switches as they are.
    void beforeWrite(const DisplaySwitches& live, uint64_t restartsNow)
    {
        if (!active || restarts != restartsNow) {
            active = true;
            restarts = restartsNow;
            program = live;
        } else {
            fold(live);
        }
    }
    /// Just after, with the switches the write left.
    void afterWrite(const DisplaySwitches& live) { left = live; }
    /// The hold let go: true with `to` = the program's switches when some
    /// differ from `live`; false when there is nothing to put back (no
    /// record, a restart since it began, or the screen is the program's
    /// already). Ends the record either way.
    bool release(const DisplaySwitches& live, uint64_t restartsNow, DisplaySwitches& to)
    {
        if (!active) return false;
        active = false;
        if (restarts != restartsNow) return false;
        fold(live);
        to = program;
        return !sameSwitches(to, live);
    }
};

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

/// The editors' opt-in "Keep this page on screen" — the ONE way an editor
/// changes what the machine displays: picking a page in an editor edits it
/// and leaves the screen to the program (Grouik's report of 2026-12-22: a
/// pick used to write the switches, and the mode stayed on the screen of a
/// program that sets its mode once). OFF by default and never saved: it
/// changes how the running machine behaves (the program's own page flips are
/// overridden, and the program reads the held switches back), so the user
/// arms it deliberately each time. Armed, it puts the page on screen and
/// redoes that on a LOSS only — never a write while the page is shown (and
/// so never for 80STORE on a ][ / ][+, where shownPageLoss has no such
/// loss) — and only while the machine runs free (the host decides that:
/// not stopped, not in a rewind scrub, no input recording or playback).
/// Released by: unticking, the window closing or hidden, the other editor
/// arming its own, and any machine restart — a reset, a profile switch (it
/// resets), a session or snapshot load, a rewind, Step Back / Run Back
/// (MachineRestartEpoch.h counts them). Letting go puts back what the
/// program last set (HeldDisplay, the host's releaseShownPage), except
/// after a restart, which writes nothing.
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
// host, the editor that armed it last owns it — holdShownPage(), which
// re-reads the switches under the host's lock and writes only on a loss,
// and releaseShownPage(), which puts the program's display back.
// `self` is the editor.
template <class Host>
void armPageHold(Host* host, PageHold& hold, const void* self)
{
    if (!host) return;
    hold.arm(host->machineRestarts());
    host->setHoldOwner(self);           // the other editor's hold lets go
}
/// Unticked, or the window closed or hidden: the owner frees the host, which
/// puts back what the program last set. A hold the other editor took over
/// leaves the host alone (its record goes on with the new owner).
template <class Host>
void releasePageHold(Host* host, PageHold& hold, const void* self)
{
    hold.release();
    if (host && host->holdOwner() == self) {
        host->setHoldOwner(nullptr);
        host->releaseShownPage();
    }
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
        host->releaseShownPage();       // writes nothing: the restart's state stands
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

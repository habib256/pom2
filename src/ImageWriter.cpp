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

// ImageWriter — see ImageWriter.h for the port provenance, the deliberate
// deviations from greg-kennedy/ImageWriter, and the page encoding.

#include "ImageWriter.h"
#include "ImageWriterDmpForeign.h"

#include "ImageWriterRom.h"
#include "hgrpaint/HgrFont.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <system_error>

namespace pom2 {

namespace {

// [D] iw_charmaps.h:62-77 @ d0d70958 — paper sizes in PostScript points.
struct PaperDef { const char* name; int wPt; int hPt; };
constexpr PaperDef kPapers[] = {
    { "US Letter (8.5 x 11 in)",     612,  792 },
    { "US Legal (8.5 x 14 in)",      612, 1008 },
    { "ISO A4 (210 x 297 mm)",       595,  842 },
    { "ISO B5 (176 x 250 mm)",       499,  709 },
    { "Wide fanfold (14 x 11 in)",  1071,  792 },
    { "Ledger (11 x 17 in)",         792, 1224 },
    { "ISO A3 (297 x 420 mm)",       842, 1191 },
};
static_assert(sizeof(kPapers) / sizeof(kPapers[0]) ==
                  static_cast<size_t>(ImageWriter::PaperSize::Count),
              "kPapers must cover every PaperSize");

// Soft switch A. [B] ImageWriter II Technical Reference Table A-5 p. 139, A-8 = bit 7.
constexpr uint8_t kSwitchALfAfterCr      = 0x80;
// Bit 4 of switch A is A-5, "Soft select response" (manual, software-switch
// table: "A-5 | Soft select response | Enabled | Disabled | Disabled"), NOT
// the perforation skip — the reference read the skip off this bit and so did
// POM2. It gates DC1 / DC3 (softSelectByte, ImageWriter_LineBuffer.cpp).
// [B] TR Table A-5: its default is the D-setting (closed, "Disabled"), and
// A-7's ("CR,LF,FF") too, so both bits come up SET. A-7 open = "Only CR
// causes printing" (Table 6-1): LF and FF then "function only when used
// immediately following a carriage return character" (p. 35).
constexpr uint8_t kSwitchASoftSelectOff  = 0x10;
constexpr uint8_t kSwitchAPrintOnLfFf    = 0x40;

// Soft switch B. Perforation skip is B-3, and its polarity is *open = skip*:
// the same table reads "B-3 | Perforation skip | Skip (Z-setting) | No skip
// (D-setting) | Per SW 1-5", and Table 5-12 spells the two commands out —
// "ESC D CTRL-@ CTRL-D ... Perforation skip disabled / ESC Z CTRL-@ CTRL-D
// ... Perforation skip enabled". ESC Z *opens* (clears) the bit, so the skip
// is on while the bit is CLEAR.
constexpr uint8_t kSwitchBSlashZero      = 0x01;
constexpr uint8_t kSwitchBPerforationSkip= 0x04;
constexpr uint8_t kSwitchBEighthDataBit  = 0x20;
// [B] ImageWriter II Tech. Ref. p. 25 — "the printer skips over the last half
// inch (3 lines at 6 lines per inch) of a page and the top half inch of the
// following page". Half an inch, not the quarter POM2 used to leave.
constexpr double  kPerforationSkipIn     = 0.5;

// Ten ASCII positions the international charset switches (A-1..A-3) remap
// ([B] Technical Reference Fig. 2-2 p. 24, page image): # @ [ \ ] ` { | } ~.
constexpr uint8_t kIntlSlots[10] = {
    0x23, 0x40, 0x5b, 0x5c, 0x5d, 0x60, 0x7b, 0x7c, 0x7d, 0x7e
};

// [B] The same figure, order of Table 4-3 p. 43, in the CP437 code points the bundled
// 8x8 font is indexed by. Where CP437 has no glyph (O-slash, diaeresis) the
// closest ASCII stand-in is used — the alternative would be a blank cell.
constexpr uint8_t kIntlCharSets[8][10] = {
    { 0x23, 0x40, 0x5b, 0x5c, 0x5d, 0x60, 0x7b, 0x7c, 0x7d, 0x7e }, // USA
    { 0x9c, 0x15, 0xf8, 0x87, 0x82, 0x97, 0x85, 0x95, 0x8a, 0x8d }, // Italian
    { 0x23, 0x40, 0x92, 0x4f, 0x8f, 0x60, 0x91, 0x6f, 0x86, 0x7e }, // Danish
    { 0x9c, 0x40, 0x5b, 0x5c, 0x5d, 0x60, 0x7b, 0x7c, 0x7d, 0x7e }, // UK
    { 0x23, 0x15, 0x8e, 0x99, 0x9a, 0x60, 0x84, 0x94, 0x81, 0xe1 }, // German
    { 0x23, 0x40, 0x8e, 0x99, 0x8f, 0x60, 0x84, 0x94, 0x86, 0x7e }, // Swedish
    { 0x9c, 0x85, 0xf8, 0x87, 0x15, 0x60, 0x82, 0x97, 0x8a, 0x22 }, // French
    { 0x9c, 0x15, 0xad, 0xa5, 0xa8, 0x60, 0xf8, 0xa4, 0x87, 0x7e }, // Spanish
};

// ── Character ROM banks (src/ImageWriterRom.h) ──────────────────────────
//
// POM2 used to draw every glyph with the bundled 8x8 CP437 font, which meant
// NLQ was only a *speed* and proportional mode kept a fixed cell. These are
// the real ImageWriter faces, so the quality the guest asks for with `ESC a`
// now changes what lands on paper.
//
// `rows` and `rowPitch` come in pairs: draft/correspondence are 9 wires at
// 1/72 in, NLQ is 18 rows at 1/144 in. Both make a cell 1/8 in tall, which is
// why a mixed-quality line still sits on one baseline.
const IwRomBank kBankStdFixed { iwrom::kIw2StdFixed,  iwrom::kIw2StdFixedOverrides,
                              iwrom::kIw2StdFixedOverridesCount,  9, 1.0 / 72.0,  false,
                              iwrom::kIw2StdFixedMouse };
const IwRomBank kBankStdProp  { iwrom::kIw2StdProp,   iwrom::kIw2StdPropOverrides,
                              iwrom::kIw2StdPropOverridesCount,   9, 1.0 / 72.0,  true  };
const IwRomBank kBankDraft    { iwrom::kIw2Draft,     iwrom::kIw2DraftOverrides,
                              iwrom::kIw2DraftOverridesCount,     9, 1.0 / 72.0,  false,
                              iwrom::kIw2DraftMouse };
const IwRomBank kBankNlqFixed { iwrom::kIw2NlqFixed,  iwrom::kIw2NlqFixedOverrides,
                              iwrom::kIw2NlqFixedOverridesCount, 18, 1.0 / 144.0, false,
                              iwrom::kIw2NlqFixedMouse };
const IwRomBank kBankNlqProp  { iwrom::kIw2NlqProp,   iwrom::kIw2NlqPropOverrides,
                              iwrom::kIw2NlqPropOverridesCount,  18, 1.0 / 144.0, true  };
const IwRomBank kBankIw1Fixed { iwrom::kIw1Fixed,     iwrom::kIw1FixedOverrides,
                              iwrom::kIw1FixedOverridesCount,     9, 1.0 / 72.0,  false };
const IwRomBank kBankIw1Prop  { iwrom::kIw1Prop,      iwrom::kIw1PropOverrides,
                              iwrom::kIw1PropOverridesCount,      9, 1.0 / 72.0,  true  };
const IwRomBank kBankDmpFixed { iwrom::kDmpFixed,     iwrom::kDmpFixedForeign,
                              std::size(iwrom::kDmpFixedForeign), 9, 1.0 / 72.0,  false };
const IwRomBank kBankDmpProp  { iwrom::kDmpProp,      iwrom::kDmpPropForeign,
                              std::size(iwrom::kDmpPropForeign),  9, 1.0 / 72.0,  true  };
// The 8510A and the NEC: the same American face; [F] their own foreign letters.
const IwRomBank kBankProFixed { iwrom::kDmpFixed,     nullptr, 0, 9, 1.0 / 72.0, false };
const IwRomBank kBankProProp  { iwrom::kDmpProp,      nullptr, 0, 9, 1.0 / 72.0, true  };
// Epson FX-80 Roman: 12 columns x 9 wires, like the C. Itoh draft cell. The
// FX-80's proportional mode derives width at render time rather than from a
// second bitmap, so there is one bank and `stdProp` points at it too.
const IwRomBank kBankEpson    { iwrom::kEpsonFx,      nullptr, 0, 9, 1.0 / 72.0, false };

// ── Per-model ESC codes with no hardware behind them ────────────────────
//
// Dropped with their ESC, and nothing more: what follows prints. [B] DMP manual
// p. 34 (page image) "If the first character after an ESCAPE character is not a
// legitimate control code identifier, both it and the ESCAPE character will be
// ignored by the printer"; the ImageWriter manual (text) and TR p. 6 the same.
// [C] The ImageWriter II's ROM too: 0x368B is a bare RET. So `ESC K 2` prints
// a 2 on these heads. POM2 swallowed the parameters until 2026-12-25.
//
//   w W   half-height              x y z  super/subscript
//   m M   font select (= ESC a 0 / ESC a 2)        & MouseText enable
//   a     font (quality) select    K      colour select
constexpr uint8_t kIw1Ignored[] = {
    0x77, 0x57, 0x78, 0x79, 0x7A, 0x6D, 0x4D, 0x26, 0x61, 0x4B,
    // [C] Its ROM (8510B-APL.bin, SHA-1 1602786a), table $06BF-$075D: nor these,
    // and the default ($069B) is a bare RET; its manual lists none either ([B]).
    0x48, 0x68, 0x43, 0x55, 0x74, 0x3D, 0x40, 0x3F, 0x6B, 0x2E,
};
// The DMP drops all of the above plus its own absences (Appendix B):
//   e  13.4 cpi semicondensed is not one of its seven pitches
//   s  proportional spacing is spelled ESC 1..6 on this head
//   c  it resets only via the INPUT.PRIME line, never in software
//   g  it has ESC G / ESC V only
//   u  its tabbing is ESC ( / ESC ) / ESC 0 only
constexpr uint8_t kDmpIgnored[] = {
    0x77, 0x57, 0x78, 0x79, 0x7A, 0x6D, 0x4D, 0x26, 0x61, 0x4B,
    0x65, 0x73, 0x63, 0x67, 0x75,
};

// [B] 8510A manual (Nov 1982) § 13 pp. 46-53 (page images) and NEC PC-8023A-C
// Apple supplement § 5 pp. 40-43 (text): their whole command lists, without any of
// these ImageWriter letters (& selects letters POM2 has not; G stays an alias of S).
// [F] What the two do with an unknown one: the DMP's rule. [C] Three relatives by
// the same maker do that: the ImageWriter I, 8510S ($175A), 8510SR ($1225). Settled by: either ROM.
constexpr uint8_t kProwriterIgnored[] = {
    0x6E, 0x65, 0x71, 0x70, 0x77, 0x57, 0x78, 0x79, 0x7A, 0x6D, 0x4D, 0x61,
    0x4B, 0x63, 0x67, 0x75, 0x73, 0x6C, 0x44, 0x5A, 0x48, 0x76, 0x43, 0x55,
    0x68, 0x74, 0x6B, 0x3D, 0x3F, 0x40, 0x4F, 0x6F, 0x2D, 0x2B, 0x49, 0x27,
    0x2A, 0x2E, 0x26,
};

// ── The heads ───────────────────────────────────────────────────────────
//
// Sources: Apple ImageWriter II Technical Reference; ImageWriter I User's
// Manual Part I (single 120 cps face, Elite power-on default, App. E); Apple
// DMP Reference (rebadged C. Itoh 8510, Pica power-on, App. B command list).
// Cross-checked against mikedaley/web-a2e's `imagewriter-i.js` / `apple-dmp.js`.
// [B] Ten lines a second at 6 lpi on the four older heads: DMP manual App. E p.
// 99 (page image) "Line Feed Speed: Maximum 10 per second at 6 lines per inch",
// ImageWriter manual Part I App. E p. 101 the same; 8510A manual (Nov 1982)
// and NEC PC-8023A-C manual p. 2 "100 ms max. (at 1/6"-line-feed)" (text).
constexpr double kLf10 = 10.0 / 6.0;
const IwModelProfile kModels[static_cast<size_t>(IwModel::Count)] = {
    // ImageWriter II — the superset.
    { "ImageWriter II", /*colour*/ true, /*tiers*/ true,
      &kBankStdFixed, &kBankStdProp, &kBankDraft, &kBankNlqFixed, &kBankNlqProp,
      // 250 cps draft and 45 NLQ, Apple's published figures ([B] OM Table
      // C-1 p. 84); correspondence's 180 is kCorrespondenceCps (byteCost
      // picks the face that fires).
      12.0, 2, 96, 250.0, 45.0, IwLineage::CItoh, 0, nullptr, 0 },
    // ImageWriter I — mono, one face, powers up at Elite 12 cpi.
    { "ImageWriter I", false, false,
      &kBankIw1Fixed, &kBankIw1Prop, nullptr, nullptr, nullptr,
      12.0, 2, 96, 120.0, 120.0, IwLineage::CItoh, 0,
      kIw1Ignored, sizeof(kIw1Ignored) / sizeof(kIw1Ignored[0]), kLf10 },
    // Apple DMP — mono, one face, powers up at Pica 10 cpi.
    { "Apple DMP", false, false,
      &kBankDmpFixed, &kBankDmpProp, nullptr, nullptr, nullptr,
      10.0, 1, 80, 120.0, 120.0, IwLineage::CItoh, 0,
      kDmpIgnored, sizeof(kDmpIgnored) / sizeof(kDmpIgnored[0]), kLf10 },
    // Epson FX-80 — ESC/P. Pica 10 cpi at power-on, 160 cps draft
    // (FX-80 User's Manual App. A), mono. `escP` routes it to the other
    // parser; the ignored-command list is unused for it, since ESC/P has its
    // own dispatch and its own idea of what is unknown.
    { "Epson FX-80", false, false,
      &kBankEpson, &kBankEpson, nullptr, nullptr, nullptr,
      10.0, 1, 80, 160.0, 160.0, IwLineage::EscP, kEscPFX80, nullptr, 0 },
    // 8510A and NEC share the DMP faces. Their manuals specify ESC S
    // for graphics. Keep ESC G as a compatibility alias.
    { "C. Itoh Prowriter 8510A", false, false,
      &kBankProFixed, &kBankProProp, nullptr, nullptr, nullptr,
      10.0, 1, 80, 120.0, 120.0, IwLineage::CItoh, 0,
      kProwriterIgnored, sizeof(kProwriterIgnored), kLf10 },
    // [B] NEC PC-8023A-C User's Manual §§1, 13: 100 cps, four pitches.
    { "NEC PC-8023A", false, false,
      &kBankProFixed, &kBankProProp, nullptr, nullptr, nullptr,
      10.0, 1, 80, 100.0, 100.0, IwLineage::CItoh, 0,
      kProwriterIgnored, sizeof(kProwriterIgnored), kLf10 },
    // Epson MX-80 Type II, without Graftrax ([B] its Operation Manual pp.
    // 56-57, page images): ESC K / L graphics; what it lacks is in headLacks
    // (ImageWriter_EscP.cpp). 80 cps, Pica.
    { "Epson MX-80 Type II", false, false,
      &kBankEpson, &kBankEpson, nullptr, nullptr, nullptr,
      10.0, 1, 80, 80.0, 80.0, IwLineage::EscP,
      kEscPSkipPerf, nullptr, 0 },
    // Epson MX-80 Graftrax-Plus — italics, scripts, double-strike, ESC 3; no
    // Elite, ESC Y / Z, ESC * or proportional ([B] FX-80 User's Manual, 1983,
    // pp. 277-278 Table G-1, page images).
    { "Epson MX-80 Graftrax+", false, false,
      &kBankEpson, &kBankEpson, nullptr, nullptr, nullptr,
      10.0, 1, 80, 80.0, 80.0, IwLineage::EscP,
      kEscPItalics | kEscPScripts | kEscPSkipPerf,
      nullptr, 0 },
    // Epson RX-80 (1983) — the FX-80's cheaper sibling, 100 cps: no ESC p, and
    // no ESC ! ([B] page images: Epson RX manual P8394006-0 p. H-1 lists none;
    // FX manual vol. 2 p. 287, FX only). Neither has user-defined characters.
    { "Epson RX-80", false, false,
      &kBankEpson, &kBankEpson, nullptr, nullptr, nullptr,
      10.0, 1, 80, 100.0, 100.0, IwLineage::EscP,
      kEscPFX80 & ~(kEscPProportional | kEscPMasterSelect), nullptr, 0 },
    // Apple LaserWriter, Diablo 630 emulation mode. A page printer pretending
    // to be a daisywheel, which is what its back-panel switch offered so
    // software that could not speak PostScript could still print text.
    //
    // 10 cpi is the 630's Courier pitch and what the LaserWriter's emulation
    // came up in; 12 cpi is a switch away (ESC US). The carriage rate is the
    // SERIAL LINE, not a mechanism: this machine is fed at 9600 baud over an
    // SSC, which is ~960 char/s, and the page itself lands at 8 ppm however
    // fast the bytes arrive. Quoting the line rate is what makes the pacing
    // feel right — there is no head to move.
    //
    // The face is the correspondence bank, and that is a SUBSTITUTE: a real
    // LaserWriter set Courier from its own font ROM, which POM2 has no dump
    // of. Same honesty as the CP437 fallback the ROM banks replaced — the
    // shape of the page (pitch, margins, motion) is right, the letterforms
    // are borrowed.
    { "LaserWriter (Diablo 630)", false, false,
      &kBankStdFixed, &kBankStdProp, nullptr, nullptr, nullptr,
      10.0, 1, 80, 960.0, 960.0, IwLineage::Diablo, 0, nullptr, 0 },
    // Apple LaserWriter, PostScript mode. The pacing figure is the serial
    // line again, and the pitch only matters for the fallback described in
    // IwModel::LaserWriterPostScript — a page that renders never touches
    // either, because the interpreter decides where every mark goes.
    { "LaserWriter (PostScript)", false, false,
      &kBankStdFixed, &kBankStdProp, nullptr, nullptr, nullptr,
      10.0, 1, 80, 960.0, 960.0, IwLineage::PostScript, 0, nullptr, 0 },
};

/// POM2's soft-switch A charset index → the ROM's locale enum. The order of
/// `kIntlCharSets` above is the reference's, not the ROM's, so this table is
/// the join between them.
constexpr iwrom::IwLocale kCharsetToLocale[8] = {
    iwrom::IwLocale::US, iwrom::IwLocale::IT, iwrom::IwLocale::DK,
    iwrom::IwLocale::UK, iwrom::IwLocale::DE, iwrom::IwLocale::SE,
    iwrom::IwLocale::FR, iwrom::IwLocale::ES,
};

// ESC K n → ribbon band. [B] TR Table 8-6 p. 123 (= [D] imagewriter.cpp:935-949
// @ d0d70958): 0 black, 1 yellow, 2 magenta, 3 cyan, 4 orange, 5 green, 6 purple.
constexpr uint8_t kRibbonBand[7] = { 7, 4, 1, 2, 5, 6, 3 };

const char* bandName(uint8_t band)
{
    switch (band & 7) {
        case 0: return "none";
        case 1: return "magenta";
        case 2: return "cyan";
        case 3: return "purple";
        case 4: return "yellow";
        case 5: return "orange";
        case 6: return "green";
        default: return "black";
    }
}

// Multi-byte ImageWriter parameters arrive as ASCII digit strings.
inline int paramDigit(uint8_t p)
{
    // Anything that is not an ASCII digit reads as 0: one corrupted byte
    // inside an ESC G/S/C count used to go negative, and the uint32_t cast
    // in setupBitImage turned that into ~4 G bytes of "graphics data" that
    // wedged the parser for the rest of the session.
    p &= 0x7F;   // ESC V/U unmask bit 7 before their count digits arrive
    return (p >= '0' && p <= '9') ? static_cast<int>(p) - '0' : 0;
}

// ─── Mechanism speed ────────────────────────────────────────────────────
// [B] ImageWriter II Owner's Manual (Apple, 1985) Table C-1 p. 84, read on
// the page image: "Draft max 250 cps @ 10 cpi", "Correspondence max 180 cps
// @ 10 cpi", "NLQ max 45 cps @ 10 cpi", "Line Feed Speed: Max. 24 lps @ 6
// lpi" — the TR's Appendix D p. 184 repeats the last; [B] Apple, Technical
// Procedures ImageWriter II, Basics 1.2 (rev. Aug 87), "Changed Features":
// "Feeds paper at 4.0 inches per second" (the ImageWriter: 1.67, kLf10). So the
// carriage crosses cps/10 inches per second and paper moves 24/6 = 4 in/s.
// [F] Graphics passes at half that rate (taken
// as unidirectional) and the 0.02 s draft CR are estimates. Settled by:
// timing an `ESC G 0576` line and a CR on a real ImageWriter II.
constexpr double kQuotedCpi = 10.0;
constexpr double kCorrespondenceCps = 180.0;   // ImageWriter II, same table
// The most paper motion one unit is charged for after it ran (advance): far
// past any command's (ESC f 255 lines at 255/72 in is about 900 in, 225 s),
// only a bound on the arithmetic.
constexpr double kMaxMotionSeconds = 3600.0;
/// The dearest unit the cost model may ask for. `ESC H 9999` + FF on the
/// longest paper is ~17 s of honest transport; anything past this is a cost
/// model mistake, and a unit that could never be afforded would wedge the
/// printer and the guest waiting on its BUSY line.
constexpr double kMaxUnitSeconds = 60.0;

/// Bit-image horizontal density (dots per inch) per pitch index.
/// 0-7 = ImageWriter II pitches (8 pins/column, 72 dpi vertical; [B] Table 8-2 p. 106),
/// 8-15 = ImageWriter LQ (24 pins/column over three bytes, 216 dpi; [B] LQ User's
/// Guide 030-3068-B Table C-1 p. 185, page image: 144-272 and 320; 288 is [D] @ d0d70958).
/// SIXTEEN entries: `printRes_` reaches 8-15 on the LQ pitches, and the
/// status line used to index a truncated 8-entry copy with `printRes_ & 7`,
/// reporting 72 dpi for a 144 dpi pass.
constexpr uint16_t kBitImageHorizDpi[16] = {
    72, 80, 96, 107, 120, 136, 144, 160,
    144, 160, 192, 216, 240, 272, 288, 320
};

} // namespace

const char* ImageWriter::paperSizeName(PaperSize s)
{
    const auto i = static_cast<size_t>(s);
    return i < static_cast<size_t>(PaperSize::Count) ? kPapers[i].name
                                                     : kPapers[0].name;
}

ImageWriter::ImageWriter(int dpi, PaperSize paper)
    : dpi_(std::clamp(dpi, kMinDpi, kMaxDpi)),
      paper_(paper < PaperSize::Count ? paper : PaperSize::Letter)
{
    const auto i = static_cast<size_t>(paper_);
    defaultPageWidth_  = kPapers[i].wPt / 72.0;
    defaultPageHeight_ = kPapers[i].hPt / 72.0;

    rebuildPage();
    resetPrinter();
}

ImageWriter::~ImageWriter()
{
    stopTrace();        // flushes the partial hex row + writes the footer
}

// ─────────────────────────────────────────────────────────────────────────
// Host-side configuration
// ─────────────────────────────────────────────────────────────────────────

void ImageWriter::setDpi(int dpi)
{
    const int d = std::clamp(dpi, kMinDpi, kMaxDpi);
    if (d == dpi_) return;
    dpi_ = d;
    rebuildPage();
    resetPrinter();
}

void ImageWriter::setPaperSize(PaperSize s)
{
    if ((s == paper_ && !customPaper_) || static_cast<size_t>(s) >=
                           static_cast<size_t>(PaperSize::Count)) return;
    paper_ = s;
    customPaper_ = false;
    const auto i = static_cast<size_t>(paper_);
    defaultPageWidth_  = kPapers[i].wPt / 72.0;
    defaultPageHeight_ = kPapers[i].hPt / 72.0;
    rebuildPage();
    resetPrinter();
}

void ImageWriter::setPaperDimensions(double widthIn, double lengthIn,
                                     double* committedWidth,
                                     double* committedLength)
{
    // Quarter-inch steps: that is the granularity a tractor is adjusted in,
    // and it keeps the page raster on whole pixels at every DPI POM2 offers.
    auto snap = [](double v, double lo, double hi) {
        v = std::round(v * 4.0) / 4.0;
        return std::clamp(v, lo, hi);
    };

    // Snap only the axis that changed (an A4's 11.69" must survive a width drag).
    auto same = [](double a, double b) { return std::fabs(a - b) < 1e-4; };
    const double w = same(widthIn, defaultPageWidth_) ? defaultPageWidth_
                   : snap(widthIn,  kMinPaperWidthIn,  kMaxPaperWidthIn);
    const double l = same(lengthIn, defaultPageHeight_) ? defaultPageHeight_
                   : snap(lengthIn, kMinPaperLengthIn, kMaxPaperLengthIn);

    if (committedWidth)  *committedWidth  = w;
    if (committedLength) *committedLength = l;
    if (w == defaultPageWidth_ && l == defaultPageHeight_) return;

    defaultPageWidth_  = w;
    defaultPageHeight_ = l;
    customPaper_       = true;
    // The sheet on the platen is a different size now, so there is nothing
    // meaningful to preserve on it.
    rebuildPage();
    resetPrinter();
}

void ImageWriter::setPowered(bool on)
{
    if (on == powered_) return;
    powered_ = on;
    if (sound_) sound_->power(on);
    if (!on) {
        clearCustomGlyphs();
        abandonPendingInput();
        pending_.clear();
        pendingHead_ = 0;
        credit_ = 0;
        catchUp_ = false;
    }
    // Switching a real printer off does not eject the sheet or wipe what is
    // on it, so no newPage(). Switching it ON is a power-on all the same:
    // [B] TR Table A-1, every setting to its default and the switches read,
    // "Top of form: Current position of print head" — the sheet stays.
    if (on) resetPrinter(/*keepPaper=*/true);
}

void ImageWriter::rebuildPage()
{
    current_.w = std::max(1, static_cast<int>(defaultPageWidth_  * dpi_));
    current_.h = std::max(1, static_cast<int>(defaultPageHeight_ * dpi_));
    current_.pix.assign(static_cast<size_t>(current_.w) * current_.h, 0);
    current_.dpi = dpi_;
    // A printed sheet still attached above goes to the tray as it was.
    if (havePrev_ && !platenBlank()) retireSheet(prev_);
    havePrev_ = false;
    prev_ = Page{current_.w, current_.h, {}, dpi_};
    sheetInked_ = false;
    ++revision_;
}

// ─────────────────────────────────────────────────────────────────────────
// Reset / paper handling ([D] imagewriter.cpp:262-325, 1222-1252 @ d0d70958)
// ─────────────────────────────────────────────────────────────────────────

void ImageWriter::resetPrinter(bool keepPaper, bool softReset)
{
    if (softReset && modelProfile().lineage == IwLineage::CItoh) setLineSpacing(1.0 / 6.0);
    const double paperY = curY_;
    if (!softReset) dipActive_ = dip_;   // a power-on reads the switches
    color_        = 7 << 5;             // COLOR_BLACK
    curX_ = curY_ = 0.0;
    abandonPendingInput();   // ImageWriter_CustomChars.cpp
    topMargin_    = 0.0;
    // Practically every Apple II printer driver (including GS/OS) assumes
    // the ImageWriter's 1/4 inch left margin ([D] imagewriter.cpp:281 @ d0d70958).
    leftMargin_   = kHomeX;
    epsonHTabs_.clear(); epsonHTabsSet_ = false; epsonHighBit_ = EpsonHighBit::AsSent;
    epsonVTabs_.clear(); epsonVTabsSet_ = false; epsonRightSet_ = false;
    pageWidthIn_  = defaultPageWidth_;
    // The ImageWriter and the FX-80 strike an 8-inch line (80 Pica columns)
    // from column one, whatever the paper; the Diablo 630 is a wide carriage.
    const IwLineage lin = modelProfile().lineage;
    rightMargin_  = (lin == IwLineage::CItoh || lin == IwLineage::EscP)
                  ? std::min(pageWidthIn_, leftMargin_ + 8.0) : pageWidthIn_;
    bottomMargin_ = pageHeightIn_ = defaultPageHeight_;
    lineSpacing_  = formLineIn_ = 1.0 / 6.0;
    // Power-on pitch is the HEAD's, not a constant: the ImageWriter I comes
    // up at Elite 12 cpi (DIP SW1-6) and the Apple DMP at Pica 10 cpi.
    {
        const IwModelProfile& mp = modelProfile();
        cpi_         = mp.defaultCpi;
        printRes_    = mp.defaultPrintRes;
        definedUnit_ = mp.defaultUnit;
    }
    // [B] TR p. 39: "When you turn on the printer it is set to use the draft
    // font", and Tables A-1 (hardware reset) and A-2 (after ESC c) both read
    // "Font: Draft". The old comment cited Table 4-1, whose "Default" column
    // points at the Print Quality button — which the facing text puts on
    // draft at power-up. `docs/audits/parite-imagewriter-2026-11-01.md`,
    // constat 4. The panel's Print Quality button is back on draft at
    // power-up; `ESC c` returns to what the button selected
    // (ImageWriter_Panel.cpp, pressPrintQuality).
    if (!softReset) panelQuality_ = Quality::Draft;
    quality_      = panelQuality_;
    if (sound_) sound_->printQuality(static_cast<int>(quality_));
    // The 630's tab rack is part of the reset — its ESC 2 exists precisely
    // because tabs otherwise survive everything.
    diabloTabs_.clear(); diabloVTabs_.clear();
    // Reference sets STYLE_BOLD here to fatten a thin TrueType face; on a
    // dot-matrix cell that smears every glyph — see ImageWriter.h.
    style_        = 0; diabloShadow_ = false; epsonWide_ = epsonLineWide_ = false; epsonGfxMode_ = { 0, 1, 2, 3 };
    extraIntraSpace_ = 0.0;
    propDots_ = 0; bsPending_ = false;
    hmi_          = -1.0;
    // US charset, A-5 and A-7 closed (Table A-5 defaults; see the constants).
    switcha_      = kSwitchASoftSelectOff | kSwitchAPrintOnLfFf;
    guestA8_       = -1;                // A-8 back to "Per SW 1-8"
    // Tables A-1 and A-2: "Paper-out sensor: On"; TR p. 63, ESC > lasts
    // "until canceled by the other or until the printer is reset".
    paperSensor_    = true;
    unidirectional_ = false;
    softDeselected_ = false;
    if (!softReset) hexDump_ = false;   // a power-on ends the data dump
    // [B] TR p. 193: "When the printer is turned on, it comes up in the
    // selected state" (and the Owner's Manual p. 42: "the Select light comes
    // on automatically"). So a power-on ticks Select again.
    if (!softReset) online_ = true;
    mouseText_     = false;             // Table A-2: "Standard ASCII"
    prevCr_        = false;
    // ' ' is B-6 set (bit 7 ignored, the factory setting). B-3 must come up
    // SET too: the D-setting (the bit closed/set) is "No skip", and the
    // factory default is no skip — "the factory setting of switch 1-5 is
    // open. When it is set to the open position the printer does not skip
    // over the perforation". Powering up with the bit clear would give every
    // fresh printer a half-inch top margin nobody asked for.
    switchb_      = ' ' | kSwitchBPerforationSkip;
    olderHeadSwitches();                 // ImageWriter_CItoh.cpp
    verticalDot_  = 0;
    numHorizTabs_ = 0;
    incremental_  = false;               // logic seeking (ImageWriter_CItoh.cpp)
    // Re-arm the CR/LF detector. `ESC c` is "initialize printer" — a new
    // job announcing itself — and it is the ONLY thing a guest can send
    // that re-arms this. Leaving the latch here scoped it to the host
    // session instead of the job: once one CR+LF driver had latched CR
    // "don't feed", every later `PR#n : LIST` in the same session printed
    // its whole listing overprinted onto a single black line, and nothing
    // in the guest could clear it — only the panel's power button.
    //
    // Print Shop's colour passes are safe: it separates them with a BARE
    // CR, never `ESC c`, so the latch it relies on survives its own job.
    // Both cases are pinned in testAutoLineFeedDetection.
    feedLatchedOff_ = false;
    crJustFed_      = false;

    applyDipDefaults();                  // ImageWriter_Panel.cpp
    selectDefaultMap();
    updateMetrics();
    updateSwitch();
    vfuReset(softReset);                 // ImageWriter_CItoh.cpp

    // The guest's `ESC c` moves no paper: [B] TR p. 87 / Table A-2 ("Top of
    // form: Unchanged"); the only motion named is "moving the print head all
    // the way to the left margin" — so a mid-line ESC c overprints, as on the
    // printer. [D] web-a2e citoh-printer.js:607 @ 345455a2 agrees. (It used
    // to eject: DEV § ImageWriter II printer, deliberate deviations.)
    if (keepPaper) {
        // ESC c: "Top of form: Unchanged" (Table A-2). A power-on: "Top of
        // form: Current position of print head" (Table A-1) — the TOF moves
        // to the head, the head stays.
        if (softReset) curY_ = paperY;
        else           formTopAbs_ += paperY;
        curX_ = leftMargin_;
        if (softReset && !currentPageBlank()) continuingSheet_ = true;
        beginLine();
        return;
    }
    // A host power cycle / reconfiguration: the printed paper to the tray, the
    // sheet exists nowhere else; fresh paper, its top at the head.
    formFeed();
    beginLine();
}

void ImageWriter::resetPrinterHard()
{
    // Power cycle — whatever was still in the input buffer is gone with it.
    pending_.clear();
    pendingHead_ = 0;
    credit_      = 0;
    catchUp_     = false;         // and the backlog it was chasing
    resetPrinter();               // re-arms the CR/LF detector
}

void ImageWriter::clearAll()
{
    // WIPE THE PLATEN FIRST. `resetPrinterHard()` goes through
    // `resetPrinter()`, which deliberately EJECTS whatever is still on the
    // sheet rather than discarding it (see the comment there) — and that
    // eject lands in `pages_`, i.e. in the very tray this function was asked
    // to empty. So "Clear all" left one sheet behind whenever the head had
    // printed anything since the last form feed, while the panel reported
    // "Paper tray emptied". Worse, the eject also advanced `sheetsEjected_`,
    // which is what `MainWindow::archiveNewPrinterPages()` keys off, so the
    // sheet the user had just asked POM2 to forget was copied into the
    // DURABLE print history on the next frame.
    //
    // Clearing the raster here makes `currentPageBlank()` true, so the reset
    // below finds nothing to eject: no stray sheet, no odometer bump, and
    // `sheetsEjected()` stays monotonic (resetting it would make the
    // archiver's `ejected <= archived` test skip real pages later).
    std::fill(current_.pix.begin(), current_.pix.end(), uint8_t{0});
    havePrev_ = false;
    ++revision_;
    pages_.clear();
    droppedPages_ = 0;
    bytesIn_      = 0;
    resetPrinterHard();
}

void ImageWriter::selectDefaultMap()
{
    // The bundled font is already CP437-indexed, so the base map is the
    // identity (the reference walks a CP437→Unicode table for FreeType,
    // [D] imagewriter.cpp:345-362 @ d0d70958).
    for (int i = 0; i < 256; ++i) curMap_[i] = static_cast<uint8_t>(i);
}

void ImageWriter::updateSwitch()
{
    // [D] imagewriter.cpp:447-479 @ d0d70958 (its perforation switch differs, below).
    const int charmap = charsetIndex();
    for (int i = 0; i < 10; ++i)
        curMap_[kIntlSlots[i]] = kIntlCharSets[charmap][i];

    // Perforation skip: switch B-3, *open* (bit clear) = skip. Reading it off
    // switch A bit 4 (A-5, soft select response) got every part of this
    // wrong: `ESC Z <0><4>` — the manual's own "perforation skip enabled" —
    // did nothing at all, while `ESC D <0x10><0>`, which a driver sends to
    // restate the defaults, turned a margin ON. Half an inch top and bottom,
    // "the last half inch (3 lines at 6 lines per inch) of a page and the top
    // half inch of the following page" ([B] Tech. Ref. p. 25).
    //
    // A page too short to hold both margins gets neither: otherwise
    // topMargin_ >= bottomMargin_ and every single line feed ejects — the
    // `ESC H 0000` failure mode again, arrived at from the other side.
    const bool skipFits = pageHeightIn_ > 2.0 * kPerforationSkipIn + 1.0 / 6.0;
    if (!(switchb_ & kSwitchBPerforationSkip) && skipFits) {
        topMargin_    = kPerforationSkipIn;
        bottomMargin_ = pageHeightIn_ - kPerforationSkipIn;
    } else {
        topMargin_    = 0.0;
        bottomMargin_ = pageHeightIn_;
    }

    // Switch B-6 selects whether bit 7 reaches the character generator.
    msb_ = (switchb_ & kSwitchBEighthDataBit) ? 0 : 255;
}

void ImageWriter::updateMetrics()
{
    // Effective pitch, distilled from the reference's font-sizing block
    // ([D] imagewriter.cpp:394-425 @ d0d70958) with the FreeType point maths dropped —
    // only `actcpi` survives into a dot-matrix cell.
    actcpi_ = cpi_;
    if (modelProfile().lineage == IwLineage::EscP) {
        // [B] FX Series User's Manual vol. 1 p. 55 (page image): 17.16 cpi.
        if (effectiveStyle() & kStyleCondensed) actcpi_ = 17.16;
    } else if (!(style_ & kStyleProp)) {
        if (cpi_ == 10.0 && (style_ & kStyleCondensed)) actcpi_ = 17.14;
        if (cpi_ == 12.0 && (style_ & kStyleCondensed)) actcpi_ = 20.0;
    } else if (style_ & kStyleCondensed) {
        actcpi_ *= 2.0;
    }
    if (style_ & kStyleDoubleWidth) actcpi_ /= 2.0;
    if (actcpi_ <= 0.0) actcpi_ = 12.0;
}

// ─────────────────────────────────────────────────────────────────────────
// Text
// ─────────────────────────────────────────────────────────────────────────

const IwModelProfile& iwModelProfile(IwModel m)
{
    const size_t i = static_cast<size_t>(m);
    return kModels[i < static_cast<size_t>(IwModel::Count) ? i : 0];
}

void ImageWriter::setModel(IwModel m)
{
    if (m == model_ || static_cast<size_t>(m) >=
                           static_cast<size_t>(IwModel::Count)) return;
    model_ = m;

    // A different head means a different ribbon, a different power-on pitch
    // and different faces, so nothing already on the platen still means what
    // it did. Power-cycle rather than pretend continuity.
    const IwModelProfile& p = modelProfile();
    if (!p.colourRibbon) ribbon_ = Ribbon::Black;
    clearCustomGlyphs();
    resetPrinter();
}

bool ImageWriter::modelHasEscP(uint32_t feature) const
{
    return modelProfile().lineage == IwLineage::EscP &&
           (modelProfile().escPFeatures & feature) != 0;
}

bool ImageWriter::modelIgnoresEsc(uint8_t cmd) const
{
    const IwModelProfile& p = modelProfile();
    for (size_t i = 0; i < p.ignoredEscCount; ++i)
        if (p.ignoredEsc[i] == cmd) return true;
    return false;
}

ImageWriter::Quality ImageWriter::effectiveQuality() const
{
    // See currentBank() for the manual's words.
    const uint16_t notDraft = kStyleBold | kStyleDoubleWidth | kStyleHalfHeight |
                              kStyleSuperscript | kStyleSubscript | kStyleProp;
    const uint16_t notNlq   = kStyleHalfHeight | kStyleSuperscript | kStyleSubscript;
    if (modelProfile().lineage == IwLineage::CItoh &&
        ((quality_ == Quality::Draft && (style_ & notDraft)) ||
         (quality_ == Quality::NLQ && (style_ & notNlq))))
        return Quality::Correspondence;
    return quality_;
}

const IwRomBank& ImageWriter::currentBank() const
{
    // ESC a picks the quality; ESC p / ESC P pick proportional. Draft has no
    // proportional face on the real machine, so asking for both lands on the
    // correspondence proportional bank rather than silently staying fixed.
    //
    // A single-face head (ImageWriter I, Apple DMP) has no draft or NLQ bank
    // at all — `quality_` is pinned to Correspondence for it in the ESC a
    // handler, and the null checks here are the belt to that braces.
    const IwModelProfile& p = modelProfile();
    const bool prop = (style_ & kStyleProp) != 0;

    // The face that FIRES, after the substitutions the manual spells out.
    // [B] TR p. 39 (Table 4-1): "The boldface, double-width, half-height,
    // subscript, superscript, and proportional printing options are not
    // available for the draft font. If you select any of these options while
    // printing in the draft font, the printer changes to the correspondence
    // font; when you deselect the option, the printer returns to draft font"
    // (again pp. 49, 51, 52); pp. 53-55: half-height, subscript and
    // superscript leave NLQ for correspondence the same way. `quality_`
    // keeps what the guest selected. [D] web-a2e citoh-printer.js:838-850
    // @ 345455a2 applies the same two rules.
    const Quality q = effectiveQuality();

    if (prop) {
        // NLQ has its own proportional bank; everything else uses the
        // correspondence one, which is also all a single-face head has.
        if (q == Quality::NLQ && p.nlqProp) return *p.nlqProp;
        return *p.stdProp;
    }

    switch (q) {
    case Quality::Draft:  return p.draft    ? *p.draft    : *p.stdFixed;
    case Quality::NLQ:    return p.nlqFixed ? *p.nlqFixed : *p.stdFixed;
    case Quality::Correspondence:
    default:              return *p.stdFixed;
    }
}

const iwrom::IwGlyph* ImageWriter::romGlyph(uint8_t ch) const
{
    // MouseText: $C0-$DF with the eighth bit included (B-6 open), or $40-$5F
    // after ESC & ([B] TR pp. 40-41, Table 4-2; the glyphs are Tables C-2,
    // C-5 and C-10). A proportional face has none, so the fixed one of the
    // same tier stands in, on a 16-column advance (glyphAdvance; [A] Apple's
    // print sample, measured). [F] Which tier's shape: the scan's dots are
    // too coarse to tell standard from NLQ.
    if (model_ == IwModel::ImageWriterII &&
        ((ch >= 0xC0 && ch <= 0xDF) || (mouseText_ && ch >= 0x40 && ch <= 0x5F))) {
        const IwRomBank& bank = currentBank();
        const IwModelProfile& p = modelProfile();
        const iwrom::IwGlyph* table = bank.mouse ? bank.mouse
                                    : (bank.rows > 9 ? p.nlqFixed : p.stdFixed)->mouse;
        const iwrom::IwGlyph* g = table ? &table[ch & 0x1F] : nullptr;
        return (g && g->width) ? g : nullptr;
    }
    // Bit 7 is masked by the character generator (soft switch B-6) before it
    // reaches the ROM, exactly as `curMap_` handles it for the fallback font.
    const uint8_t code = static_cast<uint8_t>(ch & 0x7F);
    if (code < iwrom::kIwFirstCode || code > iwrom::kIwLastCode) return nullptr;

    const IwRomBank& bank = currentBank();
    const iwrom::IwLocale loc =
        kCharsetToLocale[charsetIndex()];

    // A locale substitution replaces one of the ten alternate-language code
    // points outright — this is the real ROM's own mechanism, and it is why
    // POM2 no longer has to approximate them with the nearest CP437 glyph.
    if (const iwrom::IwGlyph* o = iwrom::findOverride(
            bank.overrides, bank.overrideCount, loc, code))
        return o->width ? o : nullptr;

    const iwrom::IwGlyph& g = bank.glyphs[code - iwrom::kIwFirstCode];
    return g.width ? &g : nullptr;
}

double ImageWriter::glyphAdvance(uint8_t ch) const
{
    const IwRomBank& bank = currentBank();
    if (!bank.proportional) return 0.0;          // caller uses the pitch cell
    const iwrom::IwGlyph* g = romGlyph(ch);
    if (!g) return 0.0;
    // THE point of a proportional face: the advance is the glyph's own
    // escapement, measured in the dot units the pitch command established
    // (`ESC p` = 144/in, `ESC P` = 160/in).
    const double unit = (definedUnit_ > 0) ? static_cast<double>(definedUnit_)
                                           : 144.0;
    // MouseText has no proportional face: [A] Apple's "ImageWriter II PRINT
    // SAMPLE No. 1792842" (archive.org ImageWriter_II_Print_Samples, a
    // 200 ppi scan, measured 2026-12-09) prints it in both proportional
    // lines with a 16-column advance at that pitch's density (0.100 in under
    // ESC P, 0.111 in under ESC p, against the ASCII's 160/144 ratio), the
    // fixed glyph stretched over it.
    if (model_ == IwModel::ImageWriterII &&
        ((ch >= 0xC0 && ch <= 0xDF) || (mouseText_ && ch >= 0x40 && ch <= 0x5F)))
        return 16.0 / unit;
    return static_cast<double>(g->width) / unit;
}

// Where a half-height / superscript / subscript cell lands. [B] TR pp.
// 52-55: all three are "correspondence font characters with a vertical dot
// density of 144 dots per inch ... achieved by printing one pass, executing
// a paper movement of 1/144 inch, and then overprinting"; half-height uses
// "print head wires 4-7" only, subscript "the bottom five print wires",
// superscript "the top five". Two passes of n wires 1/144" apart are 2n
// rows, so the font's rows land 1/144" apart from the first wire, cut after
// 2n. [F] Which glyph row the 8-row half-height cell loses (the font has 9)
// is inferred. Settled by: a half-height "gy" on a real
// ImageWriter II. The ESC/P head keeps its own two-thirds cell.
void ImageWriter::scriptCell(double& top, double& dotH, int& rowLimit,
                             int rows) const
{
    const uint16_t st = effectiveStyle(), sup = st & kStyleSuperscript, sub = st & kStyleSubscript;
    if (!(sup || sub || (style_ & kStyleHalfHeight))) return;
    if (modelProfile().lineage != IwLineage::CItoh) {
        dotH *= 2.0 / 3.0;
        if (!sup) top += (8.0 / 72.0) - static_cast<double>(rows) * dotH;
        return;
    }
    dotH     = 1.0 / 144.0;
    top     += sup ? 0.0 : (sub ? 4.0 / 72.0 : 3.0 / 72.0);   // wire 1 / 5 / 4
    rowLimit = (sup || sub) ? 10 : 8;                          // 5 or 4 wires x 2
}

void ImageWriter::renderGlyph(uint8_t ch)
{
    const IwRomBank& bank = currentBank();
    const iwrom::IwGlyph* g = romGlyph(ch);

    // The cell the head will advance by, so the glyph fills exactly what the
    // pitch (or its own escapement) reserved.
    double cellW = 1.0 / actcpi_;
    if (bank.proportional) {
        const double adv = glyphAdvance(ch);
        if (adv > 0.0) cellW = adv;
    }

    const int    cols = g ? g->width : 8;
    const double dotW = cellW / (cols > 0 ? cols : 8);
    const int    rows = g ? bank.rows : hgrpaint::kBBFontGlyphH;
    double dotH = g ? bank.rowPitch : 1.0 / 72.0;
    double top  = curY_;
    int    rowLimit = rows;
    scriptCell(top, dotH, rowLimit, rows);

    // Bold on a real head is a second pass shifted half a dot — here the
    // dot is simply 1.5x wide, which is what that pass leaves on paper.
    // Double strike (Epson ESC G) is the second pass shifted DOWN: taller.
    const double inkW = (effectiveStyle() & kStyleBold) ? dotW * 1.5 : dotW;
    const double inkH = (effectiveStyle() & kStyleDoubleStrike) ? dotH * 1.5 : dotH;
    const double shearSpan = (rows > 1) ? 1.0 / (rows - 1) : 0.0;

    if (g) {
        if (sound_) {
            // Pins struck, not columns: a full stop and a 'W' do not make the
            // same noise, and the sink turns pin COUNT into loudness.
            int pins = 0;
            for (int gx = 0; gx < cols; ++gx)
                for (int gy = 0; gy < rows; ++gy)
                    if (g->cols[gx] & (1u << gy)) ++pins;
            if (pins) sound_->strike(std::min(pins, 9));
        }
        // Round dots: the whole glyph in one pass (ImageWriter_Paper.cpp).
        // Its dots are the loop below, offsets from (curX_, top); the glyph
        // is a static ROM table, so its address names its columns.
        struct GlyphPass { const iwrom::IwGlyph* g; int cols, rows, rowLimit; bool italics;
                           double dotW, dotH, shearSpan; };
        const GlyphPass gp{g, cols, rows, rowLimit, (style_ & kStyleItalics) != 0,
                           dotW, dotH, shearSpan};
        PassDots pass;
        pass.content[0] = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(g));
        pass.content[1] = static_cast<uint64_t>(cols) | static_cast<uint64_t>(rows) << 8 |
                          static_cast<uint64_t>(rowLimit) << 16 | static_cast<uint64_t>(gp.italics) << 24;
        pass.inkW = inkW; pass.inkH = inkH; pass.cellW = dotW; pass.cellH = dotH; pass.ctx = &gp;
        pass.emit = [](const void* ctx, std::vector<double>& xy) {
            const GlyphPass& q = *static_cast<const GlyphPass*>(ctx);
            for (int gx = 0; gx < q.cols; ++gx) {
                const uint32_t col = q.g->cols[gx];
                for (int gy = 0; gy < q.rows && gy < q.rowLimit; ++gy) {
                    if (!(col & (1u << gy))) continue;
                    const double shear = q.italics ? q.dotW * (q.rows - 1 - gy) * q.shearSpan : 0.0;
                    xy.push_back(gx * q.dotW + shear);
                    xy.push_back(gy * q.dotH);
                }
            }
        };
        if (strikePass(curX_, top, pass)) return;
        for (int gx = 0; gx < cols; ++gx) {
            const uint32_t col = g->cols[gx];
            if (!col) continue;
            for (int gy = 0; gy < rows && gy < rowLimit; ++gy) {
                if (!(col & (1u << gy))) continue;
                // Italics shear the cell by one dot over its height, matching
                // the reference's 0.20 x-shear ([D] imagewriter.cpp:437-442 @ d0d70958).
                const double shear = (style_ & kStyleItalics)
                                   ? dotW * (rows - 1 - gy) * shearSpan : 0.0;
                fillDots(curX_ + gx * dotW + shear, top + gy * dotH, inkW, inkH, dotW, dotH);
            }
        }
        return;
    }

    // No ROM glyph for this code (control codes, the user-defined range, or a
    // bank that simply does not carry it) — fall back to the bundled CP437
    // font. Kept deliberately: it is the graceful degradation, and it is what
    // keeps the printer working if the ROM tables ever have to be dropped.
    const uint8_t fallback = curMap_[ch];
    for (int gy = 0; gy < hgrpaint::kBBFontGlyphH && gy < rowLimit; ++gy) {
        for (int gx = 0; gx < hgrpaint::kBBFontGlyphW; ++gx) {
            if (!hgrpaint::bbFontPixel(fallback, gx, gy)) continue;
            const double shear = (style_ & kStyleItalics)
                               ? dotW * (7 - gy) * (1.0 / 7.0) : 0.0;
            fillDots(curX_ + gx * dotW + shear, top + gy * dotH, inkW, inkH, dotW, dotH);
        }
    }
}

void ImageWriter::acceptByte(uint8_t ch)
{
    // Powered off the byte is gone. Deselected, the buffer is HELD before
    // here (bufferHolds), so only the immediate entry (printChar) reaches
    // this offline, with no buffer to keep it in: dropped. So is the DIP error.
    if (!powered_ || !online_ || dipError()) return;
    if (softDeselected_) { softSelectByte(ch); return; }   // only DC1 is heard

    ++bytesIn_;
    // Rolling raw capture — drops the oldest half when full so a runaway
    // job can't grow it without bound but the recent stream survives.
    if (raw_.size() >= kRawCaptureBytes)
        raw_.erase(raw_.begin(),
                   raw_.begin() + static_cast<std::ptrdiff_t>(raw_.size() / 2));
    raw_.push_back(ch);
    if (trace_) traceByte(ch);
    if (hexDump_) { hexDumpByte(ch); return; }   // ImageWriter_Panel.cpp
    printCharInternal(ch);
}

void ImageWriter::armRepeat(const uint8_t* pat, uint8_t len, uint32_t count,
                            bool restoresMsb)
{
    repeatPatLen_ = (len == 0 || len > 3) ? 1 : len;
    for (uint8_t i = 0; i < repeatPatLen_; ++i) repeatPat_[i] = pat[i];
    repeatPatPos_      = 0;
    repeatRemaining_   = count;
    repeatRestoresMsb_ = restoresMsb;
    // `nnnn = 0000`: nothing owed, so restore now — to the CHARACTER
    // GENERATOR's own rule (switch B-6), never to a constant. See
    // printRepeatUnit.
    if (count == 0 && restoresMsb)
        msb_ = (switchb_ & kSwitchBEighthDataBit) ? 0 : 255;
}

void ImageWriter::printRepeatUnit()
{
    if (repeatRemaining_ == 0) return;
    --repeatRemaining_;
    const uint8_t ch = repeatPat_[repeatPatPos_];
    if (++repeatPatPos_ >= repeatPatLen_) repeatPatPos_ = 0;
    printCharInternal(ch);
    if (repeatRemaining_ == 0 && repeatRestoresMsb_) {
        // ESC V / ESC U raised msb_ so their pattern byte survived phase 2
        // (see repeatPat_). Put back what switch B-6 asks for, not a flat 0:
        // restoring the mask on a printer whose B-6 the guest had OPENED
        // (`ESC Z $00 $20`, what any driver printing high-ASCII or MouseText
        // does) made every byte after one dot-column repeat lose bit 7, so
        // $8D stopped being a glyph and became a carriage return for the
        // rest of the job.
        msb_ = (switchb_ & kSwitchBEighthDataBit) ? 0 : 255;
        repeatRestoresMsb_ = false;
    }
}

void ImageWriter::printChar(uint8_t ch)
{
    // The immediate entry point — no mechanism between the byte and the
    // paper (`printBytes`, `flushPending`, `Speed::Instant`), so a repeat
    // run this byte starts is run out before returning. The paced drain in
    // tick() calls `acceptByte` instead and spends the run over as many
    // ticks as the mechanism needs (see repeatPat_).
    acceptByte(ch);
    while (repeatRemaining_ > 0) printRepeatUnit();
}

void ImageWriter::printCharInternal(uint8_t ch)
{
    // An ESC I load takes every byte whole (8-bit keys and dots) to CTRL-D.
    if (customLoad_ != CustomLoad::Off) { feedCustomLoad(ch); return; }

    // The B-6 switch masks bit 7 for text but never for graphics data
    // (imagewriter.cpp:1260-1263) — nor for the Epson / Diablo parsers'
    // BINARY parameters, which are full bytes: masking them turned an FX-80
    // `ESC K 0xE0 0x01` (480 columns) into 352 and printed the rest of the
    // graphics as text, and `ESC J 216` into an 88/216" feed (bug hunt
    // 2026-09-29). The B-6 switch is a C. Itoh text rule. Nor for ESC D /
    // ESC Z's pattern bytes: [B] TR p. 36, the printer "automatically
    // changes to 8-bit mode when the escape-sequence command ... uses 8-bit
    // data; for example, the software switch commands" (Table 5-15, p. 32).
    // [C] IW II ROM (iw2analysis @ d05862c0) $302E / $303B: ESC D / Z fetch
    // with CALT $00A4 (→ $3BFC, raw), not $00B6 (→ $3D07, the 8th-bit filter).
    // [D] web-a2e citoh-printer.js:455-465 @ 345455a2 reads them raw too.
    const bool switchByte = (escCmd_ == 0x44 || escCmd_ == 0x5A) &&
                            numParam_ < neededParam_ &&
                            modelProfile().lineage == IwLineage::CItoh;
    // Text with bit 7 set is the Epsons' italic set (ImageWriter_EscP.cpp).
    const bool italicCode = epsonItalicCode(ch);
    if (msb_ != 255 && bitGraph_.remBytes == 0 && !switchByte &&
        epsonNeed_ == 0 && diabloNeed_ == 0)
        ch &= 0x7F;

    // [B] Epson ESC/P Reference (1997), 9-pin pp. C-211 and C-213
    // (page images): ESC = and ESC > force bit 7 even on graphics.
    // Apply this before the binary parsers, including both count bytes.
    // The text and command paths below decode the low seven bits.
    const bool epsonData = epsonNeed_ || epsonListCmd_ || bitGraph_.remBytes;
    if (epsonData && epsonHighBit_ != EpsonHighBit::AsSent)
        ch = static_cast<uint8_t>((ch & 0x7F) | (epsonHighBit_ == EpsonHighBit::On ? 0x80 : 0));

    if (bitGraph_.remBytes > 0) { printBitGraph(ch); return; }
    if (processCommandChar(ch))  return;

    if (ch == 0x01) ch = 0x20;

    const CustomGlyph* custom = customGlyphFor(ch);
    // A proportional face advances by the glyph's own escapement; a fixed
    // one by the pitch cell. `hmi_` (ESC 1..6 / the LQ drivers' explicit
    // motion index) still overrides both — it is the guest saying "move
    // exactly this far", which outranks the font.
    double advance = (hmi_ > 0.0) ? hmi_ : 1.0 / actcpi_;
    if (hmi_ <= 0.0) {
        const double prop = glyphAdvance(ch);
        if (prop > 0.0) advance = prop;
    }
    // The 630 is the exception: [B] Diablo 90440-00A § 3.9.3 p. 3-18 (text
    // layer), "During proportional space mode, the HMI affects only tabbing
    // and word space size (space and backspace)".
    if ((style_ & kStyleProp) && modelProfile().lineage == IwLineage::Diablo) {
        const double prop = ch == ' ' ? 0.0 : glyphAdvance(ch);
        advance = prop > 0.0 ? prop : (hmi_ > 0.0 ? hmi_ : 1.0 / actcpi_);
    }
    // A custom character is as wide as its own dot columns (ch. 7).
    if (custom) advance = custom->width * customDotPitch();
    advance += extraIntraSpace_;

    if (curX_ > leftMargin_ && curX_ + advance > lineEnd() + 1e-9) advance = wrapFullLine(ch, advance);

    const double lineStart = curX_;
    const uint16_t ownStyle = style_;
    if (italicCode) style_ |= kStyleItalics;
    if (custom) renderCustomGlyph(*custom);
    else renderGlyph(ch);
    style_ = ownStyle;
    if (diabloShadow_) { curX_ += 1.0 / 120.0; renderGlyph(ch); curX_ = lineStart; }   // ESC W
    if (glyphTap_) {
        // The sheet it lands on (counted from power-on) and Y on that sheet:
        // the one above when a reverse feed took the head back onto it.
        const double ys = formTopAbs_ + curY_ - sheetTopAbs_;
        const bool above = havePrev_ && ys < 0.0;
        glyphTap_->push_back({ sheetsEjected_ + (havePrev_ && !above ? 1 : 0),
                               above ? ys + defaultPageHeight_ : ys, lineStart, ch });
    }

    // Slashed zero when soft switch B-1 is closed ([B] Table A-5 p. 139; [D] the overstrike:
    // imagewriter.cpp:1324-1325 @ d0d70958).
    // Overstrike, not substitution: the real switch prints a slash THROUGH
    // the zero, and with a ROM face both glyphs come from the same bank, so
    // simply rendering '/' on top at the same origin is what the head does.
    if (!custom && (switchb_ & kSwitchBSlashZero) && ch == '0') {
        if (romGlyph('0')) {
            renderGlyph('/');
        } else {
            const uint8_t saved = curMap_['0'];
            curMap_['0'] = curMap_['/'];
            renderGlyph('0');
            curMap_['0'] = saved;
        }
    }

    curX_ += advance;

    if (style_ & kStyleUnderline) {
        // Wire 9, across the character just printed — wire 7 under
        // half-height text "unless subscript or superscript is called at the
        // same time, in which case wire 9 is used" ([B] TR p. 53). [F] On
        // wire 7's second pass (1/144" lower), below the half-height
        // capitals rather than through them: inferred, not printed.
        const bool halfOnly = (style_ & kStyleHalfHeight) &&
                              !(style_ & (kStyleSuperscript | kStyleSubscript)) &&
                              modelProfile().lineage == IwLineage::CItoh;
        fillDots(lineStart, curY_ + (halfOnly ? 6.5 : 8.0) / 72.0,
                 curX_ - lineStart, 1.0 / 72.0, 1.0 / 72.0, 1.0 / 72.0);
    }
}

void ImageWriter::printBytes(const uint8_t* data, size_t n)
{
    if (!data) return;
    for (size_t i = 0; i < n; ++i) printChar(data[i]);
}

// ─────────────────────────────────────────────────────────────────────────
// Trace log
// ─────────────────────────────────────────────────────────────────────────

bool ImageWriter::startTrace(const std::string& path, std::string& err)
{
    stopTrace();
    std::error_code ec;
    const std::filesystem::path p(pom2::fsPath(path));
    if (p.has_parent_path())
        std::filesystem::create_directories(p.parent_path(), ec);
    trace_ = pom2::fopenUtf8(path, "w");
    if (!trace_) {
        err = "cannot open " + path + " for writing";
        return false;
    }
    // The mechanism runs on the CPU thread now (PrinterMechanism.h), under
    // the machine's lock: the trace lines go to a buffer, and the UI's pump
    // writes it out (flushTrace) — no write per line under that lock.
    std::setvbuf(trace_, nullptr, _IOFBF, 1u << 20);
    tracePath_   = path;
    traceOffset_ = 0;
    traceRowLen_ = 0;
    std::fprintf(trace_,
        "# POM2 ImageWriter II trace\n"
        "# Every byte the printer consumed, decoded. Columns:\n"
        "#   [t]      seconds of mechanism time since the trace opened\n"
        "#   RX       hex dump of the input stream (offset = byte index)\n"
        "#   CMD      a completed escape sequence, with its parameters\n"
        "#   GFX      bit-image setup (density / columns / bytes per column)\n"
        "#   PAGE     sheet ejected\n"
        "#   HOST     host-side event (queue depth, BUSY, DTR, dropped input)\n"
        "#\n"
        "# If a printout is noise, look at CMD: a driver talking another\n"
        "# printer's dialect shows up as commands this printer never got\n"
        "# (or as RX bytes that should have been graphics data).\n\n");
    std::fflush(trace_);
    return true;
}

void ImageWriter::flushTrace()
{
    if (trace_) std::fflush(trace_);
}

void ImageWriter::stopTrace()
{
    if (!trace_) return;
    traceFlushRow();
    std::fprintf(trace_, "# trace closed after %llu bytes\n",
                 static_cast<unsigned long long>(traceOffset_));
    std::fclose(trace_);
    trace_ = nullptr;
}

void ImageWriter::traceEvent(const char* fmt, ...)
{
    if (!trace_) return;
    traceFlushRow();
    std::fprintf(trace_, "[%8.3f] HOST ", traceClock_);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(trace_, fmt, ap);
    va_end(ap);
    std::fputc('\n', trace_);
}

void ImageWriter::traceFlushRow()
{
    if (!trace_ || traceRowLen_ == 0) return;
    std::fprintf(trace_, "[%8.3f] RX   %06llX  ", traceClock_,
                 static_cast<unsigned long long>(traceOffset_ - traceRowLen_));
    for (int i = 0; i < 16; ++i) {
        if (i < traceRowLen_) std::fprintf(trace_, "%02X ", traceRow_[i]);
        else                  std::fprintf(trace_, "   ");
        if (i == 7) std::fputc(' ', trace_);
    }
    std::fputc('|', trace_);
    for (int i = 0; i < traceRowLen_; ++i) {
        const uint8_t c = traceRow_[i] & 0x7F;
        std::fputc((c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '.', trace_);
    }
    std::fprintf(trace_, "|\n");
    traceRowLen_ = 0;
}

void ImageWriter::traceByte(uint8_t ch)
{
    if (!trace_) return;
    traceRow_[traceRowLen_++] = ch;
    ++traceOffset_;
    if (traceRowLen_ == 16) traceFlushRow();
}

void ImageWriter::traceCommand()
{
    if (!trace_) return;
    traceFlushRow();
    // Only ESC reaches here. `US n` carries its count in the byte right
    // after US, with no command selector at all, so it is executed and
    // traced in phase 0 of processCommandChar — this used to tag it into
    // escCmd_ as 0x800|n and decode it as a three-byte sequence.
    const uint8_t c = static_cast<uint8_t>(escCmd_ & 0xFF);
    std::string params;
    for (uint8_t i = 0; i < numParam_; ++i) {
        const uint8_t p = params_[i] & 0x7F;
        params += (p >= 0x20 && p < 0x7F) ? static_cast<char>(p) : '.';
    }
    std::fprintf(trace_, "[%8.3f] CMD  ESC %c ($%02X)%s%s\n", traceClock_,
                 (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?', c,
                 params.empty() ? "" : "  params=", params.c_str());
}

// ─────────────────────────────────────────────────────────────────────────
// Mechanism pacing — bytes arrive at bus speed, dots land at head speed
// ─────────────────────────────────────────────────────────────────────────

const char* ImageWriter::ribbonName(Ribbon r)
{
    // Short enough for the panel's combo at any width; the tooltip says more.
    return r == Ribbon::Black ? "Black" : "Four-colour";
}

const char* ImageWriter::autoFeedName(AutoFeed m)
{
    switch (m) {
        case AutoFeed::On:  return "Always";
        case AutoFeed::Off: return "Never";
        default:            return "Auto";
    }
}

void ImageWriter::setAutoFeedMode(AutoFeed m)
{
    if (m >= AutoFeed::Count) m = AutoFeed::Auto;
    feedMode_       = m;
    feedLatchedOff_ = false;      // re-arm the detector on any change
    guestA8_        = -1;         // the user takes the switch back
    crJustFed_      = false;
}

const char* ImageWriter::speedName(Speed s)
{
    switch (s) {
        case Speed::Draft: return "Real speed";
        case Speed::NLQ:   return "Slow motion (x 0.18)";
        default:           return "Instant";
    }
}

void ImageWriter::setSpeed(Speed s)
{
    if (s >= Speed::Count) s = Speed::Draft;
    speed_ = s;
    // Switching to Instant must not strand a half-printed job.
    if (speed_ == Speed::Instant) flushPending(/*budgetSheets=*/true);
}

void ImageWriter::queueBytes(const uint8_t* data, size_t n)
{
    if (!powered_ || !data || n == 0) return;
    if (!online_) {
        // Deselected by the user it takes nothing new, and keeps what it
        // holds (bufferHolds). [C] Against, medium: the ROM's receive IRQ
        // ($2102-$2126, iw2analysis @ d05862c0) has no select test. Settled
        // by: bytes sent to a deselected real one, handshake cut. Out of
        // paper it still takes what was in flight when DTR / BUSY went up:
        // "The computer then stops sending data and the printer stops
        // printing. After you add more paper, you can resume printing
        // without losing any text" ([B] Owner's Manual p. 42).
        // Past a full buffer with no handshake the byte is lost, as on the
        // iron: [C] IW II ROM $2116-$2123 (iw2analysis @ d05862c0) reads RXB
        // and skips the store at count = capacity; [B] TR p. 193.
        if (!paperOut_) return;
        const size_t have = pendingBytes();
        n = std::min(n, have < kInputBufferBytes ? kInputBufferBytes - have : size_t{0});
        if (n == 0) return;
    }
    pending_.insert(pending_.end(), data, data + n);

    // Past kMaxBacklog the mechanism gives up on Draft/NLQ pacing — but it
    // catches up in tick(), at a bounded rate. Printing it here would run
    // the whole backlog on the UI thread in one frame (see kMaxBacklog).
    if (pendingBytes() > kMaxBacklog) catchUp_ = true;

    // A guest that sustainably outruns even the catch-up rate — a form
    // feed loop, where every one-byte FF asks for a whole sheet — still
    // may not grow the heap without bound. Past the hard ceiling the
    // oldest input is dropped, which is the same rule the page stack
    // (kMaxPages / droppedPageCount) and the SSC tap spool already follow:
    // bound the memory, count what was lost, and say so in the trace.
    // Truncating a printout is bad; freezing the emulator is worse.
    if (pendingBytes() > kHardBacklog) {
        const size_t drop = pendingBytes() - kHardBacklog;
        pendingHead_  += drop;
        droppedInput_ += drop;
        traceEvent("HOST: backlog over %zu KiB — dropped %zu input byte%s "
                   "(%zu total)", kHardBacklog >> 10, drop,
                   drop == 1 ? "" : "s", droppedInput_);
        // Advancing the cursor only makes the bytes unreachable — the
        // vector still holds them. Compact, or the "hard ceiling" bounds
        // nothing at all between two ticks.
        compactPending();
    }
}

void ImageWriter::compactPending()
{
    if (pendingHead_ >= pending_.size()) {
        pending_.clear();
        pendingHead_ = 0;
    } else if (pendingHead_ >= 8192) {
        // Compact instead of growing without bound on a long job.
        pending_.erase(pending_.begin(),
                       pending_.begin() +
                           static_cast<std::ptrdiff_t>(pendingHead_));
        pendingHead_ = 0;
    }
}

void ImageWriter::flushPending(bool budgetSheets)
{
    // "No mechanism delay" is not "no work". `Speed::Instant` routes every
    // tick straight here, and the WORK behind a queue is unbounded even when
    // the queue is six bytes long: `ESC R 999 <FF>` is one sequence asking
    // for 999 page ejects, ~2.1 s of raster copying at 300 dpi, all inside a
    // single UI frame — and it blows past PrinterHistory's `kMaxPending`
    // assumption (8 sheets in flight) on the way. The paced catch-up path in
    // tick() already budgets ejects for exactly this reason; Instant needs
    // the same budget, not an exemption from it.
    //
    // Only SHEETS are budgeted, not bytes: Instant's contract is "skip the
    // mechanism delay", and 16 KiB of glyphs is ~13 ms, which is the frame
    // cost the user asked for. An eject is ~0.5 ms of page-raster memcpy
    // EACH, so hundreds of them is not.
    // …but only on the automatic path. "Print now" is one deliberate click,
    // not something that repeats sixty times a second, and a flush that
    // silently leaves 967 pages on the platen is the worse failure.
    const size_t sheetBudget = sheetsEjected_ + kCatchUpSheets;
    auto spent = [&] { return budgetSheets && sheetsEjected_ >= sheetBudget; };

    // What a partly-expanded repeat still owes comes off the head first —
    // it was asked for before anything queued behind it.
    while (repeatRemaining_ > 0 && !spent() && !bufferHolds()) printRepeatUnit();
    while (pendingHead_ < pending_.size() && !spent() && !bufferHolds()) {
        acceptByte(pending_[pendingHead_++]);
        while (repeatRemaining_ > 0 && !spent() && !bufferHolds()) printRepeatUnit();
    }

    if (busy()) {
        // Budget spent with work still owed. Leave it armed so the next
        // tick() picks it up — under Instant that is this function again,
        // under a paced speed it is the un-paced catch-up drain, which is
        // the closer of the two to what "print it now" asked for.
        catchUp_ = true;
        compactPending();
        return;
    }
    pending_.clear();
    pendingHead_ = 0;
    credit_      = 0;
    catchUp_     = false; // nothing left to catch up on
}

double ImageWriter::byteCost(uint8_t ch) const
{
    if (speed_ == Speed::Instant) return 0.0;

    // The rate of the face that FIRES (effectiveQuality): [B] OM Table C-1
    // p. 84 / TR p. 184, "Draft 250 cps, Correspondence 180 cps, NLQ 45
    // cps" (TR p. 39 the same), and "The printer runs at half speed during
    // boldface printing" (TR p. 52; p. 107 for graphics). A single-face head
    // has one speed. The host's Speed setting multiplies the result.
    const IwModelProfile& mp = modelProfile();
    const Quality face = effectiveQuality();
    // Epson: [B] FX Series vol. 1 p. 67 (page image), Emphasized, Double-Strike
    // and Proportional print "in Half-Speed"; MX-80 Type II p. 65, 40 cps.
    const uint16_t slow = mp.lineage == IwLineage::CItoh ? kStyleBold
                        : mp.lineage == IwLineage::EscP ? kStyleBold | kStyleDoubleStrike : 0;
    const double half = (effectiveStyle() & slow) ? 0.5 : 1.0;
    double cps = mp.draftCps;
    if (mp.qualityTiers)
        cps = face == Quality::NLQ ? mp.nlqCps
            : face == Quality::Correspondence ? kCorrespondenceCps : mp.draftCps;
    cps *= half * speedMultiplier();

    // Bit-image data: the byte is a dot column (or a third of one on the
    // LQ's 24-pin pitches), not a glyph. Same head, half the sweep rate.
    if (bitGraph_.remBytes > 0) {
        // Past the right margin the carriage is against the stop and the
        // column is discarded (printBitGraph), so it costs no head travel.
        // Charging for it is what made an over-long `ESC V`/`ESC U` run hold
        // the guest's BUSY line for tens of emulated seconds printing nothing.
        if (curX_ >= rightMargin_ && !graphicsWrap()) return 0.0;
        // Graphics owe nothing to the font: the draft carriage, halved in
        // bold, times the host's multiplier.
        const double gfxIps = mp.draftCps * half * speedMultiplier() / kQuotedCpi;
        const double colsPerSec = bitGraph_.horizDens *
            (bitGraph_.ips > 0.0 ? bitGraph_.ips * speedMultiplier() : gfxIps * 0.5);
        const double perColumn  = (colsPerSec > 0.0) ? 1.0 / colsPerSec : 0.0;
        const uint8_t perCol    = bitGraph_.bytesColumn ? bitGraph_.bytesColumn : 1;
        const bool    wide      = (style_ & kStyleDoubleWidth) &&
                                  mp.lineage == IwLineage::CItoh;   // two columns a byte
        return (wide ? 2.0 : 1.0) * perColumn / perCol;
    }

    // Mid-escape-sequence bytes (the command letter and its ASCII digit
    // parameters) never move the mechanism — they land in a register. The
    // Epson / Diablo binary parameters too: a parameter of 12 used to be
    // charged a form-feed slew, so every `ESC A 12` held the drain (and a
    // Grappler+'s BUSY) for ~2.2 s. So are DATA streams the parser swallows
    // whole — a custom-font download, a skipped ESC/P body, an
    // `ESC D`/`B`/`b` list: their $0C/$0A/$0D bytes were charged a slew, a
    // line feed or a return each (bug hunt 2026-11-07; [B] ImageWriter II
    // Technical Reference ch. 7: download data are dot columns).
    if (escSeen_ || fsSeen_ || numParam_ < neededParam_ ||
        epsonNeed_ > 0 || diabloNeed_ > 0 || customLoad_ != CustomLoad::Off ||
        epsonSkip_ > 0 || epsonListCmd_ != 0 || vfuPhase_ != 0)
        return 0.0;

    switch (ch & 0x7F) {
        case 0x0D: {   // CR — carriage back to the left margin
            // Draft is bidirectional (the head prints on the return
            // sweep), so a CR costs only the direction change; NLQ is
            // unidirectional and pays the full slew back — at the carriage's
            // slew, the draft rate, not at the 45 cps it prints at: the head
            // returns without printing. [F] both, as above.
            const double slewIps = mp.draftCps * speedMultiplier() / kQuotedCpi;
            // ESC > asks for the same return pass in every face ([B] TR
            // p. 63-64, Table 5-5: "Unidirectional printing").
            double t = (face == Quality::NLQ || unidirectional_)
                     ? std::max(0.0, curX_ - leftMargin_) / slewIps
                     : 0.02;
            // Paper transport time is positive in both directions (ESC r
            // makes lineSpacing_ negative; a negative cost *credited* the
            // pacing budget and dumped the whole queue in one frame).
            if (autoFeedActive()) t += std::fabs(lineSpacing_) / modelProfile().feedIps;
            return t;
        }
        case 0x0A:     // LF — one line of paper transport
            return std::fabs(lineSpacing_) / modelProfile().feedIps;
        case 0x0C:     // FF — slew to the next top of form
            return std::max(0.0, pageHeightIn_ - curY_ + topMargin_) / modelProfile().feedIps;
        default:
            break;
    }
    if ((ch & 0x7F) < 0x20) return 0.0;        // other control codes
    return 1.0 / cps;                          // one printed character
}

double ImageWriter::nextUnitCost() const
{
    // An outstanding repeat byte is a unit of work that consumes no input
    // byte, so it — not `pending_[pendingHead_]` — is what the drain (advance, through nextUnitNeed) has to price when one
    // is pending.
    if (repeatRemaining_ > 0) return byteCost(repeatPat_[repeatPatPos_]);
    if (pendingHead_ < pending_.size()) return byteCost(pending_[pendingHead_]);
    return 0.0;
}

void ImageWriter::setTimebase(double hz)
{
    if (std::isfinite(hz) && hz >= 1000.0 && hz <= 1.0e9) timebaseHz_ = hz;
}

int64_t ImageWriter::cyclesFor(double seconds) const
{
    // At least one cycle a unit, so no stream of free units (escape
    // parameters, columns past the margin — `ESC V 9999` floods) is ever
    // unbounded work at one instant; at most kMaxUnitSeconds.
    if (!(seconds > 0.0)) return 1;
    const double s = std::min(seconds, kMaxUnitSeconds);
    return std::max<int64_t>(1, std::llround(s * timebaseHz_));
}

int64_t ImageWriter::unpacedUnitCycles() const
{
    // Catch-up runs the head flat out: 16 KiB of work per 60th of a second
    // (kCatchUpBytes per frame, the budget the per-tick drain used to have).
    // Instant has no mechanism delay at all.
    if (!catchUp_) return 0;
    return std::max<int64_t>(1, static_cast<int64_t>(
        std::ceil(timebaseHz_ / (60.0 * static_cast<double>(kCatchUpBytes)))));
}

int64_t ImageWriter::ejectCycles() const
{
    // An eject copies a whole page raster: kCatchUpSheets per 60th of a
    // second while the mechanism is not paced (catch-up, Instant).
    return std::max<int64_t>(1, static_cast<int64_t>(
        std::ceil(timebaseHz_ / (60.0 * static_cast<double>(kCatchUpSheets)))));
}

int64_t ImageWriter::nextUnitNeed() const
{
    // Paced: the head's time for the next unit. Unpaced (catch-up or
    // Instant): the unit's own price plus room for an eject, so however a
    // span of time is cut, no more than kCatchUpSheets sheets leave per
    // 60th of a second.
    if (catchUp_ || speed_ == Speed::Instant) return unpacedUnitCycles() + ejectCycles();
    return cyclesFor(nextUnitCost());
}

uint64_t ImageWriter::cyclesUntilNextUnit() const
{
    // Out of paper or deselected nothing happens until the user acts: no event.
    if (!busy() || bufferHolds()) return kNoUnit;
    const int64_t need = nextUnitNeed();
    return credit_ >= need ? 0 : static_cast<uint64_t>(need - credit_);
}

void ImageWriter::advance(uint64_t cycles)
{
    // In the MACHINE's time, counted in cycles of `timebaseHz_` (the beam's
    // crystal, PrinterMechanism.h). Integer credit, no cap, no per-call
    // budget: advancing by a then b is advancing by a+b, so the host's
    // pacing or the UI's lock changes nothing in what is printed by a given
    // emulated cycle (the host-pacing law). A paused machine banks nothing,
    // and a unit is never dearer than kMaxUnitSeconds.
    if (!busy()) {
        pending_.clear();
        pendingHead_ = 0;
        // Idle printer: the next job starts fresh — once the paper the last
        // unit moved has finished moving (a debt advance left below 0).
        const int64_t add = static_cast<int64_t>(std::min<uint64_t>(cycles, uint64_t{1} << 50));
        credit_ = credit_ < 0 ? std::min<int64_t>(0, credit_ + add) : 0;
        catchUp_     = false;
        return;
    }
    // Out of paper or deselected the mechanism stands still and banks
    // nothing: the buffer waits for SELECT (bufferHolds).
    if (bufferHolds()) { credit_ = 0; return; }
    const uint64_t add = std::min<uint64_t>(cycles, uint64_t{1} << 50);
    traceCycles_ += add;
    traceClock_ = static_cast<double>(traceCycles_) / timebaseHz_;
    credit_ += static_cast<int64_t>(add);

    while (busy()) {
        if (bufferHolds()) { credit_ = 0; break; }  // out of paper / deselected: it waits
        const bool unpaced = catchUp_ || speed_ == Speed::Instant;
        const int64_t need = nextUnitNeed();
        if (credit_ < need) break;
        const size_t sheetsBefore = sheetsEjected_;
        const double headBefore = formTopAbs_ + curY_;
        const double priced = unpaced ? 0.0 : std::min(nextUnitCost(), kMaxUnitSeconds);
        // Paced: the unit's own time. Unpaced: its price, and an eject's for
        // each sheet it retired (known only once it ran — a line feed past
        // the bottom margin ejects as surely as a form feed).
        credit_ -= unpaced ? unpacedUnitCycles() : need;
        // A repeat byte the previous unit left outstanding comes before the
        // next input byte — the run is what the head is busy with.
        if (repeatRemaining_ > 0) printRepeatUnit();
        else                      acceptByte(pending_[pendingHead_++]);
        // What the unit really did, charged after it ran. A command whose
        // LAST parameter byte moves the paper (ESC f 1 255, ESC J n, US ?)
        // was priced as that byte — nothing — and ESC A 85 ESC f 1 255 fed
        // 301 inches and 27 sheets in a microsecond of machine time; an
        // unpaced unit that retired many sheets paid for one (bug hunt
        // 2026-12-09). Credit may go negative: the head is then busy.
        if (unpaced) {
            credit_ -= ejectCycles() * static_cast<int64_t>(sheetsEjected_ - sheetsBefore);
        } else {
            const double moved = formTopAbs_ + curY_ - headBefore;
            const double owed = moved / modelProfile().feedIps - priced;
            if (owed > 1e-9)
                credit_ -= std::llround(std::min(owed, kMaxMotionSeconds) * timebaseHz_);
        }
    }
    if (!busy()) {
        // A debt survives the empty queue: the last unit's paper is still
        // moving, and a job ending in ESC f 1 255 was otherwise free (bug
        // hunt 2026-12-09, round 2).
        credit_ = std::min<int64_t>(credit_, 0);
        catchUp_ = false;
    }
    compactPending();
}

void ImageWriter::tick(double seconds)
{
    // Seconds of mechanism time, for tests and tools that drive a printer
    // with no machine. The fractional cycle is carried, so many small ticks
    // sum to the same cycles as one large one.
    if (!(seconds > 0.0)) { advance(0); return; }
    const double c = seconds * timebaseHz_ + tickFraction_;
    const double whole = std::floor(c);
    tickFraction_ = c - whole;
    advance(static_cast<uint64_t>(whole));
}

// ─────────────────────────────────────────────────────────────────────────
// Bit-image graphics ([D] imagewriter.cpp:1432-1603 @ d0d70958)
// ─────────────────────────────────────────────────────────────────────────

void ImageWriter::setupBitImage(uint8_t dens, uint32_t numCols)
{
    if (dens > 15) return;              // reference logs and drops

    bitGraph_.horizDens   = kBitImageHorizDpi[dens];
    bitGraph_.swallow     = false; bitGraph_.ips = 0.0;
    bitGraph_.vertDens    = (dens < 8) ? 72 : 216;
    bitGraph_.adjacent    = true;
    bitGraph_.bytesColumn = (dens < 8) ? 1 : 3;
    bitGraph_.remBytes    = numCols * bitGraph_.bytesColumn;
    bitGraph_.readBytesColumn = 0;
    bitGraph_.msbTop      = false;      // C. Itoh: bit 0 is the top dot

    if (trace_) {
        traceFlushRow();
        std::fprintf(trace_,
            "[%8.3f] GFX  %u dpi x %u dpi, %u columns, %u byte%s/column "
            "(%u data bytes follow) at %.2f\"\n",
            traceClock_, bitGraph_.horizDens, bitGraph_.vertDens, numCols,
            bitGraph_.bytesColumn, bitGraph_.bytesColumn == 1 ? "" : "s",
            bitGraph_.remBytes, curX_);
    }
}

void ImageWriter::printBitGraph(uint8_t ch)
{
    // [B] FX-80 (1983) p. 150, FX Series vol. 1 Fig. 11-6. In ESC ^
    // only D7 of byte two fires wire nine, for sound and both raster paths.
    if (bitGraph_.bytesColumn == 2 && bitGraph_.readBytesColumn == 1) ch &= 0x80;
    // [B] FX-80 Fig. 13-1, ESC/P R-68. Retract only pins actually fired.
    if (!bitGraph_.adjacent) ch &= ~bitGraph_.column[0];
    bitGraph_.column[bitGraph_.readBytesColumn++] = ch;
    --bitGraph_.remBytes;

    // Only paint once a whole column has arrived.
    if (bitGraph_.readBytesColumn < bitGraph_.bytesColumn) return;

    // The carriage stops at the right margin, in graphics too (DEV.md § ImageWriter
    // II printer): a long run used to walk `curX_` off the sheet and charge
    // BUSY for columns that never reached the paper. `rightMargin_` is the
    // 8-inch line from home ([B] TR p. 184 "Printed Line Length: 8 inches
    // maximum"), or the paper edge if narrower. DISCARDED, not wrapped.
    // [C] IW II ROM (RealDeuce/iw2analysis @ d05862c0, iw2_upd7810_full.lst,
    // bytes re-read as uPD7807 code): the column loop at $3365 compares the
    // head with the right bound $AA60; at the bound $3387 flushes the line,
    // then $343C-$3446 reads and drops each remaining byte of the count. The
    // automatic carriage return of TR p. 63 does not make the rest overprint.
    // Not seen on a real printer: an `ESC G 1300` at 160 dpi would show it.
    // [C] The ImageWriter I's ROM ($0BFB-$0C0F) prints the line and goes on with
    // the rest on the next one, the paper fed if A-6 is closed ($03FA-$0402).
    // The bound is its 8-inch line; on narrower paper the excess is dropped ([F] on a real one).
    if (graphicsWrap() && curX_ >= rightMargin_ - 1e-9) wrapFullLine(0, 0.0);
    if (curX_ >= rightMargin_) {
        curX_ = rightMargin_;          // parked against the stop, not past it
        bitGraph_.readBytesColumn = 0;
        return;
    }

    if (sound_) {
        int pins = 0;
        for (uint8_t i = 0; i < bitGraph_.bytesColumn; ++i) {
            uint8_t v = bitGraph_.column[i];
            while (v) { pins += (v & 1); v = static_cast<uint8_t>(v >> 1); }
        }
        if (pins) sound_->strike(pins);
    }

    if (bitGraph_.swallow) {                 // eaten, not printed
        bitGraph_.readBytesColumn = 0;
        return;
    }

    const double oldY  = curY_;
    const double dotH  = 1.0 / bitGraph_.vertDens;
    const double dotW  = 1.0 / bitGraph_.horizDens;
    // [B] TR p. 107: "In double-width mode, the ImageWriter II prints two
    // identical columns of dots for every byte of data ... In boldface mode
    // the ImageWriter II prints each dot in the graphics pattern twice with
    // a small shift of position" (also p. 52) — both set BEFORE the graphics
    // command. Bold widens the dot as on text (renderGlyph).
    const bool   ci    = modelProfile().lineage == IwLineage::CItoh;
    const double colW  = (ci && (style_ & kStyleDoubleWidth)) ? 2.0 * dotW : dotW;
    const double inkW  = (ci && (style_ & kStyleBold)) ? colW + 0.5 * dotW : colW;

    // ESC t shifts the LQ column down by n/216 in ([D] imagewriter.cpp:1574-1577 @ d0d70958).
    if (printRes_ > 7 && verticalDot_ != 0)
        curY_ += static_cast<double>(verticalDot_) / bitGraph_.vertDens;

    // Round dots: the column a byte at a time (ImageWriter_Paper.cpp); a
    // byte it cannot lay (the edge of the sheet) goes dot by dot, in the
    // same walk as the loop below.
    const double wire = dotShape_ == DotShape::Round ? wireDiameterIn() : 0.0;
    if (wire > 0.0) {
        const unsigned left = strikeColumn(curX_, curY_, bitGraph_.column, bitGraph_.bytesColumn,
                                           bitGraph_.msbTop, inkW, dotW, dotH, wire);
        for (uint8_t i = 0; i < bitGraph_.bytesColumn && left; ++i)
            for (int b = 0; b < 8; ++b) {
                const unsigned mask = bitGraph_.msbTop ? (0x80u >> b) : (1u << b);
                if ((left & (1u << i)) && (bitGraph_.column[i] & mask))
                    fillDots(curX_, curY_, inkW, dotH, dotW, dotH);
                curY_ += dotH;
            }
    } else {
        for (uint8_t i = 0; i < bitGraph_.bytesColumn; ++i) {
            // C. Itoh packs pin 1 (top) in bit 0; Epson ESC/P packs it in bit 7.
            // Walking the wrong way mirrors every image vertically in 8-pixel
            // stripes — which still looks like a picture, so it is pinned by a
            // round trip rather than by eye.
            for (int b = 0; b < 8; ++b) {
                const unsigned mask = bitGraph_.msbTop ? (0x80u >> b) : (1u << b);
                if (bitGraph_.column[i] & mask) fillDots(curX_, curY_, inkW, dotH, dotW, dotH);
                curY_ += dotH;
            }
        }
    }

    curY_ = oldY;
    bitGraph_.readBytesColumn = 0;
    curX_ += colW;
    if (std::fabs(curX_ - rightMargin_) < 1e-10) curX_ = rightMargin_; // accumulated fractions of a dot
}

// ─────────────────────────────────────────────────────────────────────────
// Command interpreter ([D] imagewriter.cpp:497-1217 @ d0d70958; deviations noted below)
// ─────────────────────────────────────────────────────────────────────────

bool ImageWriter::processCommandChar(uint8_t ch)
{
    // The Epson speaks a different grammar over the same mechanism. Routed
    // here rather than inside the switch below because the two command sets
    // COLLIDE: ESC G is graphics on the C. Itoh and double-strike on the
    // Epson, ESC A is 1/6 in spacing on one and n/72 in on the other.
    switch (modelProfile().lineage) {
    case IwLineage::EscP:   return processEpsonChar(ch);
    case IwLineage::Diablo: return processDiabloChar(ch);
    // PostScript is intercepted upstream; anything arriving here is a job
    // that missed the interception, and printing it as text is the
    // diagnosable outcome (see IwModel::LaserWriterPostScript).
    case IwLineage::PostScript: return false;
    case IwLineage::CItoh:  break;
    }

    // "The previous byte was a CR we line-fed for" — only an LF landing
    // immediately after one counts as the guest supplying its own feed.
    const bool wasCrFed = crJustFed_;
    crJustFed_ = false;
    const bool wasCr = prevCr_;
    prevCr_ = false;
    // A-7 open ("Only CR causes printing", Table 6-1): LF and FF "function
    // only when used immediately following a carriage return" ([B] TR p. 35).
    const bool lfFfLive = (switcha_ & kSwitchAPrintOnLfFf) || wasCr;

    if (vfuPhase_ && vfuByte(ch)) return true;     // GS … RS (ImageWriter_CItoh.cpp)
    if (bsPending_ && overstrikeByte(ch)) return true;

    // ── Phase 0: US n — the byte after US IS the count ──────────────────
    //
    // The byte after US encodes the line count or VFU channel.
    // Table 5-11 gives $31–$3F for 1–15 lines on ImageWriter II.
    if (fsSeen_) {
        fsSeen_   = false;
        escSeen_  = false;
        escCmd_   = 0;
        numParam_ = neededParam_ = 0;
        // [C] IW II ROM $3748 (RealDeuce/iw2analysis @ d05862c); [B] C. Itoh 8510A p. 59: bit 4
        // set = feed the low nibble's count, clear = a channel (usChannel); the carriage returns.
        const int n = (ch & 0x10) ? (ch & 0x0F) : 0;
        if (trace_) traceEvent("CMD  US  %c ($%02X)  feed %d line%s",
                               (ch >= 0x20 && ch < 0x7F) ? ch : '?', ch, n,
                               n == 1 ? "" : "s");
        for (int i = 0; i < n; ++i) lineFeed();
        if (n || (!(ch & 0x10) && usChannel(ch & 0x0F))) curX_ = leftMargin_;
        beginLine();
        return true;
    }

    // ── Phase 1: the byte right after ESC selects the command ───────────
    if (escSeen_) {
        escCmd_ = ch;
        escSeen_ = fsSeen_ = false;
        numParam_ = 0;
        if (prowriterEsc(ch) || modelIgnoresEsc(ch)) { escCmd_ = 0; neededParam_ = 0; return true; }
        escCmd_ = ch;

        switch (escCmd_) {
        case 0x21: case 0x22: case 0x24: case 0x26: case 0x2b: case 0x2e:
        case 0x27: case 0x2a: case 0x2d: case 0x49:
        case 0x30: case 0x31: case 0x32: case 0x33: case 0x34:
        case 0x35: case 0x36: case 0x3c: case 0x3e: case 0x3f:
        case 0x41: case 0x42: case 0x45: case 0x4d: case 0x4e:
        case 0x4f: case 0x50: case 0x51: case 0x57: case 0x58:
        case 0x59: case 0x63: case 0x65: case 0x66: case 0x6b:
        case 0x6d: case 0x6e: case 0x6f: case 0x70: case 0x71:
        case 0x72: case 0x76: case 0x77: case 0x78: case 0x79:
        case 0x7a:
            neededParam_ = 0;
            break;
        case 0x3d:  // ESC = n  internal font ID
        case 0x40:  // ESC @ n  select output bin
        case 0x4b:  // ESC K n  select printing colour
        case 0x61:  // ESC a n  select font
        case 0x6c:  // ESC l n  insert CR before LF/FF
        case 0x73:  // ESC s n  intercharacter space
        case 0x74:  // ESC t n  shift printing down n/216 in
            neededParam_ = 1;
            break;
        case 0x44:  // ESC D nn  close (set) soft switches
        case 0x54:  // ESC T nn  line spacing nn/144 in
        case 0x5a:  // ESC Z nn  open (clear) soft switches
            neededParam_ = 2;
            break;
        case 0x4c:  // ESC L nnn  left margin at column nnn
        case 0x67:  // ESC g nnn  graphics, nnn*8 data bytes
        case 0x75:  // ESC u nnn  add one tab stop
            neededParam_ = 3;
            break;
        case 0x28:  // ESC ( nnn,  set horizontal tabs
            numHorizTabs_ = 0;
            [[fallthrough]];
        case 0x29:  // ESC ) nnn,  delete horizontal tabs
        case 0x43:  // ESC C nnnn  hi-res graphics
        case 0x47:  // ESC G nnnn  graphics
        case 0x46:  // ESC F nnnn  head nnnn dots from left margin
        case 0x48:  // ESC H nnnn  page length nnnn/144
        case 0x53:  // ESC S nnnn  graphics
        case 0x52:  // ESC R nnn c repeat character
        case 0x68:  // ESC h nnnn  head nnnn hi-res dots from left margin
            neededParam_ = 4;
            break;
        case 0x56:  // ESC V nnnn c   repeat dot column
            neededParam_ = 5;
            msb_ = 255;
            break;
        case 0x55:  // ESC U nnnn abc repeat hi-res dot column
            neededParam_ = 7;
            msb_ = 255;
            break;
        default:
            // [B] TR p. 6 (read on the page image): "If the first character
            // after an ESC character is not a legitimate command identifier,
            // both it and the ESC are ignored by the printer" — a control
            // byte included. [C] The same in the ROM listing (iw2analysis @
            // d05862c0, 0x2C07 loads the default handler 0x368B, a bare RET).
            neededParam_ = 0;
            escCmd_      = 0;
            return true;
        }

        if (neededParam_ > 0) return true;
    }

    // ── Phase 2: accumulate parameters ──────────────────────────────────
    if (numParam_ < neededParam_) {
        if (badCountByte(ch)) return true;             // ImageWriter_CItoh.cpp
        params_[numParam_++] = ch;
        if (numParam_ < neededParam_) return true;
    }
    if (escCmd_ == 0) {
        // ── Phase 3: bare control codes ─────────────────────────────────
        // CR, LF and FF print the line: the next one starts after them,
        // whichever way the case below returns (ImageWriter_LineBuffer.cpp).
        struct LineEnd { ImageWriter* w; ~LineEnd() { if (w) w->beginLine(); } }
        lineEnd{ (ch == 0x0D || ch == 0x0A || ch == 0x0C || ch == 0x0B) ? this : nullptr };
        switch (ch) {
        case 0x00: return true;                 // NUL ignored
        case 0x07: return true;                 // BEL
        case 0x08: {                            // BS
            // [B] 8510A p. 42 (page image): "Effective only in incremental print
            // mode"; the NEC supplement p. 31 the same.
            if (isProwriter() && !incremental_) return true;
            if (model_ == IwModel::ImageWriterI) { bsPending_ = true; return true; }
            const double step = (hmi_ > 0.0) ? hmi_ : 1.0 / actcpi_;
            if (curX_ - step >= leftMargin_) curX_ -= step;
            return true;
        }
        case 0x09: {                            // HT
            // NEAREST stop to the right, not the farthest. The reference
            // ([D] imagewriter.cpp:1132-1143 @ d0d70958) keeps overwriting `moveTo` as it
            // scans, so it lands on the LAST stop past the head — with
            // stops at 10/20/30 chars the first TAB jumped to 30 and every
            // later TAB was a no-op, which turns any columnar report into
            // one ragged column. A deliberate deviation from the
            // reference, matching [B] the ImageWriter II Tech. Ref. p. 65-66.
            double moveTo = -1.0;
            for (uint8_t i = 0; i < numHorizTabs_; ++i)
                if (horiztabs_[i] > curX_ &&
                    (moveTo < 0.0 || horiztabs_[i] < moveTo))
                    moveTo = horiztabs_[i];
            if (moveTo > 0.0 && moveTo < rightMargin_) curX_ = moveTo;
            return true;
        }
        case 0x0b:                              // VT
            if (lfFfLive) verticalTab();        // ImageWriter_CItoh.cpp
            return true;
        case 0x0c:                              // FF
            if (!lfFfLive) return true;
            if (crBeforeLf_) curX_ = leftMargin_;   // same insertion as LF
            newPage(true, true);
            return true;
        case 0x0d:                              // CR
            curX_ = leftMargin_;
            prevCr_ = true;
            // The guest's A-8 (ESC D / ESC Z) is obeyed only with the switch
            // set by the user (On / Off), as on the real printer — closed, a
            // guest LF after is a real second feed. In Auto, POM2's guess, it
            // is recorded, not obeyed ([B] TR p. 32; DEV § ImageWriter II).
            if (feedMode_ != AutoFeed::Auto && guestA8_ >= 0) {
                if (guestA8_ == 1) lineFeed();
                return true;
            }
            if (!autoFeedActive()) return true;
            lineFeed();
            crJustFed_ = true;    // an LF right after this one is the
            return true;          // guest's own — see the LF case
        case 0x0a:                              // LF
            if (wasCrFed) {
                // CR+LF from the guest: it manages its own line feeds, so
                // the feed the CR just did was ours to give and this LF
                // would double-space. Swallow it — and in Auto mode stop
                // feeding on CR at all from here on, which is what lets a
                // colour driver overprint its passes (Print Shop puts a
                // bare CR between its yellow/cyan/magenta passes).
                if (feedMode_ == AutoFeed::Auto && !feedLatchedOff_) {
                    feedLatchedOff_ = true;
                    if (trace_)
                        traceEvent("auto line-feed OFF — the guest sent its "
                                   "own LF after a CR");
                }
                return true;
            }
            if (!lfFfLive) return true;
            // [B] TR pp. 75-76: after a line feed "The printer is set to
            // start the next line at the left margin", unless `ESC l 1`
            // turned the insertion off. POM2 advanced the paper without
            // touching the carriage, so text ended with bare LFs came out
            // as a staircase.
            if (crBeforeLf_) curX_ = leftMargin_;
            lineFeed();
            return true;
        case 0x0e:                              // SO  double width on
            style_ |= kStyleDoubleWidth;  updateMetrics(); return true;
        case 0x0f:                              // SI  double width off
            style_ &= ~kStyleDoubleWidth; updateMetrics(); return true;
        case 0x11: return true;                 // DC1: acceptByte (soft select)
        case 0x12:                              // DC2 cancel condensed
            hmi_ = -1.0;
            style_ &= ~kStyleCondensed;   updateMetrics(); return true;
        case 0x13:                              // DC3 deselect printer
            softSelectByte(ch);                 // ImageWriter_LineBuffer.cpp
            return true;
        case 0x14: return true;                 // DC4
        case 0x18:                              // CAN (ImageWriter_LineBuffer.cpp);
            if (!incremental_) cancelLine();    // ignored in incremental mode, 8510A p. 42
            return true;
        case 0x1b: escSeen_ = true;  return true;   // ESC
        case 0x1d: vfuBegin();       return true;   // GS
        case 0x1f: fsSeen_  = true;  return true;   // US
        // An unassigned control is ignored, not drawn as CP437 art.
        // [B] 8510A manual p. 43 (page image): ignored. [A] A blank cell on the NEC's printout.
        // [C] ImageWriter I ROM $04A9-$04AC drops it too.
        case 0x7f: return model_ == IwModel::Prowriter8510A || model_ == IwModel::ImageWriterI;
        default:   return ch < 0x20;            // printable from $20 up
        }
    }

    // ── Phase 4: execute the completed command ──────────────────────────
    if (trace_) traceCommand();
    // Several commands take their parameters as ASCII digit strings with
    // leading spaces; normalise those to '0' the way the reference does.
    // Unlike the reference (which blanket-converts params[0..3]) the count
    // is the number of *digit* positions, so `ESC R nnn ' '` still repeats
    // a space instead of printing zeros.
    auto spacesToZeros = [&](int digits) {
        for (int i = 0; i < digits && i < 20; ++i)
            if (params_[i] == ' ') params_[i] = '0';
    };
    auto param3 = [&]() {
        return paramDigit(params_[0]) * 100 + paramDigit(params_[1]) * 10 +
               paramDigit(params_[2]);
    };
    auto param4 = [&]() {
        return paramDigit(params_[0]) * 1000 + paramDigit(params_[1]) * 100 +
               paramDigit(params_[2]) * 10 + paramDigit(params_[3]);
    };
    // A tab stop is measured from the LEFT MARGIN and numbered from 1 —
    // unlike a margin, which is measured from position 0 and numbered from 0:
    // "Margin position column numbers start with 000, while tab position
    // column numbers start with 001. Thus, for example, a margin setting of 5
    // starts each line at the same position as a tab setting of 6." ([B]
    // ImageWriter II Tech. Ref. p. 66; Table 5-8 gives the 001-nnn ranges per
    // pitch). POM2 measured them from the paper edge and zero-based, so the
    // moment a job moved the left margin right, every low stop landed to the
    // LEFT of the head and HT became a silent no-op — one ragged column
    // again, from a different direction than the nearest-stop bug.
    // The DMP's proportional tabs are "based on a pitch of 10 characters per
    // inch" in ESC p too ([B] its manual p. 55, text).
    auto tabStop = [&]() {
        const bool dmp = model_ == IwModel::AppleDMP && (style_ & kStyleProp);
        return leftMargin_ + (param3() - 1.0) / (dmp ? 10.0 : columnCpi());
    };

    switch (escCmd_) {
    case 0x61: {                                // ESC a n  select quality
        // Table 4-1: 0 = correspondence, 1 = draft, 2 = NLQ. Tolerates the
        // ASCII digit and the raw value, as the real firmware does.
        // A single-face head has no tiers, so the parameter is consumed (see
        // the ignored-command list) and the quality stays pinned.
        if (!modelProfile().qualityTiers) break;
        const uint8_t sel = static_cast<uint8_t>(params_[0] & 0x0F);
        if      (sel == 1) quality_ = Quality::Draft;
        else if (sel == 2) quality_ = Quality::NLQ;
        else               quality_ = Quality::Correspondence;
        if (sound_) sound_->printQuality(static_cast<int>(quality_));
        break;
    }

    case 0x73:                                  // ESC s n  intercharacter space
        // "To set spacing between characters from zero to nine dots in both
        // proportional pitches, use ESC s n, where n represents an ASCII
        // character from 0 to 9 that specifies the number of dot spaces."
        // ([B] ImageWriter II Tech. Ref. p. 48, page image.) A *dot* is the pitch's
        // own dot, not a constant: Table 5-2 (p. 60) lists the two proportional
        // pitches as "144 dpi (Pica)" and "160 dpi (Elite)", which is exactly
        // what `ESC p` / `ESC P` put in `definedUnit_`. POM2 divided by a
        // flat 120, so every proportional line came out 20 % (Pica) to 33 %
        // (Elite) too wide per space — which is precisely the number a
        // justifying driver has computed its line width from.
        // [C] ImageWriter I ROM $0849, $07F4-$07FC: kept in a fixed pitch for the next ESC p / P.
        propDots_ = model_ == IwModel::ImageWriterI ? static_cast<uint8_t>(paramDigit(params_[0])) : uint8_t{0};
        if (style_ & kStyleProp) {
            const double unit = (definedUnit_ > 0.0) ? definedUnit_ : 144.0;
            extraIntraSpace_ = paramDigit(params_[0]) / unit;
            updateMetrics();
        }
        break;

    case 0x46: {                                // ESC F nnnn  absolute X
        spacesToZeros(4);
        const double unit = definedUnit_ < 0 ? 72.0 : definedUnit_;
        const double newX = leftMargin_ + param4() / unit;
        if (newX > curX_ && newX <= rightMargin_) curX_ = newX;   // rightward only: [C] IW II ROM $32CF; [B] TR p. 121
        break;
    }
    case 0x68: {                                // ESC h nnnn  absolute hi-res X
        spacesToZeros(4);
        const double unit = definedUnit_ < 0 ? 72.0 : definedUnit_ * 2.0;
        const double newX = leftMargin_ + param4() / unit;
        if (newX > curX_ && newX <= rightMargin_) curX_ = newX;   // rightward only, as ESC F
        break;
    }

    case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: {
        // `ESC m` (m = '1'..'6') INSERTS m dot spaces once, here, between the
        // two characters it sits between — it is not a mode. [B] Tech. Ref.
        // p. 48 (page image) is explicit on both halves: "To put extra spaces between individual
        // characters, use ESC m, where m represents an ASCII numeral from 1
        // to 6 corresponding to the number of dot spaces to be inserted", the
        // worked example is "one dot space between each character but two
        // spaces between the 'e' and the 'W'" (ESC s 1 sets the former, ESC 1
        // adds the latter at one point in the word), and "if multiple ESC m
        // commands are sent, the effect is cumulative" — cumulative in the
        // gap, which a `curX_ +=` gives for free.
        //
        // Advance in pitch dots (Table 5-2), once. Changing
        // extraIntraSpace_ here would widen every later gap.
        if (style_ & kStyleProp) {
            const double unit = (definedUnit_ > 0.0) ? definedUnit_ : 144.0;
            curX_ = std::min(curX_ + (escCmd_ - '0') / unit, rightMargin_);
        }
        break;
    }

    case 0x47: case 0x53:                       // ESC G/S nnnn  graphics
        spacesToZeros(4);
        printRes_ &= ~8;
        setupBitImage(printRes_, static_cast<uint32_t>(param4()));
        break;
    case 0x43:                                  // ESC C nnnn  hi-res graphics
        spacesToZeros(4);
        printRes_ |= 8;
        setupBitImage(printRes_, static_cast<uint32_t>(param4()));
        break;
    case 0x67:                                  // ESC g nnn  graphics (*8)
        spacesToZeros(3);
        printRes_ &= ~8;
        setupBitImage(printRes_, static_cast<uint32_t>(param3()) * 8u);
        break;

    // ESC V / ESC U are ESC G / ESC C with the data bytes implied: nnnn
    // columns of one repeated pattern. Setting the bit image up ONCE for
    // the whole run (rather than per column, as the reference does) leaves
    // the outstanding bytes flowing through `printBitGraph`, which is what
    // prices them at the dot-column rate and lets the drain yield mid-run.
    // A stream of `ESC U 9999` used to cost 1.4 s inside one catch-up tick,
    // against 9 ms for the same backlog of plain text — see repeatPat_.
    case 0x56: {                                // ESC V nnnn c  repeat column
        spacesToZeros(4);
        printRes_ &= ~8;
        setupBitImage(printRes_, static_cast<uint32_t>(param4()));
        armRepeat(&params_[4], 1, bitGraph_.remBytes, true);
        break;
    }
    case 0x55: {                                // ESC U nnnn abc  hi-res repeat
        spacesToZeros(4);
        printRes_ |= 8;
        setupBitImage(printRes_, static_cast<uint32_t>(param4()));
        armRepeat(&params_[4], 3, bitGraph_.remBytes, true);
        break;
    }

    case 0x74:                                  // ESC t n  shift down n/216
        verticalDot_ = static_cast<uint8_t>(paramDigit(params_[0]));
        break;

    // Pitch selection — each also fixes the graphics density and the unit
    // used by ESC F / ESC h ([B] Technical Reference Table 4-5 p. 47, page image).
    case 0x6e: cpi_ =  9.0; printRes_ = 0; definedUnit_ =  72;
               style_ &= ~kStyleProp; extraIntraSpace_ = propDots_ = 0; updateMetrics(); break;
    case 0x4e: cpi_ = 10.0; printRes_ = 1; definedUnit_ =  80;
               style_ &= ~kStyleProp; extraIntraSpace_ = propDots_ = 0; updateMetrics(); break;
    case 0x45: cpi_ = 12.0; printRes_ = 2; definedUnit_ =  96;
               style_ &= ~kStyleProp; extraIntraSpace_ = propDots_ = 0; updateMetrics(); break;
    case 0x65: cpi_ = 13.4; printRes_ = 3; definedUnit_ = 107;
               style_ &= ~kStyleProp; extraIntraSpace_ = propDots_ = 0; updateMetrics(); break;
    case 0x71: cpi_ = 15.0; printRes_ = 4; definedUnit_ = 120;
               style_ &= ~kStyleProp; extraIntraSpace_ = propDots_ = 0; updateMetrics(); break;
    case 0x51: cpi_ = 17.0; printRes_ = 5; definedUnit_ = 136;
               style_ &= ~kStyleProp; extraIntraSpace_ = propDots_ = 0; updateMetrics(); break;
    // [B] TR p. 60 (Table 5-2 and text): "If elite proportional pitch is
    // selected, the margin setting is measured at 10 character positions to
    // the inch; with pica proportional pitch, it is measured at 9 to the
    // inch." The ranges agree — ESC L 000-071 in pica proportional and
    // 000-079 in elite (tabs 001-072 and 001-080, Table 5-8 p. 66) — and so
    // does the arithmetic: 144 and 160 dpi over a 16-dot cell give 9 and 10.
    // `cpi_` stays 10 and 12 because it is also the fallback advance and the
    // BS step; `columnCpi_` is what margins and tab stops are counted in.
    // `docs/audits/parite-imagewriter-2026-11-01.md`, constat 3.
    case 0x70: cpi_ = 10.0; columnCpi_ =  9.0; printRes_ = 6; definedUnit_ = 144;
               keptPropDots(); style_ |= kStyleProp;  updateMetrics(); break;
    case 0x50: cpi_ = 12.0; columnCpi_ = 10.0; printRes_ = 7; definedUnit_ = 160;
               keptPropDots(); style_ |= kStyleProp;  updateMetrics(); break;

    // [C] IW II $330F ignores T00. [B] So does the DMP: its 1983 manual p. 45
    // (page image) "the control code ESCAPE T00 is ignored", nn = 01 to 99; its
    // 1982 card gives 00-99 without a word on 00. NEC §13(15) and 8510A §7
    // allow 00–99. Preserve direction even across a zero-length feed.
    case 0x54: {
        const int nn = paramDigit(params_[0]) * 10 + paramDigit(params_[1]);
        const bool zeroAllowed = isProwriter();
        if (nn || (zeroAllowed && params_[0] == '0' && params_[1] == '0'))
            setLineSpacing(nn / 144.0);             // ImageWriter_CItoh.cpp
        break;
    }
    case 0x42: setLineSpacing(1.0 / 8.0); break; // ESC B
    case 0x41: setLineSpacing(1.0 / 6.0); break; // ESC A

    case 0x58: style_ |= kStyleUnderline;  break;   // ESC X
    case 0x59: style_ &= ~kStyleUnderline; break;   // ESC Y

    case 0x3c: unidirectional_ = false; break;  // ESC <  bidirectional (TR p. 64)
    case 0x3e: unidirectional_ = true;  break;  // ESC >  unidirectional: a return pass a line
    case 0x63: resetPrinter(true, true); break; // ESC c  soft reset, no paper motion

    case 0x48:                                  // ESC H nnnn  page length
        spacesToZeros(4);
        // [B] TR p. 61: "The range of nnnn is from 0001 to 9999" (in
        // 1/144 inch). A FORM length, not a sheet: one-inch labels give
        // eleven forms to a sheet, a 20-inch form spans two
        // (ImageWriter_Paper.cpp). `ESC H 0000` is outside the range and
        // ignored — it once set a zero-length page, so every line feed
        // ejected a sheet and a job blew the whole stack away in blanks;
        // now no form length can eject a sheet, only paper motion does.
        if (param4() >= 1) {
            pageHeightIn_ = param4() / 144.0;
            bottomMargin_ = pageHeightIn_;
            topMargin_    = 0.0;
            vfuDefault();
            updateSwitch();
        }
        break;

    case 0x21: style_ |= kStyleBold;  updateMetrics(); break;   // ESC !
    case 0x22: style_ &= ~kStyleBold; updateMetrics(); break;   // ESC "
    case 0x78: style_ |= kStyleSuperscript; break;              // ESC x
    case 0x79: style_ |= kStyleSubscript;   break;              // ESC y
    case 0x7a: style_ &= ~(kStyleSuperscript | kStyleSubscript); break; // ESC z
    case 0x77: style_ |= kStyleHalfHeight;  break;              // ESC w
    case 0x57: style_ &= ~kStyleHalfHeight; break;              // ESC W

    case 0x72: lineSpacing_ = -std::abs(lineSpacing_); break; // ESC r reverse
    case 0x66: lineSpacing_ = std::abs(lineSpacing_); break; // ESC f forward

    // [B] TR Table 4-1 p. 39: `ESC m` is "Same as ESC a 0" and `ESC M` is
    // "Same as ESC a 2", both added "to maintain compatibility with the
    // Apple Scribe printer". POM2 had implemented ESC a but left these two
    // as a "typeface variant" the manual does not describe.
    // `docs/audits/parite-imagewriter-2026-11-01.md`, constat 5.
    case 0x6d:                                  // ESC m  = ESC a 0
        if (modelProfile().qualityTiers) quality_ = Quality::Correspondence;
        if (sound_) sound_->printQuality(static_cast<int>(quality_));
        break;
    case 0x4d:                                  // ESC M  = ESC a 2
        if (modelProfile().qualityTiers) quality_ = Quality::NLQ;
        if (sound_) sound_->printQuality(static_cast<int>(quality_));
        break;
    case 0x3d: break;                           // internal font ID
    case 0x24: customFont_ = 0; mouseText_ = false; break;  // ESC $  standard ASCII + font
    case 0x26: mouseText_ = true; break;        // ESC &  MouseText at $40-$5F
    case 0x3f: queueIdentification(); break;   // ESC ?  ImageWriterSerialLink.h
    // [B] TR p. 74, Table 5-13 (read on the page image): ESC O "Paper-out
    // sensor off", ESC o "Paper-out sensor on (default)".
    case 0x4f: paperSensor_ = false; break;
    case 0x6f: paperSensor_ = true;  break;
    case 0x6b: break;                           // optional font
    case 0x6c:                                  // ESC l n  CR before LF/FF
        // [B] TR Table 5-14 p. 75: `ESC l 0` = "Insert CR before LF and FF
        // (default)", `ESC l 1` = no insertion. Accepts the ASCII digit and
        // the raw value, as the firmware does.
        crBeforeLf_ = (static_cast<uint8_t>(params_[0] & 0x0F) == 0);
        break;
    case 0x40: break;                           // output bin
    case 0x2d: case 0x2b: case 0x49: case 0x27: case 0x2a:
        execCustomCharEscape(static_cast<uint8_t>(escCmd_));   // ESC - + I ' *
        break;
    case 0x2e: break;                           // custom char width

    case 0x4c:                                  // ESC L nnn  left margin
        spacesToZeros(3);
        setLeftMarginColumn(param3(), columnCpi());   // ImageWriter_CItoh.cpp
        break;

    case 0x76:                                  // ESC v  set TOF here
        setTopOfForm();                         // TR p. 69 (ImageWriter_Paper.cpp)
        break;

    case 0x4b: {                                // ESC K n  ribbon colour
        const int n = paramDigit(params_[0]);
        // A black cartridge has one band: the printer takes the command
        // and prints black anyway, like the real thing.
        if (n >= 0 && n <= 6)
            color_ = static_cast<uint8_t>(
                (ribbon_ == Ribbon::Black ? 7 : kRibbonBand[n]) << 5);
        break;
    }

    case 0x52: {                                // ESC R nnn c  repeat char
        spacesToZeros(3);
        // Left OUTSTANDING, not expanded here: `c` may be a form feed, so
        // one input byte can ask for 999 page ejects. The drain spends the
        // run one copy at a time against the mechanism budget — see
        // repeatPat_ in the header for the measurements.
        // [C] ImageWriter I ROM $0AD7: the glyph routine, so a control code does nothing.
        if (model_ == IwModel::ImageWriterI && (params_[3] & 0x7F) < 0x20) break;
        armRepeat(&params_[3], 1, static_cast<uint32_t>(param3()), false);
        break;
    }

    case 0x30: numHorizTabs_ = 0; break;        // ESC 0  clear all tabs

    case 0x28: {                                // ESC ( nnn,  set tabs
        spacesToZeros(3);
        const double stop = tabStop();
        if (tabListError(stop, true)) break;
        if (numHorizTabs_ < 32) horiztabs_[numHorizTabs_++] = stop;
        // A FULL RACK DROPS THE STOP, IT DOES NOT ABANDON THE COMMAND. The
        // continuation used to be conditional on there being room, so the
        // 33rd `nnn,` ended the sequence and every remaining "034,035,036."
        // printed into the document as text. The rack holds 32 stops; the
        // sequence is however long the guest makes it. Same shape as ESC )
        // below, which always follows its own chain (bug hunt #10).
        if (params_[3] == ',') {
            numParam_    = 0;
            neededParam_ = 4;                   // another stop follows
            return true;
        }
        break;
    }
    case 0x29: {                                // ESC ) nnn,  delete tabs
        spacesToZeros(3);
        const double stop = tabStop();
        if (tabListError(stop, false)) break;
        for (uint8_t i = 0; i < numHorizTabs_; ++i)
            if (horiztabs_[i] == stop) horiztabs_[i] = 0.0;
        if (params_[3] == ',') {
            numParam_    = 0;
            neededParam_ = 4;
            return true;
        }
        break;
    }
    case 0x75: {                                // ESC u nnn  add one tab stop
        spacesToZeros(3);
        const double stop = tabStop();
        bool haveStop = false;
        int  lastEmpty = (numHorizTabs_ == 32) ? 33 : numHorizTabs_;
        for (uint8_t i = 0; i < numHorizTabs_; ++i) {
            if (horiztabs_[i] == stop)  haveStop  = true;
            if (horiztabs_[i] == 0.0)   lastEmpty = i;
        }
        if (!haveStop && lastEmpty < 33) {
            horiztabs_[lastEmpty] = stop;
            if (lastEmpty == numHorizTabs_) ++numHorizTabs_;
        }
        break;
    }

    case 0x5a:                                  // ESC Z nn  open switches
        switcha_ &= ~params_[0];
        switchb_ &= ~params_[1];
        if (params_[0] & kSwitchALfAfterCr) guestA8_ = 0;   // opened: CR only
        updateSwitch();
        break;
    case 0x44:                                  // ESC D nn  close switches
        switcha_ |= params_[0];
        switchb_ |= params_[1];
        if (params_[0] & kSwitchALfAfterCr) guestA8_ = 1;   // closed: CR plus LF
        updateSwitch();
        break;

    // `US n` is NOT here — it never had an ESC-style command selector. It is
    // handled where it belongs, in phase 0 at the top of this function.

    default:
        break;
    }

    escCmd_ = 0;
    return true;
}

bool ImageWriter::adoptRenderedPage(const uint8_t* gray, int w, int h)
{
    if (!gray || w <= 0 || h <= 0 || current_.pix.empty()) return false;

    // Band 7 is all three inks, i.e. neutral black, and the intensity ramp is
    // 0..31 (see indexToRgb). So a grey maps straight onto the page's own
    // encoding and anti-aliased PostScript text keeps its edges — the page
    // model was never one-bit, it just had no source of greys before.
    const int cw = std::min(w, current_.w);
    const int chh = std::min(h, current_.h);
    if (cw < current_.w || chh < current_.h)
        std::fill(current_.pix.begin(), current_.pix.end(), uint8_t{0});
    for (int y = 0; y < chh; ++y) {
        const uint8_t* src = gray + static_cast<size_t>(y) * w;
        uint8_t* dst = current_.pix.data() + static_cast<size_t>(y) * current_.w;
        for (int x = 0; x < cw; ++x) {
            const unsigned ink = (255u - src[x]) * 31u / 255u;
            dst[x] = ink ? static_cast<uint8_t>((7u << 5) | ink) : 0;
        }
    }
    // The head has no meaningful position on a page it did not print, and
    // leaving it mid-sheet would make the next text job start there.
    curX_ = leftMargin_;
    curY_ = topMargin_;
    ++revision_;
    return true;
}

void ImageWriter::indexToRgb(uint8_t v, uint8_t& r, uint8_t& g, uint8_t& b)
{
    // FillPalette ([D] imagewriter.cpp:101-114 @ d0d70958) in closed form: each ribbon
    // band names the channels the ink *subtracts*, and 30.9 is the
    // reference's divisor for the 0..31 intensity ramp.
    const uint8_t band = static_cast<uint8_t>(v >> 5);
    const float   i    = static_cast<float>(v & 0x1F);

    // band bit 0 = magenta ink (kills green), bit 1 = cyan (kills red),
    // bit 2 = yellow (kills blue).
    const float redMax   = (band & 2) ? 255.0f : 0.0f;
    const float greenMax = (band & 1) ? 255.0f : 0.0f;
    const float blueMax  = (band & 4) ? 255.0f : 0.0f;

    auto ch = [&](float maxv) {
        const float f = 255.0f - (maxv / 30.9f) * i;
        return static_cast<uint8_t>(f < 0.0f ? 0.0f : (f > 255.0f ? 255.0f : f));
    };
    r = ch(redMax);
    g = ch(greenMax);
    b = ch(blueMax);
}

void ImageWriter::pageToRgba(const Page& p, std::vector<uint8_t>& out)
{
    out.resize(static_cast<size_t>(p.w) * p.h * 4);
    // 256-entry LUT — the page is megapixels, the palette is not.
    uint8_t lut[256][3];
    for (int i = 0; i < 256; ++i)
        indexToRgb(static_cast<uint8_t>(i), lut[i][0], lut[i][1], lut[i][2]);

    // Bound by the OUTPUT, not by p.pix: `out` is sized from w*h, and a Page
    // whose pixel buffer is longer than its declared geometry (a resize that
    // grew the vector before w/h were updated, a deserialised page) wrote past
    // the end of `out`. min() keeps both ends honest — a SHORT pix buffer
    // still stops at its own end and leaves the rest of the page white.
    const size_t n = std::min(p.pix.size(),
                              static_cast<size_t>(p.w) * static_cast<size_t>(p.h));
    for (size_t i = 0; i < n; ++i) {
        const uint8_t* c = lut[p.pix[i]];
        out[i * 4 + 0] = c[0];
        out[i * 4 + 1] = c[1];
        out[i * 4 + 2] = c[2];
        out[i * 4 + 3] = 255;
    }
    std::fill(out.begin() + static_cast<std::ptrdiff_t>(n * 4), out.end(), uint8_t{255});
}

// ─────────────────────────────────────────────────────────────────────────

ImageWriter::Status ImageWriter::status() const
{
    Status s;
    s.headX       = std::min(curX_, rightMargin_);
    s.headY       = formTopAbs_ + curY_ - sheetTopAbs_;   // on the sheet
    s.cpi         = actcpi_;
    s.lineSpacing = lineSpacing_;
    s.colorName   = bandName(static_cast<uint8_t>(color_ >> 5));
    s.inGraphics  = bitGraph_.remBytes > 0;
    s.graphicsDpi = s.inGraphics ? bitGraph_.horizDens : kBitImageHorizDpi[printRes_ & 15];

    struct { uint16_t bit; const char* name; } kNames[] = {
        { kStyleProp,        "proportional" },
        { kStyleCondensed,   "condensed"    },
        { kStyleBold,        "bold"         },
        { kStyleDoubleWidth, "double-width" },
        { kStyleItalics,     "italic"       },
        { kStyleUnderline,   "underline"    },
        { kStyleSuperscript, "superscript"  },
        { kStyleSubscript,   "subscript"    },
        { kStyleHalfHeight,  "half-height"  },
    };
    for (const auto& n : kNames) {
        if (!(effectiveStyle() & n.bit)) continue;
        if (!s.styleText.empty()) s.styleText += ' ';
        s.styleText += n.name;
    }
    if (s.styleText.empty()) s.styleText = "normal";
    return s;
}

} // namespace pom2

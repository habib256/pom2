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

// ImageWriter — host-side Apple ImageWriter II / LQ printer.
//
// This is the *printer*, not the interface card. The Apple II talks to a
// printer through a card (`PrinterCard`, `GrapplerCard`, later an SSC);
// every byte those cards spool is fed here, and this class interprets the
// ImageWriter control language and paints dots onto a page raster that the
// UI shows in a window (`ImageWriter_ImGui`) and saves as PNG.
//
// Source of truth
// ---------------
// Ported from greg-kennedy/ImageWriter (`imagewriter.cpp`, the GSport /
// KEGS / DOSBox lineage by Christopher G. Mason), itself written against
// Apple's "ImageWriter II Technical Reference Manual" (ISBN 0-201-17766-8)
// and "ImageWriter LQ Reference Manual" (ISBN 0-201-17751-X). Command
// dispatch, the soft-switch model, the density tables and the subtractive
// colour-ribbon encoding are line-for-line equivalents; the cited line
// ranges appear on each ported block below. [D] Every bare
// `imagewriter.cpp:NNN` / `imagewriter.h:NNN` in the ImageWriter sources is
// greg-kennedy/ImageWriter @ d0d70958 (= GSport efcba1b4; re-checked
// 2026-12-22, every sampled range falls on its block).
//
// Three deliberate deviations from the reference, all forced by POM2's
// "no new third-party dependency" rule (the reference needs SDL 1.2 +
// FreeType, neither of which POM2 links):
//
//   1. Glyphs come from the character-ROM banks in `ImageWriterRom.h`
//      (Apple's published dot patterns, TR Appendix C), with the repo's
//      8x8 CP437 font (`hgrpaint::kBBFontCp437`) only as the fallback for
//      a code no bank carries — never a FreeType face. A character and a
//      graphics column go through the same dot plotter here.
//   2. Dots are painted as the page-pixel interval they cover
//      (`fillDots`) instead of the reference's `pixsize` heuristic with its
//      "Primative scaling function" fudge (imagewriter.cpp:1556-1573).
//      Adjacent dots abut exactly at any page DPI, so graphics dumps have
//      no seams and no double-width columns.
//   3. `resetPrinter()` leaves bold OFF, as [B] TR Tables A-1 / A-2
//      ("Boldface text: Off") say. The reference's `STYLE_BOLD` at reset
//      (imagewriter.cpp:289 @ greg-kennedy d0d70958 = GSport efcba1b4) is a
//      2025 compile fix of a `STYLE_BASE` typo, not a design (GSport had
//      `style = 0` from 2014 to 2024; docs/audits/parite-imagewriter-
//      2026-11-01.md, AMONT FAUX A).
//
// Proportional mode (ESC p / ESC P) advances by each glyph's own ROM
// escapement (`glyphAdvance`), in 144 or 160 dots to the inch.
//
// Page raster encoding ([D] verbatim from imagewriter.cpp:203-208 @ d0d70958)
// -------------------------------------------------------------------------
// One byte per page pixel, `yyyxxxxx`: the low 5 bits are ink intensity
// (31 = full) and the top 3 bits are the colour-ribbon band. The bands are
// chosen so that OR-ing two inks mixes them subtractively the way overprint
// on a real four-band ribbon does:
//
//     001 magenta   010 cyan     100 yellow
//     011 blue      101 red      110 green      111 black
//
// so magenta|yellow = 101 = red, cyan|yellow = 110 = green, and all three
// = 111 = black. Index 0 is blank paper (white).
//
// Threading
// ---------
// Not thread-safe by itself. In a machine it is owned by the
// `PrinterMechanism` (PrinterMechanism.h), which the CPU thread advances
// in beam cycles under the mechanism's own lock; the UI reads it under
// that lock. Tests and tools drive a bare instance on one thread.

#ifndef POM2_IMAGEWRITER_H
#define POM2_IMAGEWRITER_H

#include "ImageWriterRom.h"   // character ROM banks (generated)
#include "ImageWriterDip.h"
#include "ImageWriterSerialLink.h"
#include "PrinterSoundSink.h"

#include <cmath>
#include <cstddef>
#include <array>
#include <cstdint>
#include <functional>
#include <cstdio>
#include <string>
#include <vector>

namespace pom2 {

/// Which printer this is. The C. Itoh heads share the 8510 command set — the
/// ImageWriter II is a backward-compatible SUPERSET that added the four-band
/// colour ribbon, the draft/NLQ font tiers, half-height, super/subscript and
/// MouseText. So its cousins are the II *minus* things, which is capability
/// DATA rather than a class hierarchy: see `IwModelProfile`.
///
/// The Epson heads are a different lineage (ESC/P) with their own parser
/// (`execEpsonEscape`), not a capability mask on this one, and the
/// LaserWriter speaks Diablo 630 or hands PostScript to an interpreter —
/// see docs/printer_plan.md § 6.
enum class IwModel : uint8_t {
    ImageWriterII = 0,
    ImageWriterI,
    AppleDMP,
    /// Epson FX-80 — a DIFFERENT LINEAGE. It shares this class's page, dot
    /// plotter, ribbon and pacing, but not its command parser: ESC/P and the
    /// C. Itoh set collide outright (`ESC G` is graphics on one and
    /// double-strike on the other, `ESC A` is 1/6" spacing on one and n/72"
    /// on the other), so it gets its own dispatch rather than a capability
    /// mask. See `execEpsonEscape`.
    EpsonFX80,
    /// C. Itoh Prowriter 8510A — the Apple DMP without Apple's badge or its
    /// firmware restrictions, so it answers the ESC codes the DMP's ROM has
    /// no hardware for. Same core, same faces.
    Prowriter8510A,
    /// NEC PC-8023A — the same C. Itoh 8510 mechanism NEC rebadged. The
    /// Grappler+ groups it with the 8510 on one DIP position for exactly
    /// that reason (`GrapplerCard::PrinterType::CItoh8510`).
    NecPc8023A,
    /// Epson MX-80 Type II, without Graftrax: ESC K and ESC L graphics, no
    /// italics, scripts or double-strike. The first MX-80 (1980) had no
    /// graphics at all ([B] its manual p. 101, page image).
    EpsonMX80,
    /// Epson MX-80 with the Graftrax-Plus ROM upgrade — adds italics, the
    /// scripts, double-strike and `ESC 3`, but no Elite, ESC Y / Z or `ESC *`.
    EpsonMX80Graftrax,
    /// Epson RX-80 — an FX-80 minus proportional spacing and user-defined
    /// characters, at a slower carriage.
    EpsonRX80,
    /// Apple LaserWriter in its DIABLO 630 emulation mode — the daisywheel
    /// command set its back-panel switch offered so unmodified software
    /// could print text without speaking PostScript. A THIRD lineage: it is
    /// neither C. Itoh nor ESC/P, it has no graphics at all, and its motion
    /// commands are indices (HMI/VMI in 1/120 and 1/48 in) rather than
    /// pitches. See `execDiabloEscape`.
    ///
    /// This is the honest in-scope LaserWriter. PostScript is not a command
    /// set POM2 can parse — it is a Turing-complete stack language with a
    /// full graphics model — so it is delegated to an external interpreter
    /// instead; see docs/printer_plan_2.md.
    LaserWriterDiablo,
    /// Apple LaserWriter speaking PostScript — the other position of the same
    /// back-panel switch. There is no parser here and there cannot be one:
    /// see PostScriptRender.h. The bytes are intercepted UPSTREAM of this
    /// class, rendered by an external interpreter, and the finished page
    /// arrives through `adoptRenderedPage`.
    ///
    /// Anything that does reach the parser prints as text, which is exactly
    /// what a PostScript job sent to a printer that cannot render it does —
    /// so a failed interception is diagnosable rather than silent.
    LaserWriterPostScript,
    Count
};

/// Which command grammar a head speaks. Three lineages now share this one
/// mechanism (page, dot plotter, margins, paper, pacing, PDF, history) and
/// disagree only above it — the same finding that kept the C. Itoh models a
/// table instead of a hierarchy, applied one level up.
enum class IwLineage : uint8_t {
    CItoh = 0,   ///< ImageWriter I/II, Apple DMP, Prowriter, NEC
    EscP,        ///< Epson MX / RX / FX
    Diablo,      ///< Diablo 630 daisywheel (LaserWriter emulation mode)
    /// Not a grammar at all — the job goes to an external interpreter. Named
    /// here so the head can be SELECTED and so nothing silently treats it as
    /// one of the three that are parsed.
    PostScript,
};

/// ESC/P heads only: what this one actually has hardware for. The ESC/P
/// lineage grew feature by feature across the MX → RX → FX generations, and
/// every one of those differences is capability DATA — the same finding that
/// made the C. Itoh side a table instead of a class hierarchy.
///
/// A command the head does NOT have is treated exactly like an unknown ESC:
/// dropped along with its ESC, and whatever follows prints as text (its own
/// parameter and graphics bytes excepted: those are consumed). That is
/// what the real firmware did, and reproducing it is deliberate — POM2
/// already prints the wrong-DIP garbage a real Grappler desk would show
/// (`GrapplerCard::PrinterType`), because a driver aimed at the wrong head
/// looking wrong is the diagnosis.
enum IwEscPFeature : uint32_t {
    kEscPGraphicsStar = 1u << 1,  ///< ESC * m — the generic density selector
    kEscPItalics      = 1u << 2,  ///< ESC 4 / ESC 5
    kEscPMasterSelect = 1u << 3,  ///< ESC ! n
    kEscPScripts      = 1u << 4,  ///< ESC S n / ESC T
    kEscPProportional = 1u << 5,  ///< ESC p n
    kEscPSkipPerf     = 1u << 6,  ///< ESC N n / ESC O
};
/// Everything the FX-80 has. `ESC K` and `ESC L` are not flags: every ESC/P
/// head here has them. What the MX heads lack besides: ImageWriter_EscP.cpp.
constexpr uint32_t kEscPFX80 =
    kEscPGraphicsStar | kEscPItalics | kEscPMasterSelect |
    kEscPScripts | kEscPProportional | kEscPSkipPerf;

/// One character-ROM bank: the glyph table, its locale substitutions, and the
/// cell geometry that goes with it. Draft and correspondence are 9 wires at
/// 1/72 in; NLQ is 18 rows at 1/144 in. Both make a cell 1/8 in tall, which is
/// why a line mixing qualities still sits on one baseline.
///
/// Declared here rather than in the .cpp because ImageWriter's private
/// helpers return one.
struct IwRomBank {
    const iwrom::IwGlyph*    glyphs;
    const iwrom::IwOverride* overrides;
    std::size_t              overrideCount;
    int                      rows;
    double                   rowPitch;
    bool                     proportional;
    /// MouseText, $C0-$DF (`iwrom::kIwMouseCount` glyphs); null when the
    /// face has none (the proportional banks, the other heads).
    const iwrom::IwGlyph*    mouse = nullptr;
};

/// Everything that differs between the three C. Itoh heads. Adding a member
/// here is how a model gets a new difference; adding a code path is not.
struct IwModelProfile {
    const char* name;
    /// Four-band colour cartridge. II only — the I and the DMP were black.
    bool colourRibbon;
    /// Draft / NLQ tiers selectable with `ESC a`. II only; the others have a
    /// single face, so quality is pinned.
    bool qualityTiers;
    /// Character banks. `draft` / `nlqFixed` / `nlqProp` are null on a
    /// single-face model.
    const IwRomBank* stdFixed;
    const IwRomBank* stdProp;
    const IwRomBank* draft;
    const IwRomBank* nlqFixed;
    const IwRomBank* nlqProp;
    /// Power-on pitch: cpi, the graphics-density index, and the unit `ESC F`
    /// and the proportional advance are measured in. The IW-I powers up at
    /// Elite 12 cpi (DIP SW1-6 closed), not Pica.
    double  defaultCpi;
    uint8_t defaultPrintRes;
    int     defaultUnit;
    /// Carriage rate. A single-face model has one speed; `nlqCps` is ignored
    /// unless `qualityTiers`.
    double  draftCps;
    double  nlqCps;
    /// Which command grammar this head speaks. Anything but `CItoh` needs a
    /// different parser entirely — the grammars collide outright (`ESC G` is
    /// graphics on the C. Itoh family and double-strike on the Epson).
    IwLineage lineage;
    /// ESC/P capability mask (`IwEscPFeature`). Ignored unless ESC/P.
    uint32_t escPFeatures;
    /// ESC codes this head has no hardware for. They are still CONSUMED with
    /// their parameter bytes — [B] Tech. Ref. p. 6: an unrecognised code
    /// is dropped along with the ESC, and letting the parameter fall through
    /// would print it as text.
    const uint8_t* ignoredEsc;
    size_t         ignoredEscCount;
    /// Paper transport, inches a second (sources: kLf10, ImageWriter.cpp).
    double         feedIps = 4.0;
};

const IwModelProfile& iwModelProfile(IwModel m);

class ImageWriter
{
public:
    // ─── Style bits ([D] imagewriter.h:74-83 @ d0d70958) ────────────────────────────────
    enum : uint16_t {
        kStyleProp         = 0x001,
        kStyleCondensed    = 0x002,
        kStyleBold         = 0x004,
        kStyleDoubleStrike = 0x008,
        kStyleDoubleWidth  = 0x010,
        kStyleItalics      = 0x020,
        kStyleUnderline    = 0x040,
        kStyleSuperscript  = 0x080,
        kStyleSubscript    = 0x100,
        kStyleHalfHeight   = 0x200,
    };

    /// Paper sizes offered by the GS/OS ImageWriter LQ driver, in
    /// PostScript points ([D] iw_charmaps.h:62-77 @ d0d70958).
    enum class PaperSize : uint8_t {
        Letter = 0,     // 8.5 x 11 in
        Legal,          // 8.5 x 14 in
        A4,             // 210 x 297 mm
        B5,             // 176 x 250 mm
        WideFanfold,    // 14 x 11 in
        Ledger,         // 11 x 17 in
        A3,             // 297 x 420 mm
        Count
    };
    static const char* paperSizeName(PaperSize s);

    /// A rendered sheet. `pix` is `w*h` bytes in the `yyyxxxxx` encoding
    /// described in the file header. `dpi` is the raster density the sheet
    /// was printed at — completed sheets keep theirs even if the host
    /// changes the printer DPI afterwards, so an exporter can recover the
    /// physical page size (PDF media box) from `w/dpi` x `h/dpi` inches.
    struct Page {
        int                  w = 0;
        int                  h = 0;
        std::vector<uint8_t> pix;
        int                  dpi = 144;   // = kDefaultDpi (declared below)
        /// Nothing printed on it (one value throughout): set when the sheet
        /// is retired to the stack, which drops blank sheets first.
        bool                 blank = false;
        /// Its place in the eject order (sheetsEjected() before it left), set
        /// when retired. The stack is no longer a suffix of that order once a
        /// blank sheet goes first, so the archiver and the tray's texture
        /// cache key on this, not on a position (bug hunt 2026-12-09).
        uint64_t             serial = 0;
    };

    /// Front-panel / print-head readout for the UI status line.
    struct Status {
        double      headX      = 0.0;   // inches from the left paper edge
        double      headY      = 0.0;   // inches from the top paper edge
        double      cpi        = 0.0;   // effective characters per inch
        double      lineSpacing= 0.0;   // inches
        const char* colorName  = "";    // current ribbon band
        std::string styleText;          // "bold underline …" ("normal" if none)
        int         graphicsDpi = 0;    // active graphics density, or the pitch's default
        bool        inGraphics  = false;// mid bit-image (remBytes > 0)
    };

    static constexpr int    kDefaultDpi = 144;
    /// The head's power-on position, position 0 / column 000: "as far left
    /// as the print head can travel" ([B] ImageWriter II Tech. Ref. p. 59). The
    /// manual gives no distance from the paper edge; 0.25" is the assumption
    /// of [D] imagewriter.cpp:281 @ d0d70958 and GS/OS drivers. Margins count from it.
    static constexpr double kHomeX = 0.25;
    static constexpr int    kMinDpi     = 72;
    static constexpr int    kMaxDpi     = 300;
    /// Completed sheets kept in RAM. A Letter page at 144 dpi is ~1.9 MB
    /// indexed, so 32 sheets is ~62 MB worst case; older sheets are
    /// dropped (counted by `droppedPageCount()`) rather than growing
    /// without bound when a guest form-feeds in a loop.
    static constexpr size_t kMaxPages   = 32;
    /// …and a ceiling in BYTES on the same stack, because the count alone
    /// bounds nothing: the guest sets the form length (`ESC H`, up to 69")
    /// and the host the width and density, so one sheet is anything from
    /// ~0.6 MB to ~62 MB (10" x 69" at 300 dpi) and 32 of the latter were
    /// ~2 GB from a dozen guest bytes (bug hunt 2026-11-18). Same rule as
    /// the count: the oldest BLANK sheet goes first, then the oldest (retireSheet), counted by `droppedPageCount()`.
    /// 256 MiB is sized from the two cases that must not change — it holds
    /// 32 Letter sheets at 144 dpi four times over and still ~30 at 300 dpi
    /// — and from the largest sheet there is: four of those fit, which is
    /// the number of ejects an unpaced mechanism makes per 60th of a
    /// second of the machine's time, so the archiver's per-frame pass still
    /// finds every sheet of a catch-up burst at x1. The
    /// newest sheet is kept whatever its size (a single one cannot pass it).
    static constexpr size_t kMaxPageStackBytes = 256u << 20;

    explicit ImageWriter(int dpi = kDefaultDpi,
                         PaperSize paper = PaperSize::Letter);

    /// Closes the trace if one is open. Without this a quit while tracing
    /// left the last partial hex row stranded in `traceRow_` (it never
    /// reached stdio, so the C runtime's exit flush could not save it) and
    /// the file ended with no `# trace closed` footer — you could not tell
    /// a complete trace from one cut short by a crash. That matters most
    /// on the `POM2_TRACE_PRINTER=1` path, which is the one used to
    /// capture a trace for a bug report.
    ~ImageWriter();

    /// Owns a `FILE*`; copying it would `fclose` the same handle twice.
    ImageWriter(const ImageWriter&)            = delete;
    ImageWriter& operator=(const ImageWriter&) = delete;

    // ─── Configuration (host side — not driven by the guest) ─────────────
    int       dpi()       const { return dpi_; }
    PaperSize paperSize() const { return paper_; }
    /// The sheet was sized by setPaperDimensions, not a named format.
    bool      paperIsCustom() const { return customPaper_; }
    /// Both rebuild the page raster, so the sheet in progress is lost.
    /// Completed sheets are kept (they carry their own size).
    void setDpi(int dpi);
    void setPaperSize(PaperSize s);

    /// Which head this is. Changing it is a power cycle: the ribbon, the
    /// pitch and the available faces all change, so nothing on the platen
    /// would still mean what it did.
    void    setModel(IwModel m);
    IwModel model() const { return model_; }
    const IwModelProfile& modelProfile() const { return iwModelProfile(model_); }
    /// The C. Itoh pitch command (`ESC n N E e q Q p P`) that selects the
    /// pitch in effect now — what a host-built stream that changes pitch
    /// (the screen dump) sends at its end to put it back.
    char pitchCommand() const { return "nNEeqQpP"[printRes_ & 7]; }
    /// The line spacing in effect, in 1/144" (C. Itoh `ESC T nn`) — for a
    /// host-made stream to put it back (PrinterScreenDump).
    int lineSpacing144() const { return static_cast<int>(std::lround(std::abs(lineSpacing_) * 144.0)); }
    /// `ESC r` in effect: line feeds run backward (PrinterScreenDump).
    bool reverseFeed() const { return lineSpacing_ < 0.0; }
    /// The left margin as the `ESC L nnn` column that set it, counted in the
    /// pitch in effect (`columnCpi()`); 0 at home (PrinterScreenDump).
    int leftMarginColumn() const
    {
        const long c = std::lround((leftMargin_ - kHomeX) * columnCpi());
        return static_cast<int>(c < 0 ? 0 : c > 139 ? 139 : c);
    }
    static const char* modelName(IwModel m) { return iwModelProfile(m).name; }

    // ── Custom paper, power and the front panel (printer plan phase D) ────

    /// Tractor-feed paper the ImageWriter II actually accepts: 4.0"-10.0"
    /// overall, and a form length `ESC H` can set anywhere from 1" to ~69"
    /// in 1/144" steps (Tech Ref Table 5-3). Sizes are committed in QUARTER
    /// INCH increments, which is how the tractor is adjusted.
    static constexpr double kMinPaperWidthIn  = 4.0;
    static constexpr double kMaxPaperWidthIn  = 10.0;
    static constexpr double kMinPaperLengthIn = 1.0;
    static constexpr double kMaxPaperLengthIn = 69.0;

    /// Set an arbitrary sheet size. Values are snapped to 1/4" and clamped to
    /// the ranges above; the COMMITTED values are written back through the
    /// out-parameters, because a caller that asked for something impossible
    /// needs to know what it actually got rather than silently disagreeing
    /// with the printer.
    void setPaperDimensions(double widthIn, double lengthIn,
                            double* committedWidth = nullptr,
                            double* committedLength = nullptr);
    double paperWidthIn()  const { return defaultPageWidth_; }
    double paperLengthIn() const { return defaultPageHeight_; }

    /// Put an EXTERNALLY rendered page onto the platen — the LaserWriter's
    /// PostScript path, where the page comes back from an interpreter rather
    /// than from a head striking paper (see PostScriptRender.h).
    ///
    /// `gray` is one byte per pixel, 0 = full ink and 255 = bare paper,
    /// `w` bytes per row (Ghostscript's `pgmraw` convention). It is blitted
    /// 1:1 and clipped, NOT scaled — ask the interpreter for the page's own
    /// pixel geometry (`pageRasterWidth/Height`) and the two agree exactly.
    ///
    /// Does NOT eject. The caller decides, because "the interpreter produced
    /// a page" and "the sheet is finished" are different events on a printer
    /// whose job may carry several `showpage`s.
    bool adoptRenderedPage(const uint8_t* gray, int w, int h);
    /// Eject a sheet finished by the renderer's showpage, including blank sheets.
    void ejectRenderedPage();

    /// The current sheet's raster geometry, i.e. what to ask a renderer for.
    int pageRasterWidth()  const { return current_.w; }
    int pageRasterHeight() const { return current_.h; }

    /// Mechanical sound sink (head buzz, carriage sweep, platen motor).
    /// Optional; null = a silent printer, which is what every headless build
    /// and test gets. See PrinterSoundSink.h for why these events carry no
    /// emuCycles stamp, unlike the floppy's.
    void setSoundSink(PrinterSoundSink* s)
    {
        sound_ = s;
        if (s) s->printQuality(static_cast<int>(quality_));
    }
    /// The user tore the sheet off (the host's "Clear all"). Not part of
    /// `clearAll()`: a session load empties the tray too, and makes no noise.
    void notifyTearOff() { if (sound_) sound_->tearOff(); }

    /// Front-panel POWER. Off ignores every incoming byte — and KEEPS THE
    /// PAPER, which is what distinguishes it from `resetPrinterHard()`: pulling the
    /// plug does not eject or erase what is already on the platen.
    void setPowered(bool on);
    bool powered() const { return powered_; }

    /// Front-panel SELECT. Offline stops accepting data (the printer is still
    /// on, the software just cannot reach it), which is what "deselected"
    /// means to a driver and the usual reason a real one appears to hang.
    /// Ticking Select also reselects a printer the guest deselected with
    /// DC3: [B] TR p. 193, "The DTR line is set true whenever the printer is
    /// selected either by the front-panel switch or by sending it a CONTROL-Q".
    /// Pressed after loading paper, it is what resumes; pressed with the
    /// paper still out, "Each time you press the Select button, one line will
    /// print" ([B] Owner's Manual p. 42).
    void setOnline(bool on)
    {
        online_ = on;
        if (on) { softDeselected_ = false; paperGrace_ = paperOut_; }
    }
    bool online() const { return online_; }

    /// Powered and on line: what the serial handshake reports as "selected"
    /// (ImageWriterSerialLink.h).
    bool selected() const
    {
        return powered_ && online_ && !softDeselected_ && !dipError() &&
               (!paperOut_ || paperGrace_);
    }
    /// Deselected by the guest's DC3 with switch A-5 open (ImageWriter_LineBuffer.cpp).
    bool softDeselected() const { return softDeselected_; }
    /// Seconds of mechanism work still queued, at the rate of the face in use
    /// now — an estimate for the panel ([F]: a job that changes face or
    /// prints graphics takes another time).
    double estimatedSecondsLeft() const;
    /// The panel's always-visible line: what the printer is doing, or why it
    /// takes nothing (off, the Error light, deselected, the Apple II held, a
    /// printed sheet on the platen) — in the printer's own terms. Empty when
    /// idle, ready and clean. ImageWriter_Panel.cpp.
    std::string panelStatus(bool haveSource) const;
    /// The same state in a few words, for the panel's status bar — so the
    /// bar and the line above it never disagree (ImageWriter_Panel.cpp).
    std::string panelActivity() const;

    /// What the mechanism last saw at the cable (PrinterMechanism.h), for the
    /// panel: is a card feeding, does it honour the printer's handshake, is
    /// it serial, and is the Apple II being held now.
    struct CableView {
        bool fed = false, handshakes = false, serial = false;
        bool held = false;
    };
    void setCableView(const CableView& v) { cableView_ = v; }
    const CableView& cableView() const { return cableView_; }

    /// Test hook: every glyph printed — the sheet it lands on (numbered as
    /// `sheetsEjected()` counts them), the head's Y on it and its X, the code —
    /// appended to `tap` (nullptr: off). A CTRL-X removes the
    /// cancelled line's records, as it removes its ink. Lets a test read the
    /// printout back as text instead of from pixels.
    struct GlyphRecord { size_t sheet; double y, x; uint8_t ch; };
    void setGlyphTap(std::vector<GlyphRecord>* tap) { glyphTap_ = tap; lineGlyphMark_ = 0; }

    /// The DIP switches (ImageWriterDip.h). Set at any time; the printer
    /// reads them at its next power-on — the panel's POWER, a power cycle,
    /// a model change — as the real one does (ImageWriterDip.h's p. 21/24).
    void setDip(const ImageWriterDip& d) { dip_ = d; }
    const ImageWriterDip& dip() const { return dip_; }
    const ImageWriterDip& activeDip() const { return dipActive_; }
    /// POM2's stand-in for SW1-4, on by default: the form length is the
    /// paper's (Letter's 11 in is the factory 11 anyway), so an A4 or Legal
    /// sheet is not cut at 11 in. Off, SW1-4 decides, 11 or 12 in.
    void setFormFollowsPaper(bool on) { formFollowsPaper_ = on; }
    bool formFollowsPaper() const { return formFollowsPaper_; }
    /// SW2-4 closed with no option card fitted (POM2 has none): [B] Owner's
    /// Manual p. 41, "When the Error light blinks irregularly, check DIP
    /// switch SW2-4 ... If you don't have an accessory card ... the switch
    /// should be set to Open." The printer then takes nothing.
    bool dipError() const { return dipActive_.optionCard(); }
    /// DIP SW2-3, the serial protocol the handshake speaks.
    void setSerialProtocol(ImageWriterSerialLink::Protocol p) { serialProtocol_ = p; }
    ImageWriterSerialLink::Protocol serialProtocol() const { return serialProtocol_; }

    /// Characters the printer sends back up its serial line since the last
    /// call — the `ESC ?` identification (ImageWriterSerialLink.h). A
    /// parallel interface has no return path and simply drops them.
    void takeReplies(std::vector<uint8_t>& out)
    {
        out.insert(out.end(), reply_.begin(), reply_.end());
        reply_.clear();
    }

    /// The ImageWriter's "line feed after carriage return" DIP switch
    /// (SW A-8) — the setting that decides whether a printout comes out
    /// right, double-spaced, or overprinted onto one line, and the one no
    /// user should have to guess.
    ///
    ///   * A bare Apple II `PR#n : PRINT` emits CR and never LF, so the
    ///     printer has to supply the feed.
    ///   * Real drivers (and the Grappler+ firmware) send CR **and** LF,
    ///     so the printer must NOT add one, or everything double-spaces.
    ///   * Colour drivers go further: Print Shop separates its yellow /
    ///     cyan / magenta passes with a bare CR precisely so they
    ///     overprint the same line. Feed there and the passes stagger
    ///     down the page in a coloured staircase.
    ///
    /// `Auto` (the default) settles it from the stream itself: it feeds
    /// on CR until it sees the guest send its own LF right after one, and
    /// then stops for the rest of the job. All three cases come out
    /// right with nothing to configure. `On` / `Off` pin the switch.
    enum class AutoFeed : uint8_t { Auto = 0, On, Off, Count };

    /// Which ribbon cartridge is fitted. There is no "colour mode" on an
    /// ImageWriter II: colour is a *four-band ribbon* you physically
    /// install, and the guest picks a band with `ESC K n`. With the plain
    /// black cartridge the printer still accepts ESC K — it just has one
    /// band, so everything comes out black. Modelled the same way here.
    ///
    /// Note this only decides what the ribbon *can* do. Software has to
    /// ask: Print Shop, for one, only emits ESC K when its Setup names an
    /// "Apple Imagewriter II **(C)**" — the (M) driver never sends colour
    /// no matter what is in the printer.
    enum class Ribbon : uint8_t { FourColour = 0, Black, Count };
    static const char* ribbonName(Ribbon r);
    void   setRibbon(Ribbon r) { ribbon_ = r; }
    Ribbon ribbon() const { return ribbon_; }

    static const char* autoFeedName(AutoFeed m);
    void     setAutoFeedMode(AutoFeed m);
    AutoFeed autoFeedMode() const { return feedMode_; }
    /// What the mechanism is actually doing right now (Auto resolved).
    bool     autoFeedActive() const {
        // With the switch set by the user (On / Off), the guest's ESC D /
        // ESC Z overrides it, as [B] TR Table 5-15 has software override the
        // DIP switch; in Auto it is recorded, not obeyed — see guestA8_.
        if (feedMode_ != AutoFeed::Auto && guestA8_ >= 0) return guestA8_ == 1;
        return feedMode_ == AutoFeed::On ||
               (feedMode_ == AutoFeed::Auto && !feedLatchedOff_);
    }
    /// The A-8 the guest last set with ESC D / ESC Z: -1 none since the last
    /// reset or panel choice, 0 opened (CR only), 1 closed (CR plus LF).
    /// Obeyed with the setting On / Off, shown but not obeyed in Auto.
    int      guestA8() const { return guestA8_; }
    /// True once Auto has seen the guest manage its own line feeds.
    bool     autoFeedLatchedOff() const { return feedLatchedOff_; }

    // Back-compat shims (tests + old settings): On/Off only.
    void setAutoFeed(bool on) {
        setAutoFeedMode(on ? AutoFeed::On : AutoFeed::Off);
    }
    bool autoFeed() const { return autoFeedActive(); }

    // ─── Data path ───────────────────────────────────────────────────────
    void printChar(uint8_t ch);
    void printBytes(const uint8_t* data, size_t n);

    // ─── Mechanism pacing ────────────────────────────────────────────────
    // The interface card hands bytes over at bus speed — a `PRINT` loop
    // spools a whole page in a millisecond of emulated time. A real
    // ImageWriter II eats them at the speed of its carriage and platen,
    // so `queueBytes` + `advance` model the mechanism: bytes wait in the
    // printer's input buffer and are printed as the head can reach them —
    // in the MACHINE's time (PrinterMechanism.h): k times faster under the
    // speed menu's xk, slower in slow motion, not at all while paused, the
    // same under an accelerator (the host-pacing law).
    //
    // Speeds are Apple's published figures ([B] ImageWriter II Owner's
    // Manual Table C-1 p. 84): 250 cps draft, 180 correspondence, 45 NLQ —
    // of the face that fires, half in bold (byteCost). `Instant` is the old
    // behaviour — everything prints as it arrives (sheets still take an
    // eject's time: kCatchUpSheets per 60th of a second).
    /// Print quality the GUEST selected with `ESC a n` (Table 4-1:
    /// 0 = correspondence, 1 = draft, 2 = NLQ). Distinct from `Speed`
    /// below, which is the USER's choice of mechanism (a faster or slower
    /// printer on the desk, not the host's pacing) — the two were conflated
    /// before the character ROMs landed, when NLQ could only mean "slower".
    enum class Quality : uint8_t { Correspondence = 0, Draft, NLQ, Count };
    Quality quality() const { return quality_; }
    /// The face that FIRES: draft and NLQ give way to correspondence under
    /// the styles they lack ([B] TR pp. 39, 49-55). Drives the glyphs and,
    /// with bold, the print rate.
    Quality effectiveQuality() const;

    /// The USER's choice, stored as `imagewriter_speed` 0 / 1 / 2 — kept
    /// valid: `Instant` prints with no mechanism delay; `Draft` (1, the
    /// default) is the real mechanism, its rate following the face that
    /// fires (byteCost); `NLQ` (2) is that real rate slowed by 45/250, the
    /// pace the old NLQ setting gave a draft printout. The enumerator names
    /// are the stored values' history, not the faces.
    enum class Speed : uint8_t { Instant = 0, Draft, NLQ, Count };
    double speedMultiplier() const
    {
        return speed_ == Speed::NLQ ? 45.0 / 250.0 : 1.0;
    }
    static const char* speedName(Speed s);

    void  setSpeed(Speed s);
    Speed speed() const { return speed_; }

    /// Hand `n` bytes to the printer's input buffer. They print as the
    /// mechanism advances; nothing is rendered here.
    void queueBytes(const uint8_t* data, size_t n);
    /// Does the cable carry the eighth data bit, set only when the text means
    /// it? (PrinterCoordinator::FeedBatch::eighthBit.) An Epson then prints
    /// 160-254 in italics.
    void setEighthDataBit(bool on) { eighthDataBit_ = on; }
    /// The mechanism's clock: cycles per second of `advance`. In a machine
    /// it is the beam's crystal (PrinterMechanism.h: the standard's CPU
    /// clock, which neither the speed menu nor an accelerator moves); the
    /// default is the NTSC one.
    void   setTimebase(double hz);
    double timebase() const { return timebaseHz_; }
    /// Advance the mechanism by `cycles` of the timebase — the MACHINE's
    /// time — printing whatever the head had time to lay down. Associative:
    /// advance(a) then advance(b) leaves the printer exactly as advance(a+b)
    /// (integer credit, no cap, no per-call budget), so the host's pacing and
    /// where it cut the worker's ticks never show in what was printed by a
    /// given emulated cycle, nor in when the input buffer drains — the BUSY
    /// line a guest polls (the host-pacing law, HostPacing.h).
    void advance(uint64_t cycles);
    /// Cycles of the timebase until the mechanism can take its next unit
    /// of work — the earliest the input buffer can shrink — or kNoUnit when
    /// it is idle. 0: it can now.
    static constexpr uint64_t kNoUnit = ~uint64_t{0};
    uint64_t cyclesUntilNextUnit() const;
    /// `advance` in seconds of mechanism time (the fraction carried). For
    /// tests and tools that drive a printer with no machine behind it.
    void tick(double seconds);
    /// Print what is still queued right now ("Print now" button, and the
    /// switch to `Speed::Instant`) — bounded by `kCatchUpSheets` ejects per
    /// call when `budgetSheets`. Instant skips the *mechanism delay*, not the page-raster copy an
    /// eject costs, and `ESC R 999 <FF>` is one six-byte sequence asking for
    /// 999 of them. When the budget runs out `catchingUp()` stays true and
    /// the rest lands on the following ticks, so check `busy()` rather than
    /// assuming this drained the queue.
    /// Drain the queue with no mechanism delay.
    ///
    /// `budgetSheets` caps how many sheets one call may eject, leaving the
    /// rest armed (catch-up) for `advance`. The automatic path (the switch
    /// to `Speed::Instant`) passes true, because the work behind a six-byte
    /// queue is unbounded —
    /// `ESC R 999 <FF>` asks for 999 ejects, ~2.1 s of raster copying at
    /// 300 dpi inside one UI frame, and it blows past PrinterHistory's
    /// eight-sheets-in-flight assumption on the way.
    ///
    /// The EXPLICIT "Print now" button passes false and runs the job out:
    /// the user asked for the whole thing once, and silently leaving pages
    /// on the platen after an explicit flush is worse than the wait.
    void flushPending(bool budgetSheets = false);
    /// The end of the session: what the buffer holds is printed even when the
    /// printer is deselected or out of paper — SELECT is pressed for the user,
    /// and paper loaded when it runs out. `archive` runs every few sheets, so
    /// finished ones are taken before the stack's bound drops one.
    void printHeldBuffer(const std::function<void()>& archive = {});
    /// SELECT, paper loaded first when there is none: pressed on an empty
    /// printer it prints one line on nothing (OM p. 42).
    void selectWithPaper();

    /// Bytes accepted but not yet printed. This is the input *buffer* only
    /// — an `ESC R` run outstanding behind it is six bytes on the wire
    /// however many characters it still owes, which is also what the real
    /// buffer holds, so back-pressure keys off this and not off `busy()`.
    size_t pendingBytes() const { return pending_.size() - pendingHead_; }
    /// How many Diablo 630 tab stops are set. Exposed for the pin on the
    /// rack cap: `ESC 1` / `ESC -` cost no mechanism time, so an
    /// unbounded rack was a guest-driven UI-thread freeze.
    std::size_t diabloTabStops()  const { return diabloTabs_.size(); }
    std::size_t diabloVTabStops() const { return diabloVTabs_.size(); }
    /// True while the mechanism still owes work: queued bytes, or an
    /// `ESC R` run only partly expanded. The repeat is paced like anything
    /// else it prints, so it outlives the byte that asked for it and
    /// `advance()` must keep being called until this clears.
    bool   busy() const {
        return pendingHead_ < pending_.size() || repeatRemaining_ > 0;
    }
    /// Bytes an `ESC R` / `ESC V` / `ESC U` run still owes. They never sat
    /// in the input buffer — the whole run arrived as one short sequence —
    /// so `pendingBytes()` cannot show them and a status line that reports
    /// only that would read "0 B queued" for a printer mid-run.
    size_t pendingRepeats() const { return repeatRemaining_; }
    /// Input bytes dropped to hold the backlog under its hard ceiling —
    /// see `kHardBacklog`. Nonzero means a printout came out truncated.
    size_t droppedInputBytes() const { return droppedInput_; }
    /// True while the mechanism is running flat out to clear a backlog
    /// (Draft/NLQ pacing suspended until the queue empties).
    bool   catchingUp() const { return catchUp_; }

    /// Stock ImageWriter II input buffer. The interface card raises BUSY
    /// to the Apple II while more than this is outstanding, which is what
    /// makes a printing guest actually wait for the printer.
    static constexpr size_t kInputBufferBytes = 2048;

    // ─── Trace log ───────────────────────────────────────────────────────
    // A printout that comes out as noise is a *protocol* problem: the
    // guest's driver and this printer disagree about the command set. The
    // only way to see that is the byte stream itself, decoded. The trace
    // writes every byte the mechanism consumes as a hex dump interleaved
    // with the decoded command, every page event, and every host event the
    // caller reports through `traceEvent` (BUSY, queue depth).
    //
    // Enable from the panel, or set `POM2_TRACE_PRINTER=1` before launch
    // (`POM2_TRACE_PRINTER=<path>` to choose the file).
    bool startTrace(const std::string& path, std::string& err);
    void stopTrace();
    /// Write the trace's buffered lines out. The mechanism runs under the
    /// machine's lock (PrinterMechanism.h), so its lines are buffered and
    /// the UI's pump writes them (MainWindow::pumpImageWriter).
    void flushTrace();
    bool tracing() const { return trace_ != nullptr; }
    const std::string& tracePath() const { return tracePath_; }
    /// Log a host-side line (printf-style). No-op when not tracing.
    void traceEvent(const char* fmt, ...);

    /// Rolling capture of the raw bytes the printer received, always on
    /// (last `kRawCaptureBytes`). The trace has to be armed *before* the
    /// job; this doesn't — so a printout that came out wrong can still be
    /// handed over byte-for-byte afterwards ("Save raw stream" in the
    /// panel). Cheap: an append to a capped vector per byte.
    static constexpr size_t kRawCaptureBytes = 256 * 1024;
    const std::vector<uint8_t>& rawStream() const { return raw_; }

    // ─── Front panel ─────────────────────────────────────────────────────
    /// PRINT QUALITY button: walks draft → standard (correspondence) → NLQ
    /// and selects that font now; the software commands override it, and
    /// `ESC c` comes back to it. Like every panel button but ON/OFF it works
    /// only with the printer deselected — false (ignored) while selected.
    /// ImageWriter_Panel.cpp has the manual's words.
    bool    pressPrintQuality();
    Quality panelQuality() const { return panelQuality_; }
    /// LINE FEED button: one line of paper, only while deselected.
    bool    pressLineFeed();
    /// POWER switched on with a button held down (ImageWriter_Panel.cpp):
    /// FORM FEED runs the self-test, SELECT the hexadecimal data dump —
    /// which lasts until the next power-off.
    enum class PowerOnHold : uint8_t { None = 0, FormFeed, Select };
    void    powerOn(PowerOnHold held);
    bool    hexDump() const { return hexDump_; }
    /// HOST convenience, NOT on the printer: tear the printed paper off —
    /// the sheets on the platen go to the tray (a blank one is not ejected)
    /// and a fresh sheet comes up with its top at the head, which is the new
    /// top of form (ImageWriter_Paper.cpp). The panel's "Tear off", quit,
    /// tests.
    void formFeed();
    /// The front panel's FORM FEED: to the next top of form, only while
    /// deselected ([B] Owner's Manual p. 42). False when it did nothing.
    bool pressFormFeed();

    // ─── The paper (ImageWriter_Paper.cpp) ───────────────────────────────
    /// Fanfold (pin-fed, sheets joined at perforations) or cut sheets (one
    /// sheet at a time through the pressure roller). Default fanfold.
    enum class PaperKind : uint8_t { Fanfold = 0, CutSheet, Count };
    /// `stackSheets` = sheets in a fanfold stack, 0 = endless (the default:
    /// the paper never runs out). Changing either loads new paper.
    void setPaperKind(PaperKind k, int stackSheets = 0);
    PaperKind paperKind() const { return paperKind_; }
    int stackSheets() const { return stackSheets_; }
    /// The paper-out sensor tripped: the Error light ([B] TR p. 74, Owner's
    /// Manual p. 41). The input buffer waits; nothing is lost.
    bool paperOut() const { return paperOut_; }
    /// No paper under the head (a cut sheet taken out, the stack ended).
    bool noPaper() const { return noPaper_; }
    /// The user puts paper in: a new cut sheet or fanfold stack. Printing
    /// resumes when SELECT is pressed.
    void loadPaper();
    /// How a dot is drawn (setting `imagewriter_dot_shape`): Round, a pin of
    /// the wire's diameter, anti-aliased (default); Square, the whole dot
    /// cell, sharper on screen — POM2's look until 2026-12-09.
    enum class DotShape : uint8_t { Round = 0, Square, Count };
    void setDotShape(DotShape s) { dotShape_ = s < DotShape::Count ? s : DotShape::Round; ++revision_; }
    DotShape dotShape() const { return dotShape_; }
    /// Round dots a pass at a time (strikePass / strikeColumn, the default)
    /// or every dot on its own — the reference the passes are tested
    /// against (imagewriter_paper). Not a setting: the page is the same but
    /// for where each dot is rounded (ImageWriter_Paper.cpp).
    void setDotPasses(bool on) { dotPasses_ = on; }
    /// The print wire's diameter in inches on this head, 0 when no source
    /// gives one (those heads keep square dots).
    double wireDiameterIn() const;
    /// The paper-out sensor: ESC O off, ESC o on ([B] TR p. 74).
    bool paperSensor() const { return paperSensor_; }
    /// The fanfold sheet above the one under the head, still attached for a
    /// reverse feed (ImageWriter_Paper.cpp); null when there is none.
    const Page* previousSheet() const { return havePrev_ ? &prev_ : nullptr; }
    /// Nothing printed on the paper still in the printer (this sheet and the
    /// one above it).
    bool platenBlank() const;
    /// Paper out with no SELECT grace: the input buffer is held, not drained.
    bool paperHolds() const { return paperOut_ && !paperGrace_; }
    /// The mechanism stands still with its buffer kept: out of paper, or
    /// deselected with SELECT ([B] Apple, Technical Procedures ImageWriter
    /// II, Basics 1.2 rev. Aug 87, "Changed Features", Deselect Action —
    /// ImageWriter: "The entire buffer is printed before stopping";
    /// ImageWriter II: "At the most, 2 more lines are printed before the
    /// printer stops"; Basics 1.8 step 6: SELECT resumes the stopped self-
    /// test). [F] POM2 stops at once — inside "at the most 2 lines", how many
    /// is not measured. Settled by: SELECT pressed mid-job on a real one.
    bool bufferHolds() const { return paperHolds() || !online_; }
    /// Where the head is on the paper, for the panel. Inches; `headY` and
    /// `formTop` are measured from the top edge of the sheet under the head
    /// (`formTop` may be negative: the form began on the sheet above).
    struct PaperView {
        double sheetH = 11.0, headY = 0.0, formTop = 0.0, formLength = 11.0;
        bool noPaper = false;
    };
    PaperView paperView() const;
    /// Power cycle: every setting back to factory defaults, sheet cleared.
    void resetPrinterHard();
    /// Power cycle *and* throw away the completed-sheet stack.
    void clearAll();

    // ─── Raster access ───────────────────────────────────────────────────
    int          pageWidth()  const { return current_.w; }
    int          pageHeight() const { return current_.h; }
    const Page&  currentPage() const { return current_; }
    bool         currentPageBlank() const;
    /// Sheets ejected since this printer object was created (the front-panel POWER, a reset and Clear all leave it alone). MONOTONIC, unlike completedPageCount()
    /// whose stack is capped at kMaxPages and reused — an archiver comparing
    /// counts must use this or it silently misses pages that fell off the
    /// stack between two of its polls.
    size_t       sheetsEjected() const { return sheetsEjected_; }
    /// Paper still moving after the queue emptied: the last unit's motion,
    /// charged after it ran (advance), not paid off yet.
    bool         paperMoving() const { return credit_ < 0; }
    size_t       completedPageCount() const { return pages_.size(); }
    const Page&  completedPage(size_t idx) const { return pages_[idx]; }
    size_t       droppedPageCount() const { return droppedPages_; }
    /// Raster bytes held by the completed-sheet stack (the quantity
    /// `kMaxPageStackBytes` bounds).
    size_t       completedPageBytes() const;

    /// Expand an indexed page into top-down RGBA8 (4 bytes/pixel).
    static void pageToRgba(const Page& p, std::vector<uint8_t>& out);
    /// Palette entry for one indexed byte (see the file header encoding).
    static void indexToRgb(uint8_t v, uint8_t& r, uint8_t& g, uint8_t& b);

    // ─── Odometer / UI helpers ───────────────────────────────────────────
    uint64_t bytesReceived() const { return bytesIn_; }
    /// Bumped on every change to the current raster, so the viewer can
    /// skip re-uploading an unchanged texture.
    uint32_t revision() const { return revision_; }
    Status   status() const;

private:
    // ─── Page geometry ───────────────────────────────────────────────────
    int       dpi_;
    PaperSize paper_;
    bool      customPaper_ = false;
    IwModel   model_   = IwModel::ImageWriterII;
    PrinterSoundSink* sound_ = nullptr;
    bool      powered_ = true;
    bool      online_  = true;
    double    defaultPageWidth_  = 8.5;   // inches
    double    defaultPageHeight_ = 11.0;

    Page              current_;
    std::vector<Page> pages_;
    size_t            droppedPages_ = 0;
    uint32_t          revision_     = 1;
    uint64_t          bytesIn_      = 0;

    // ─── Printer state ([D] imagewriter.h:214-294 @ d0d70958) ───────────────────────────
    uint8_t  color_ = 7 << 5;             // COLOR_BLACK
    uint8_t  switcha_ = 0, switchb_ = ' ';
    /// Character positions per inch for MARGINS and TAB STOPS. [B] TR p. 60:
    /// the two proportional pitches count them at 9 (pica) and 10 (elite) to
    /// the inch, not at the 10 and 12 that `cpi_` carries — `cpi_` is also
    /// the fallback advance and the backspace step, which stay as they are.
    /// Only `ESC p` / `ESC P` set this; every fixed pitch clears kStyleProp
    /// and `columnCpi()` falls back to `cpi_` on its own.
    /// `docs/audits/parite-imagewriter-2026-11-01.md`, constat 3.
    double   columnCpi_ = 10.0;
    double   columnCpi() const { return (style_ & kStyleProp) ? columnCpi_ : cpi_; }
    /// [B] TR Table 5-14 p. 75: `ESC l 0` = "Insert CR before LF and FF
    /// (default)", `ESC l 1` = no insertion; Tables A-1 and A-2 both list
    /// "Carriage return insertion: On" after a hardware or software reset,
    /// and pp. 75-76: after a line feed "The printer is set to start the
    /// next line at the left margin". POM2 fed the paper without touching
    /// the carriage and ignored `ESC l`, so text ended with bare LFs came
    /// out as a staircase. `docs/audits/...`, constat 2.
    bool     crBeforeLf_ = true;
    uint8_t  msb_ = 0;                    // 255 = pass bit 7 through
    std::vector<uint8_t> reply_;          // see takeReplies
    ImageWriterSerialLink::Protocol serialProtocol_ = ImageWriterSerialLink::Protocol::Hardware;
    ImageWriterDip dip_;                  // as set (setDip)
    ImageWriterDip dipActive_;            // as read at the last power-on
    bool           formFollowsPaper_ = true;
    /// The power-on and `ESC c` defaults that come from the switches
    /// (language, pitch, perforation skip, form length, protocol): the
    /// ImageWriter II's only (ImageWriter_Panel.cpp).
    void applyDipDefaults();

    // ── The print line and software select (ImageWriter_LineBuffer.cpp) ──
    /// Everything a command inside a line can change, so `CAN` can undo it.
    struct LineState {
        double   curX = 0, curY = 0, cpi = 12, actcpi = 12, columnCpi = 10;
        double   extraIntraSpace = 0, hmi = -1, lineSpacing = 1.0 / 6.0;
        double   leftMargin = 0.25, topMargin = 0, bottomMargin = 11, pageHeight = 11;
        double   formTop = 0;                // formTopAbs_ (ESC v moves it)
        double   tabs[32]{};
        uint16_t style = 0;
        uint8_t  printRes = 2, color = 7 << 5, switcha = 0, switchb = ' ';
        uint8_t  numTabs = 0, verticalDot = 0, customFont = 0;
        double   definedUnit = 96;
        Quality  quality = Quality::Draft;
        bool     crBeforeLf = true, mouseText = false;
        int8_t   guestA8 = -1;
    };
    LineState            lineStart_;
    bool                 lineInked_ = true;      // false: the band is not saved yet
    int                  lineBandY0_ = 0;        // the band's first raster row
    double               lineBandSheet_ = 0.0;   // sheetTopAbs_ when it was copied
    std::vector<uint8_t> lineBand_;              // its pixels before the first dot
    bool                 softDeselected_ = false;
    bool                 hexDump_ = false;       // powerOn(PowerOnHold::Select)
    /// A guest `ESC c` came while a printed sheet was on the platen: the next
    /// job is continuing on it (no paper moves at ESC c, TR p. 87). Cleared
    /// when the sheet leaves. For the panel.
    bool                 continuingSheet_ = false;
    std::vector<GlyphRecord>* glyphTap_ = nullptr;
    size_t               lineGlyphMark_ = 0;     // tap size at the line's start
    bool                 sheetInked_ = false;    // a dot since the sheet came in (panelStatus)
    CableView            cableView_;
    /// The self-test's byte stream, printed by the mechanism like any job.
    std::vector<uint8_t> selfTestStream() const;
    void hexDumpByte(uint8_t raw);
    void beginLine();
    void noteLineInk();
    void cancelLine();
    /// DC3 / DC1 with A-5 open; `true` if it changed the selection.
    bool softSelectByte(uint8_t raw);
    /// `ESC ?` on the ImageWriter II (the I and the DMP have no such
    /// command): "IW10", "C" with the four-colour ribbon fitted, then a CR
    /// (ImageWriterSerialLink.h). POM2 has no SheetFeeder, so never "F".
    void queueIdentification()
    {
        if (model_ != IwModel::ImageWriterII) return;
        const std::string id = ImageWriterSerialLink::identification(
            ribbon_ == Ribbon::FourColour, false);
        // [C] IW II ROM $217A: one 8-byte buffer whose send pointer each
        // `ESC ?` resets — a new request REPLACES what is not sent yet,
        // replies never queue.
        reply_.assign(id.begin(), id.end());
    }

    // ─── Custom characters ([B] ImageWriter II Tech. Ref. ch. 7, pp. 94-98) ──
    // `ESC -` / `ESC +` pick an 8- or 16-dot maximum and erase the set;
    // `ESC I KEY WIDTH DATA… … CTRL-D` loads it; `ESC '` / `ESC *` print
    // from it and `ESC $` returns to the standard font. Kept across a
    // software reset (the manual says so) and lost at power-off.
    struct CustomGlyph {
        uint8_t width = 0;                // dot columns; 0 = not defined
        bool    lowerWires = false;       // wires 2-9 instead of 1-8
        uint8_t cols[16]{};               // bit 0 = top wire
    };
    enum class CustomLoad : uint8_t { Off, Key, Width, Data };
    CustomGlyph customGlyphs_[256]{};
    bool        customWide_  = false;     // ESC + (16-dot maximum)
    CustomLoad  customLoad_  = CustomLoad::Off;
    uint8_t     customKey_   = 0;
    uint8_t     customWidth_ = 0;         // as sent: the bytes to consume
    uint8_t     customPos_   = 0;
    uint8_t     customFont_  = 0;         // 0 standard, 1 ESC ', 2 ESC *
    /// `ESC &`: $40-$5F print the MouseText glyphs until `ESC $` ([B] TR
    /// Table 4-2); Table A-2 puts it back to "Standard ASCII" at ESC c.
    bool        mouseText_   = false;
    void feedCustomLoad(uint8_t raw);
    void execCustomCharEscape(uint8_t cmd);   // ESC - + I ' *
    void abandonPendingInput();   // ESC c and power-off
    void clearCustomGlyphs();
    const CustomGlyph* customGlyphFor(uint8_t ch) const;
    void renderCustomGlyph(const CustomGlyph& g);
    double customDotPitch() const;

    double   curX_ = 0.0, curY_ = 0.0;    // print head, inches

    uint16_t escCmd_  = 0;
    bool     escSeen_ = false, fsSeen_ = false;

    // The vertical format unit and the 8510A / NEC commands
    // (ImageWriter_CItoh.cpp). `vfuTable_` is one channel mask a form line,
    // empty for the default format; `vfuSkipIn_` is what lies below the BOF
    // line, skipped by a line feed.
    std::vector<uint8_t> vfuTable_, vfuLoad_;
    double   vfuSkipIn_ = 0.0, vfuFormIn_ = 0.0, vfuDefaultIn_ = 11.0;
    uint8_t  vfuPhase_ = 0, vfuKey_ = 0;  // 1 / 2 = byte of a pair, 3 = RS due
    bool     incremental_ = false;        // ESC [ (8510A, NEC)
    bool hasVfu() const;
    int charsetIndex() const;
    void olderHeadSwitches();
    void setLineSpacing(double inches);
    double formLineIn_ = 1.0 / 6.0;      // the spacing the form is measured in
    bool isProwriter() const;
    void vfuDefault();
    void vfuReset(bool softReset);
    void vfuBegin();
    void vfuCancel();
    bool vfuByte(uint8_t ch);
    void vfuFeed(int channel);
    void microFeed(int n);
    void verticalTab();
    bool usChannel(int n);
    bool prowriterEsc(uint8_t& ch);
    bool tabListError(double stop, bool set);              // ImageWriter_CItoh.cpp
    void setLeftMarginColumn(int column, double cpi);
    // The ImageWriter I's own ways (ImageWriter_CItoh.cpp).
    bool badCountByte(uint8_t ch);
    bool overstrikeByte(uint8_t ch);
    void keptPropDots();
    bool graphicsWrap() const
    { return model_ == IwModel::ImageWriterI && rightMargin_ >= kHomeX + 8.0 - 1e-9; }
    uint8_t  propDots_  = 0;              // ESC s n, for the next proportional pitch
    bool     bsPending_ = false;          // CTRL-H seen: the next byte overprints
    uint8_t  numParam_ = 0, neededParam_ = 0;
    uint8_t  params_[20]{};

    uint16_t style_ = 0;
    // ESC/P double width has two sources: ESC W / ESC ! bit 5 (persistent)
    // and SO / ESC SO (one line, cancelled by CR, LF, FF or DC4 — ESC/P
    // reference). They shared kStyleDoubleWidth alone, so `SO "TITLE" CR LF`
    // printed the whole document expanded and DC4 cancelled an ESC W 1.
    bool diabloShadow_  = false;   // ESC W on the Diablo head
    bool epsonWide_     = false;
    bool epsonLineWide_ = false;
    void endEpsonLineWide()   // CR / LF / FF / DC4; ESC W 1 is untouched
    {
        if (!epsonLineWide_) return;
        epsonLineWide_ = false;
        if (!epsonWide_) { style_ &= static_cast<uint16_t>(~kStyleDoubleWidth); updateMetrics(); }
    }
    double   cpi_ = 12.0, actcpi_ = 12.0;
    uint8_t  verticalDot_ = 0;

    double   topMargin_ = 0.0, bottomMargin_ = 11.0;
    double   leftMargin_ = 0.25, rightMargin_ = 8.5;
    double   pageWidthIn_ = 8.5, pageHeightIn_ = 11.0;
    double   lineSpacing_ = 1.0 / 6.0;

    double   horiztabs_[32]{};
    uint8_t  numHorizTabs_ = 0;

    uint8_t  printRes_ = 2;               // pitch → graphics density index
    Quality  quality_  = Quality::Correspondence;   // ESC a n
    Quality  panelQuality_ = Quality::Draft;       // the Print Quality button
    double   extraIntraSpace_ = 0.0;
    double   definedUnit_ = 96.0;
    double   hmi_ = -1.0;                 // horizontal motion index override

    Ribbon   ribbon_ = Ribbon::FourColour;   // see setRibbon()

    // ─── Line-feed-after-CR switch (see setAutoFeedMode) ─────────────────
    AutoFeed feedMode_       = AutoFeed::Auto;
    bool     feedLatchedOff_ = false;   // Auto saw the guest's own LF
    bool     crJustFed_      = false;   // last byte was a CR that fed
    /// The guest's A-8 (ESC D / ESC Z with bit 7, [B] TR Table 5-15): see
    /// guestA8(). Cleared by a reset and by a choice in the panel, which
    /// takes the switch back (setAutoFeedMode).
    int8_t   guestA8_        = -1;
    /// The previous command byte was a CR — A-7 open lets LF / FF act only
    /// "immediately following a carriage return" ([B] TR p. 35).
    bool     prevCr_         = false;

    // ─── Mechanism pacing (see queueBytes/advance) ───────────────────────
    Speed                speed_ = Speed::Draft;
    std::vector<uint8_t> pending_;
    size_t               pendingHead_ = 0;
    /// Banked mechanism time, in cycles of `timebaseHz_` (negative while
    /// an unpaced eject is being paid for). Integer, so advancing is
    /// associative (see advance).
    int64_t              credit_ = 0;
    double               timebaseHz_ = 1022727.0;
    double               tickFraction_ = 0.0;   // tick()'s carried cycle
    /// Cycles the next unit needs (nextUnitCost, priced; see advance).
    int64_t nextUnitNeed() const;
    int64_t cyclesFor(double seconds) const;
    int64_t unpacedUnitCycles() const;
    int64_t ejectCycles() const;

    /// Seconds the mechanism needs to consume `ch` in the current state
    /// (glyph, dot column, carriage return, paper feed, or a free
    /// command byte). 0 in `Instant` mode.
    double byteCost(uint8_t ch) const;

    /// Cost of the next unit of work a drain will do: an outstanding
    /// repeat byte if there is one, else the byte at the head of the
    /// queue. 0 when there is nothing left to do.
    double nextUnitCost() const;

    // ─── Repeat expansion: ESC R / ESC V / ESC U (see printRepeatUnit) ───
    // Three commands ask, from one input byte, for work proportional to a
    // parameter the guest chooses:
    //
    //   ESC R nnn c        up to  999 copies of one character
    //   ESC V nnnn c       up to 9999 copies of one dot column
    //   ESC U nnnn abc     up to 9999 copies of one 24-pin dot column
    //
    // Expanding a run inside the byte that completes the sequence put all
    // of it inside one `tick()`, which neither budget below can bound —
    // both are only checked BETWEEN input bytes — and which `byteCost`
    // charged nothing for, since `numParam_ < neededParam_` holds on the
    // terminating byte (it is a register load). Measured: `ESC R 999 $0C`
    // (999 form feeds) 773 ms in one tick at Letter/144 dpi and 13.8 s at
    // Ledger/288 dpi, rolling the user's whole 32-sheet tray away in the
    // same frame; a stream of `ESC U 9999` 1.4 s in one catch-up tick
    // against 9 ms for the same backlog of plain text.
    //
    // So a run is resumable state instead: a drain emits ONE byte of the
    // pattern per iteration, priced by `byteCost` like any other byte the
    // mechanism consumes, and may yield with the remainder outstanding.
    // Clamping the count is not an alternative — a real printer really does
    // print 999 characters — and truncating a valid job would be silent
    // output corruption.
    //
    // ESC V / ESC U set the bit-image state up ONCE for their whole run
    // (`setupBitImage(printRes_, nnnn)`), so each outstanding byte flows
    // through `printBitGraph` and is priced at the dot-column rate; the
    // pattern is 1 byte for ESC R/V and the 3-byte column for ESC U.
    uint8_t  repeatPat_[3]{};
    uint8_t  repeatPatLen_ = 1;
    uint8_t  repeatPatPos_ = 0;
    uint32_t repeatRemaining_ = 0;      // pattern bytes still owed
    /// ESC V / ESC U force bit 7 through for the duration of their run
    /// (phase 1 sets `msb_ = 255`); the reference restores it when the run
    /// ends ([D] imagewriter.cpp:735, 757 @ d0d70958), which is now a tick or more later.
    bool     repeatRestoresMsb_ = false;

    /// Emit one outstanding pattern byte. Goes through
    /// `printCharInternal`, so a repeat run still counts as the handful of
    /// bytes the interface card delivered.
    void printRepeatUnit();

    /// Odometer + raw capture + trace for one byte the card delivered, then
    /// interpret it. Any repeat run the byte starts is left OUTSTANDING for
    /// the caller to drain: `tick()` spends it against the mechanism
    /// budget, `printChar()` runs it out on the spot.
    void acceptByte(uint8_t ch);

    /// Arm a repeat run of `count` bytes cycling through `pat[0..len)`.
    void armRepeat(const uint8_t* pat, uint8_t len, uint32_t count,
                   bool restoresMsb);

    // (No stall watchdog since 2026-11-30: it existed for a credit cap that
    // could make a form feed unaffordable. In the machine's time there is no
    // cap — a paused machine banks nothing — and every unit's price is
    // bounded by kMaxUnitSeconds, so every unit is eventually afforded.)

    // ─── Backlog catch-up (see queueBytes/advance) ───────────────────────
    // The mechanism may never fall more than `kMaxBacklog` behind the
    // card: hours of queued "mechanism time" parked on the heap is a leak
    // in all but name. Past that, Draft/NLQ pacing yields and the printer
    // catches up — but it must catch up OVER TIME. Draining the
    // backlog inside `queueBytes()` (which is what this used to do) ran it
    // synchronously on the UI thread, from `pumpImageWriter()`: measured
    // 852 ms for plain text and 301 s for a form-feed storm, each in ONE
    // frame — the window stops repainting while audio and the CPU worker
    // carry on, which reads as a hard freeze rather than a slow printer.
    // There is no credit cap since 2026-11-30 (advance: integer credit,
    // no cap); only these prices bound the *work*. Sheets are budgeted separately from bytes
    // because an eject copies a whole page raster (~1.9 MB at Letter/144),
    // so a one-byte FF is four orders of magnitude dearer than a glyph.
    // Budgets sized against measured cost: ~0.8 us per glyph and ~0.5 ms
    // per eject (a Letter/144 raster memcpy), so 16 KiB + 4 sheets is
    // ~13 ms — under a 60 Hz frame — and clears the 1 MiB arming
    // threshold in about a second at x1. Since 2026-11-30 they are PRICES in
    // the machine's time rather than per-call caps (advance: one unit
    // 1/(60 x kCatchUpBytes) s, an eject 1/(60 x kCatchUpSheets) s), which
    // keeps the same rate at x1 and keeps advancing associative.
    static constexpr size_t kMaxBacklog    = 1u << 20;    // arm catch-up
    static constexpr size_t kHardBacklog   = 4u << 20;    // drop past this
    static constexpr size_t kCatchUpBytes  = 16u << 10;   // per 60th of a second
    static constexpr size_t kCatchUpSheets = 4;           // per 60th of a second
    bool   catchUp_       = false;
    size_t droppedInput_  = 0;
    size_t sheetsEjected_ = 0;   // monotonic; budgets the eject rate

    /// Drop the consumed prefix of `pending_` (or clear it when the queue
    /// has drained). Shared by the paced and catch-up drains.
    void compactPending();

    // ─── Trace log ───────────────────────────────────────────────────────
    std::vector<uint8_t> raw_;         // see rawStream()
    std::FILE*  trace_       = nullptr;
    std::string tracePath_;
    double      traceClock_  = 0.0;    // seconds of mechanism time, for stamps
    uint64_t    traceCycles_ = 0;
    uint8_t     traceRow_[16]{};
    int         traceRowLen_ = 0;
    uint64_t    traceOffset_ = 0;
    void traceByte(uint8_t ch);
    void traceFlushRow();
    void traceCommand();

    /// Bit-image state ([D] imagewriter.h:254-262 @ d0d70958).
    struct BitGraph {
        uint16_t horizDens = 72, vertDens = 72;
        bool     adjacent  = true;
        uint8_t  bytesColumn = 1;
        uint32_t remBytes  = 0;
        uint8_t  column[6]{};
        uint8_t  readBytesColumn = 0;
        /// Bit 7 is the TOP dot (Epson ESC/P) instead of bit 0 (C. Itoh).
        /// Get this wrong and every graphic comes out mirrored vertically in
        /// 8-pixel stripes, which still looks like a picture — so it is
        /// pinned by a round trip rather than by eye.
        bool     msbTop = false;
        /// Consume the body and plot nothing. Set when the FITTED head has no
        /// hardware for the graphics command that opened this run (an `ESC *`
        /// aimed at an MX-80, say): the count has already been parsed, so the
        /// data bytes must be eaten or they print as a screenful of text.
        /// A density of 0 cannot express this — `dotW = 1/horizDens` would go
        /// infinite and fillDots would clamp it to a filled row.
        bool     swallow = false;
        double   ips = 0.0;   ///< Epson: carriage speed of this pass; 0 = half the draft rate
    } bitGraph_;

    // ESC/P parameter collection. Separate from `params_` because the two
    // grammars disagree on how many bytes a command takes and on whether
    // they are ASCII digits (C. Itoh) or raw values (Epson).
    uint8_t  epsonParams_[4]{};
    uint8_t  epsonCount_ = 0;
    uint8_t  epsonNeed_  = 0;
    // ESC/P lists and bodies (ImageWriter_EscP.cpp, FX vol. 2 App. B):
    // ESC D / ESC B / ESC b collect bytes until NUL or a value not above the
    // previous one. Skip ESC & data and unsupported ESC ^ bodies.
    uint8_t  epsonListCmd_     = 0;       // 'D', 'B', 'b' while collecting
    bool     epsonListChannel_ = false;   // ESC b: the channel byte comes first
    int      epsonListPrev_    = -1;
    enum class EpsonHighBit : uint8_t { AsSent, On, Off };   // ESC # / > / =
    EpsonHighBit epsonHighBit_ = EpsonHighBit::AsSent;
    bool     eighthDataBit_    = false;   // setEighthDataBit
    bool     epsonItalicCode(uint8_t raw) const;
    std::array<uint8_t, 4> epsonGfxMode_{ 0, 1, 2, 3 };   // ESC K/L/Y/Z as ESC * modes (ESC ?)
    uint32_t epsonSkip_        = 0;       // body bytes left to swallow
    std::vector<double> epsonHTabs_;      // inches from the left margin; columns on the MX Graftrax
    bool     epsonHTabsSet_    = false;   // false = power-on stops, every 8 Pica
    /// Room for one line feed between `top` and `bottom` without an eject
    /// (lineFeed ejects when curY_ > bottomMargin_ - lineSpacing_).
    bool pageHoldsALine(double top, double bottom) const
    { return bottom - top >= 2.0 * lineSpacing_ - 1e-9; }
    std::vector<double> epsonVTabs_;      // inches from top of form
    bool     epsonRightSet_    = false;   // ESC Q since the last reset
    /// Where a line of text ends: the right margin, but 132 columns in
    /// Compressed until ESC Q moves it ([B] FX Series vol. 2 p. 290, page image:
    /// "132 characters per 8-inch line, but can print 137 characters if the
    /// right margin is changed"; the MX III 132).
    double   lineEnd() const;
    double   wrapFullLine(uint8_t ch, double advance);
    bool     epsonVTabsSet_    = false;   // false = power-on stops, every 2 lines at 1/6"
    void     epsonListByte(uint8_t ch);
    void     epsonTab();
    void     epsonVerticalTab();

    /// ASCII → CP437 glyph index. Identity except for the ten positions
    /// the international soft-switches (A-1..A-3) remap.
    uint8_t  curMap_[256]{};

    // ─── Internals ───────────────────────────────────────────────────────
    /// `keepPaper`: no paper motion, the head home — the guest's `ESC c`
    /// ([B] TR p. 87, Table A-2 "Top of form: Unchanged") and the panel's
    /// POWER (Table A-1, "Top of form: Current position of print head").
    /// `softReset`: `ESC c` — the switches are not re-read and the Print
    /// Quality button keeps its choice; otherwise a power-on.
    void resetPrinter(bool keepPaper = false, bool softReset = false);
    void rebuildPage();
    void newPage(bool save, bool resetx);
    /// ESC v: the top of form where the head is.
    void setTopOfForm();
    // ImageWriter_Paper.cpp — sheets in, sheets out.
    void retireSheet(Page& sheet);
    void syncPaper(bool finalize);
    void normaliseForm();
    void restartStack();
    Page      prev_;                    // the sheet above the head, still attached
    bool      havePrev_ = false;
    double    sheetTopAbs_ = 0.0;       // top edge of current_ on the strip, inches
    double    formTopAbs_  = 0.0;       // top of form on the strip (curY_ = 0 there)
    double    paperEndAbs_ = -1.0;      // trailing edge of the paper, < 0 = endless
    PaperKind paperKind_ = PaperKind::Fanfold;
    int       stackSheets_ = 0;
    bool      noPaper_ = false;
    bool      paperOut_ = false;        // the sensor tripped: Error light, deselected
    bool      paperSensor_ = true;      // ESC O off / ESC o on (TR p. 74)
    bool      paperGrace_  = false;     // SELECT pressed with paper out: one line
    bool      unidirectional_ = false;  // ESC > (TR p. 63)
    DotShape  dotShape_ = DotShape::Round;
    bool      dotPasses_ = true;
    // One round dot's ink, precomputed per page density (ImageWriter_Paper.cpp):
    // 8 x 8 sub-pixel phases of a (2R+1)^2 stamp.
    std::vector<uint8_t> dotStamp_;
    std::vector<uint8_t> dotStampBox_;  // per phase: first/last inked column, row
    // The same stamp, one 8-pixel word per row (2R+1 <= 8 for every wire at
    // every density up to kMaxDpi), and per row the lanes the dot inks: the
    // whole row of a dot in one word operation instead of eight.
    std::vector<uint64_t> dotStampWord_;
    std::vector<uint64_t> dotStampMask_;
    int       dotStampR_ = 0;
    double    dotStampKey_ = -1.0;     // wire diameter in pixels it was built for
    void ensureDotStamp(double wirePx);
    void inkBox(Page& pg, double xInch, double yInch, double wInch, double hInch,
                double cellW, double cellH, double wire, uint8_t color);
    // strikePass's cache, direct-mapped: one pass's ink (0-31 a pixel, as a
    // round dot adds it) and the lanes it touches, from (ox, oy) pixels off
    // the origin's pixel, `words` 8-pixel words wide.
    struct InkPass {
        uint64_t content[2] = {0, 0};
        double   geom[5] = {};
        double   wirePx = -1.0;
        int      phase = -1;
        int      ox = 0, oy = 0, words = 0, rows = 0;
        std::vector<uint64_t> ink, lane;
    };
    std::vector<InkPass> inkPasses_;
    size_t               inkPassCount_ = 0;
    // strikeColumn's tables, for one geometry: a column's ink by phase and
    // pattern, four pins (16) and a whole byte (256, bit t = the dot t from
    // the top, made by adding its two halves), the words in one pool (per
    // row and word: ink, then the lanes it touches).
    struct ColumnInk {
        int32_t at = -1;              // pool offset; -1 not made yet
        int16_t ox = 0, oy = 0;       // first pixel off the origin's pixel
        uint8_t words = 0, rows = 0;  // rows 0: no ink
        bool    split = false;        // a byte whose halves do not share words
    };
    std::vector<ColumnInk> columnNibbles_;   // [phase * 16 + pattern]
    std::vector<ColumnInk> columnBytes_;     // [phase * 256 + byte]
    std::vector<uint64_t>  columnPool_;
    double                 columnGeom_[5] = {};
    int                    columnHalf8_ = 0; // four dots' height, 1/8 pixels
    const ColumnInk& columnNibble(int phase, unsigned bits, double wire);
    const ColumnInk& columnByte(int phase, unsigned byte, double wire);
    bool layColumnInk(const ColumnInk& c, int bx, int by, uint64_t bandAll);
    void passOrigin(double xInch, double yInch, int& bx, int& by, int& phase) const;
    bool layPass(const InkPass& p, int bx, int by);
    std::vector<double>  passXy_;      // strikePass's scratch, kept for its capacity
    Page                 passPage_;
    void updateSwitch();
    void updateMetrics();
    /// `style_` with the modes an Epson masks removed (ImageWriter_EscP.cpp).
    uint16_t effectiveStyle() const;
    void selectDefaultMap();

    /// printChar() minus the byte odometer — `printRepeatUnit` re-enters
    /// here so a 200-character `ESC R` run counts as the six bytes the
    /// interface card actually delivered.
    void printCharInternal(uint8_t ch);

    bool processCommandChar(uint8_t ch);
    void renderGlyph(uint8_t ch);
    /// Half-height / super / subscript cell: first row, row pitch, rows kept.
    void scriptCell(double& top, double& dotH, int& rowLimit, int rows) const;
    /// Character-ROM bank the current quality + proportional state selects,
    /// the glyph it holds for `ch` (nullptr = fall back to the bundled font),
    /// and the advance a proportional face asks for (0 = use the pitch cell).
    const IwRomBank&      currentBank() const;
    /// True when this head has no hardware for `cmd`: it goes with its ESC.
    bool                  modelIgnoresEsc(uint8_t cmd) const;
    /// True when the fitted ESC/P head has `feature` (`IwEscPFeature`).
    bool                  modelHasEscP(uint32_t feature) const;

    // ── Diablo 630 (LaserWriter emulation mode) ──────────────────────────
    // A third parser over the SAME mechanism, on the FX-80's precedent.
    // Motion is by INDEX here — an HMI in 1/120 in and a VMI in 1/48 in
    // replace pitch and line spacing — and there are no graphics commands at
    // all, so nothing below the command layer changes.
    bool processDiabloChar(uint8_t ch);
    void execDiabloEscape();
    /// The motion indices land straight in the mechanism's existing `hmi_`
    /// and `lineSpacing_` — `hmi_` is already "the guest saying move exactly
    /// this far, which outranks the font" (see printCharInternal), which is
    /// what a Diablo HMI is outside proportional mode (inside it, it sizes
    /// the space and the tabs only). No parallel state.
    uint8_t diabloCmd_ = 0;
    uint8_t diabloNeed_ = 0;
    /// Column tab stops, inches from the left edge. The 630 sets them at the
    /// CURRENT position (ESC 1) rather than by number.
    // Bounded like the ESC/P head's racks (32 horizontal / 16 vertical): a
    // real 630 has one bit per column position, and `ESC 1` / `ESC -` cost no
    // mechanism time, so an unbounded rack was a guest-driven UI-thread
    // freeze. Both are kept sorted and deduplicated.
    static constexpr std::size_t kMaxDiabloTabs  = 32;
    static constexpr std::size_t kMaxDiabloVTabs = 16;
    std::vector<double> diabloTabs_;
    std::vector<double> diabloVTabs_;   // ESC - stops, inches from the top of the page

    // ── Epson ESC/P (printer plan phase C3) ──────────────────────────────
    // A second parser over the SAME mechanism. Everything below the command
    // layer — the page, the dot plotter, the ribbon, the pacing, the paper —
    // is shared; only the byte grammar differs.
    bool processEpsonChar(uint8_t ch);
    void execEpsonEscape();
    /// Arm an ESC/P bit image: `dotsPerInch` horizontal density and `columns`
    /// column bytes. Epson packs bit 7 as the TOP dot, the opposite of the
    /// C. Itoh family — see `bitGraph_.msbTop`.
    void setupEpsonBitImage(uint8_t mode, uint32_t columns);
    const iwrom::IwGlyph* romGlyph(uint8_t ch) const;
    double                glyphAdvance(uint8_t ch) const;
    void setupBitImage(uint8_t dens, uint32_t numCols);
    void printBitGraph(uint8_t ch);

    /// Strike the head over [x, x+w) x [y, y+h) inches in the current ribbon
    /// colour. `cellW` x `cellH` is ONE strike's cell (0 = the whole box):
    /// a box wider than that is the head striking along it (bold's half-dot
    /// second pass, double width, an underline). Square dots fill the box;
    /// round dots (`DotShape::Round`, the default on the ImageWriters) put a
    /// pin of the wire's diameter at the centre of every strike in it
    /// (ImageWriter_Paper.cpp).
    void fillDots(double xInch, double yInch, double wInch, double hInch,
                  double cellW = 0.0, double cellH = 0.0);

    /// One pass of the head at once: every dot of a glyph, or of a graphics
    /// column, each `fillDots(x + dx, y + dy, inkW, inkH, cellW, cellH)`.
    /// With round dots the pass's ink is computed once per (what is struck,
    /// sub-pixel phase of its origin) and laid down eight pixels at a word —
    /// per dot, the round pin costs far more than the square cell did, and
    /// most passes repeat. `content` + `geom` name what is struck: equal
    /// keys must mean equal dots. `emit` lists the offsets (x, y pairs, in
    /// inches) only when the pass is not cached. Returns false when the pass
    /// must go dot by dot: square dots, or the pass reaching the edge of the
    /// sheet or the sheet above (ImageWriter_Paper.cpp).
    struct PassDots {
        uint64_t content[2] = {0, 0};
        double   geom = 0.0;               // anything else the offsets depend on
        double   inkW = 0.0, inkH = 0.0, cellW = 0.0, cellH = 0.0;
        void   (*emit)(const void* ctx, std::vector<double>& xy) = nullptr;
        const void* ctx = nullptr;
    };
    bool strikePass(double xInch, double yInch, const PassDots& pass);
    /// A graphics column (`bytes` of `column`, pin order per `msbTop`), as
    /// strikePass, a byte at a time through a table indexed by its pattern
    /// and phase, for round dots of `wire` inches (0: none, square dots).
    /// Returns the bytes (bit i) still to strike dot by dot — all of them
    /// with square dots.
    unsigned strikeColumn(double xInch, double yInch, const uint8_t* column, int bytes,
                          bool msbTop, double inkW, double dotW, double dotH, double wire);
    void buildPass(InkPass& p, const PassDots& pass, int phase, double wire);

    void lineFeed();
};

} // namespace pom2

#endif // POM2_IMAGEWRITER_H

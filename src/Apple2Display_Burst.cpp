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

// Apple2Display_Burst.cpp — the colour burst, scanline by scanline, in every
// colour-composite pipeline. One concern: turning the Apple's burst
// (ColourBurst.h) and the monitor's answer to it (BurstMonitor.h) into what
// each pipeline paints. DEV.md § Colour burst.
//
// What each line's graphics dots get (pom2::LineChroma):
//   Normal     colour as before;
//   Killed     luminance only: the dot stream where the dot pattern
//              reaches the monitor (NTSC: the 1-bit stream; PAL with the
//              Apple's trap out: through the monitor's luminance response,
//              kTrapOutStripeContrast),
//              the colour's luminance elsewhere (LUT/MAME and AppleWin); the
//              luminance FIR (OpenEmulator demod);
//   any coloured line whose trap is out (PAL): the dot pattern's stripes in
//              its luminance — the OE demod's wide kernel; added to the
//              painted colour by the LUT/MAME and AppleWin pipelines;
//   Reduced    PAL: chroma partly there — coming back after the killer
//              releases, or fading out after a cut (BurstMonitor.h kCutLines);
//   (Normal with gain > 1: PAL, the A.C.C. raised after weak bursts;)
//   VInverted  PAL: R-Y negated (LUT/AppleWin: per pixel in Y'UV; OE: V);
//   VCancelled PAL: R-Y zero (the delay line averaged opposite phases).
// Text dots:
//   PAL — the LS175 colour-word latch (UA15) has GR+2 on its /CLR, so no
//     chroma leaves the Apple wherever the picture is text: [B] Sather
//     Fig. 8.6 / pp. 8-16..8-19; [D] AccurApple @ 15ed7739
//     composite_to_rgb.wgsl:455-466 cuts it per character the same way.
//     The MIXED band's crisp text was already right; a TEXT segment on a
//     line that also shows graphics now has its chroma cut column by column
//     in the OE demod; AppleWin's decoder reads its black-and-white table
//     in those columns (renderAppleWinFrame).
//   NTSC — no such latch: text dots carry chroma whenever the monitor's
//     colour is on. [B] Sather, Understanding the Apple IIe p. 8-16:
//     "Coloring of TEXT characters does occur in MIXED GRAPHICS mode
//     because the COLOR BURST is not turned off, even during TEXT time";
//     Understanding the Apple II p. 8-5 says the same of the ][. Sources
//     re-read on the page images on 2026-12-05, the owner having asked
//     whether this is really what the machine does:
//     [B] Understanding the Apple IIe p. 8-6: "The COLOR BURST is not
//         inhibited during TEXT time in MIXED mode, so the four lines of
//         text at the bottom of the screen in MIXED displays have coloration
//         (green, violet, and white ...)"; p. 8-16 (above): CLRGATE' follows
//         the TEXT soft switch, not text TIME.
//     [B] Understanding the Apple II p. 8-5 and Appendix G p. G-2: "In
//         Revision 1 or later, TEXT mode text is white, but MIXED MODE text
//         is violet, green, and white."
//     [D] AppleWin NTSC.cpp @ d3c98bae, OpenEmulator AppleIIVideo.cpp
//         @ 8288db41 and izapple2 @ 9d8aafa5 decode MIXED text in colour;
//         MAME apple2video.cpp @ caca3844 does only with its "Text color"
//         setting, which is off by default — against both books.
//     [E] The //c: Apple's //c Technical Reference (© 1984, 1986; printing
//         of March 1987) is silent on MIXED text (p. 98, pp. 257-258),
//         taken as the //e's — on [B]
//         ground for the gate itself: the //c's burst gate is the IOU's
//         CLRGAT' (Table 11-8 p. 243, OCR), from the same H counts (p. 258),
//         as on the //e. Settled by: a //c on a colour composite monitor in
//         MIXED.
//     So the composite-signal pipelines (OE GPU/CPU, AppleWin) demodulate
//     the MIXED band with the rest of the picture: fringed text, as on the
//     machine.
//     Whatever "Sharp text" says, since 2026-12-05: that setting is about
//     full-screen TEXT, where the burst is off and a real monitor's picture
//     IS crisp; until then it also kept the band crisp, and it is on by
//     default — so an NTSC machine showed, out of the box, the one thing
//     Sather says it does not. The LUT/MAME pipelines draw the band crisp
//     by default, as MAME does ([D] its "Text color" setting, Off by
//     default: MixedTextChoice.h). The CRT Settings' "MIXED text" choice
//     (NtscParams::mixedText) moves both: "Coloured" has the LUT pipelines
//     decode the band's dot stream through their own artifact table, as
//     their graphics are (colourMixedBandFromTable, below); "Crisp" keeps
//     the band crisp in every pipeline.
// Monochrome monitors and the Le Chat Mauve's RGB are untouched: there is
// no burst on those wires.
// The killer is TAKEN to come after the monitor's delay line ([F], an
// inference: the two readings and what settles it are in
// Apple2Display_OeDemod.cpp): a line's gain multiplies what the delay line averaged,
// so the first Killed line under a coloured one is grey in every pipeline.
// Until 2026-12-05 the OE demod's own delay line ("PAL composite") took the
// gain before the average and left half of the line above's chroma there.
//
// Cost: computeBurstResponse scans the frame's events for a TEXT or MIXED
// edge; with neither and TEXT off (every frame of nearly every program) it
// returns there, and nothing else in this file runs. When a frame does have
// work, what needs the machine (the dot stream, the 560 domain, the masks)
// is done in render() under the caller's lock, and the per-pixel painting
// is deferred to paintPendingBurst(), outside it (since 2026-12-05).

#include "Apple2Display.h"
#include "Apple2VideoDecode.h"
#include "AppleWinNtsc.h"
#include "BurstMonitor.h"
#include "ColourBurst.h"
#include "Memory.h"
#include "MixedTextChoice.h"
#include "PalColourEncoder.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

constexpr std::uint64_t kAllCols = (std::uint64_t{1} << 40) - 1u;

bool graphicsAt(const Memory::DisplayState& s, int y)
{
    return !s.textMode && !(s.mixedMode && y >= 160);
}

/// The MIXED band's text (not TEXT mode's): the rows fillCompositeSignal
/// leaves black for crisp text unless mixedTextDots_ (Apple2Display.cpp
/// mixedBand).
bool bandTextAt(const Memory::DisplayState& s, int y)
{
    return !s.textMode && s.mixedMode && y >= 160;
}

pom2::BurstRules rulesFor(std::uint8_t board)
{
    switch (board) {
        case 1:  return pom2::kBurstIIPreRev7;
        case 2:  return pom2::kBurstIIRev0;
        default: return pom2::kBurstIIe;
    }
}

// B-Y scaled by `ku`, R-Y by `kv` in Y'UV (the line's chroma gain and R-Y
// factor), luminance kept (BT.601, the matrix the OE demod uses).
std::uint32_t scaleUV(std::uint32_t px, float ku, float kv)
{
    const float r = static_cast<float>(px & 0xFFu);
    const float g = static_cast<float>((px >> 8) & 0xFFu);
    const float b = static_cast<float>((px >> 16) & 0xFFu);
    const float y = 0.299f * r + 0.587f * g + 0.114f * b;
    const float u = ku * 0.492f * (b - y);
    const float v = kv * 0.877f * (r - y);
    auto cl = [](float c) {
        return static_cast<std::uint32_t>(std::clamp(c, 0.0f, 255.0f) + 0.5f);
    };
    const std::uint32_t R = cl(y + 1.139883f * v);
    const std::uint32_t G = cl(y - 0.394642f * u - 0.580622f * v);
    const std::uint32_t B = cl(y + 2.032062f * u);
    return (px & 0xFF000000u) | (B << 16) | (G << 8) | R;
}

} // namespace

void Apple2Display::computeBurstResponse(Memory& mem,
                                         const std::vector<Memory::VideoEvent>& events)
{
    burstAllNormal_    = true;
    burstDemodTouched_ = false;
    awDecoded_         = false;
    lineChroma_.fill(0);
    lineGfxCols_.fill(0);
    lineBandCols_.fill(0);
    lineColsValid_ = false;
    demodUGain_.fill(1.0f);
    demodVGain_.fill(1.0f);
    demodRel_.fill(1.0f);
    demodChromaCut_.fill(0);
    demodLumaWide_.fill(0);
    lineGain_.fill(1.0f);
    lineV_.fill(1.0f);
    const VideoStandard vstd = mem.videoStandard();
    // `pal` is the PAL //e's video circuit (Sather Fig. 8.6: the TCA650
    // encoder, the LS175 latch GR+2 clears, the gated trap, a PAL burst a PAL
    // decoder answers). A //c PAL or a ][ / ][+ on 50 Hz timing has the
    // timing but not that circuit (PalColourEncoder.h fittedTo, which grades
    // it: [A] a photo of a UK //c in colour on an AppleColor Composite
    // Monitor IIe A2M6021X (Asimov documentation/hardware/video); [B] //c
    // Technical Reference (© 1984, 1986; printing of March 1987) p. 257
    // (text layer), Second Edition (© 1989) p. 359 (page image): a European
    // //c needs "an external adapter" for PAL video; [B] AppleColor Composite Monitor Owner's Guide
    // 030-2053-C: it decodes "NTSC/50 Hz 3.562456 MHz"; [E] the owners'
    // monochrome on a PAL-only monitor; [B] Sather for the ][+). Its
    // own NTSC-style signal is decoded by the NTSC rules — the colours of a
    // monitor that decodes 3.56 MHz — with the PAL line count; a PAL-only
    // monitor's monochrome instead is an open owner question (DEV § PAL
    // colour encoder). The override (setPalEncoderOverride) applies here too.
    const bool pal = palEncoder_;
    const VideoStandard monitorStd = pal ? VideoStandard::PAL : VideoStandard::NTSC;
    // The RGB mode with no RGB card plugged paints composite colour exactly
    // as ColorNTSC does (Apple2Display.h chatMauveActive): the wire is the
    // composite one, and it has a burst (bug hunt 2026-12-05).
    const bool lut = hiResMode == HiResMode::ColorNTSC ||
                     hiResMode == HiResMode::ColorCompMedium ||
                     hiResMode == HiResMode::ColorComp4Bit ||
                     (hiResMode == HiResMode::ChatMauveRGB && !chatMauveActive());
    const bool signalPipe = hiResMode == HiResMode::ColorCompositeOE ||
                            hiResMode == HiResMode::ColorCompositeOECpu ||
                            hiResMode == HiResMode::ColorAppleWin;
    // ...unless a card colours the Apple's text (a VidHD's $C022: its own
    // digital picture, not a composite one): the band is then the crisp text
    // the tint is painted on (textTintPass), as it always was. [F] An
    // assumption, not a sourced fact: MixedTextChoice.h says what backs it.
    const bool tintedBand = frameHasCardTextTint(mem, kMixedTextFirstScanline);
    // The MIXED text choice decides the rest (MixedTextChoice.h): by default
    // the signal pipelines colour the band and the LUT ones do not; the user
    // may ask for either in every one ("Crisp": not the NTSC machine's
    // picture, a readability choice).
    mixedTextDots_ = !pal && (lut || signalPipe) &&
                     pom2::mixedTextColoured(oeDemod_.mixedText, signalPipe) &&
                     !cardCrispBand_ && !tintedBand;
    // AppleWin's decoder reads the band's dots coloured or not: where they
    // carry no colour it goes through the black-and-white table
    // (renderAppleWinFrame), as AppleWin's scanner does on a line with no
    // burst. Not under a card's text colours: that band is the painters'.
    awBandDots_ = hiResMode == HiResMode::ColorAppleWin &&
                  !cardCrispBand_ && !tintedBand;
    // The inspector's record of this frame (burstReport): what is decided
    // below, as it is decided — never a second computation.
    pom2::BurstReport& report = burstReport_;
    report.palCircuit = pal;
    report.palMonitor = static_cast<pom2::PalMonitor>(palMonitor_.load());
    report.rules      = rulesFor(burstBoard_.load());
    report.frameIndex = frameCounter;
    const auto reportUniform = [&](bool full) {
        report.kind = pom2::BurstReportKind::Computed;
        report.uniformFull = full;
        report.burst = pom2::ColourBurstFrame{};   // nothing left from an earlier frame (allNone)
        report.burst.lineCount = pom2VideoTiming(vstd).scanlinesPerFrame;
        report.burst.allFull = full;
        report.colour.fill(pom2::LineColour{});
        report.chroma.fill(pom2::LineChroma::Normal);
    };
    if (!lut && !signalPipe) {                       // mono, RGB: no burst wire
        report.kind = hiResMode == HiResMode::ChatMauveRGB ? pom2::BurstReportKind::RgbCard
                                                           : pom2::BurstReportKind::Monochrome;
        return;
    }

    // The TEXT and MIXED edges of the published frame (TEXT for the burst
    // gate, both for GR — the PAL trap and chroma cut).
    std::vector<pom2::TextEdge> edges;
    bool splitKinds = false;
    for (const auto& e : events) {
        if (e.kind == Memory::VideoEventKind::TextMode) {
            edges.push_back({e.emuCycle, e.value, false});
            splitKinds = true;
        } else if (e.kind == Memory::VideoEventKind::MixedMode) {
            edges.push_back({e.emuCycle, e.value, true});
            splitKinds = true;
        }
    }
    // Same frame-start rule as render() / fillCompositeSignal.
    Memory::DisplayState start = (!events.empty() || frameCounter > 0)
                                     ? mem.getDisplayStateAtFrameStart()
                                     : mem.getDisplayState();
    applyIdleSwitchOverride(start, mem);
    if (!splitKinds && !start.textMode) {            // the common frame: full burst, no cut
        reportUniform(true);
        return;
    }
    const auto rules = report.rules;
    const pom2::ColourBurstFrame burst = pom2::computeColourBurst(
        start.textMode, edges.data(), edges.size(),
        pom2VideoTiming(vstd).scanlinesPerFrame, rules, start.mixedMode);
    if (burst.allFull && !(pal && splitKinds)) {
        reportUniform(false);
        report.burst = burst;
        return;
    }

    std::array<pom2::LineChroma, kHeight> resp{};
    std::array<pom2::LineColour, kHeight> detail{};
    pom2::monitorLineChroma(burst, monitorStd, resp, &detail, report.palMonitor, frameCounter);
    report.kind = pom2::BurstReportKind::Computed;
    report.uniformFull = false;
    report.burst = burst;
    report.colour = detail;
    report.chroma = resp;

    lineColumns(start, events, vstd, lineGfxCols_, lineBandCols_);
    lineColsValid_ = true;

    for (int y = 0; y < kHeight; ++y) {
        const auto i = static_cast<std::size_t>(y);
        const std::uint64_t gfx = lineGfxCols_[i];
        pom2::LineChroma r = resp[i];
        lineChroma_[i] = static_cast<std::uint8_t>(r);
        // A Normal line can still carry a gain above 1 (the PAL A.C.C. after
        // weak bursts, BurstMonitor.h): the numbers decide, not the code.
        if (gfx != 0 && (r != pom2::LineChroma::Normal || detail[i].gain != 1.0f))
            burstAllNormal_ = false;
        // So does a coloured line whose trap is out: its luminance carries the
        // dot pattern (the stripes finishBurstFrame adds).
        if (gfx != 0 && pal && !burst.lines[i].trap) burstAllNormal_ = false;
        // A line with no graphics dot: on PAL the latch holds the colour word
        // cleared, whatever the burst — the Apple-side cut below
        // (demodChromaCut_), not a gain of the monitor's: the line keeps the
        // monitor's gain, as a line that is only PARTLY text always did. (A
        // zero gain was forced here until 2026-12-05; with the OE demod's
        // delay line on, a text line under coloured graphics then showed the
        // line above's half chroma in its text columns when TEXT came
        // mid-line and none when it came in horizontal blanking.)
        // [F] Which of the two a real monitor shows on that one line is not
        //     known. Settled by: a photograph of a whole text line directly
        //     under a coloured line on the JVC.
        // On NTSC the monitor decides.
        const pom2::LineColour c = detail[i];
        demodUGain_[i] = c.gain;
        demodVGain_[i] = c.gain * c.v;
        demodRel_[i]   = c.relative < 0 ? -1.0f : 1.0f;
        lineGain_[i] = c.gain;
        lineV_[i]    = c.v;
        // The latch clears the colour word wherever the picture is text: an
        // Apple-side cut, so it is taken out of the chroma the OE demod's
        // delay line averages — on a WHOLE text line too (it was a zero gain
        // only, and since the gains come after the average the text line's
        // dots leaked into the first graphics line under it: bug hunt
        // 2026-12-05).
        if (pal && gfx != kAllCols) demodChromaCut_[i] = ~gfx & kAllCols;
        // The Apple's 3.56 MHz luminance trap is out on a
        // PAL line whose sync saw text (ColourBurst.h trap, [B] Sather Fig.
        // 8.6): the dot pattern reaches the monitor in the luminance, in
        // colour or not. [A] Real PAL //e + JVC TM-1010PN, photographs of
        // 2026-11-28 and 2026-12-02 (BurstMonitor.h), agree: the dot texture shows on
        // the lines the TEXT period touched, killed or coloured, and a flat
        // grey band follows them where the killer still acts but the Apple's
        // trap is back.
        demodLumaWide_[i] = (pal && !burst.lines[i].trap) ? 1 : 0;
        if (demodUGain_[i] != 1.0f || demodVGain_[i] != 1.0f || demodChromaCut_[i] != 0 ||
            (demodLumaWide_[i] && gfx != 0))
            burstDemodTouched_ = true;
    }
}

void Apple2Display::lineColumns(const Memory::DisplayState& start,
                                const std::vector<Memory::VideoEvent>& events, VideoStandard vstd,
                                std::array<std::uint64_t, kHeight>& gfx,
                                std::array<std::uint64_t, kHeight>& band) const
{
    gfx.fill(0);
    band.fill(0);
    if (events.empty()) {
        for (int y = 0; y < kHeight; ++y) {
            gfx[static_cast<std::size_t>(y)] = graphicsAt(start, y) ? kAllCols : 0;
            band[static_cast<std::size_t>(y)] = bandTextAt(start, y) ? kAllCols : 0;
        }
        return;
    }
    forEachBeamSegment(start, events, vstd, 0b11,
        [&](const Memory::DisplayState& st, int y0, int y1, int c0, int c1, std::uint8_t) {
            if (c1 <= c0) return;
            const std::uint64_t bits =
                (((std::uint64_t{1} << (c1 - c0)) - 1u) << c0) & kAllCols;
            for (int y = y0; y < y1; ++y) {
                if (graphicsAt(st, y)) gfx[static_cast<std::size_t>(y)] |= bits;
                if (bandTextAt(st, y)) band[static_cast<std::size_t>(y)] |= bits;
            }
        });
}

// The AppleWin pipeline (AppleWinNtsc.h; DEV § AppleWin NTSC, its pin table).
// AppleWin's scanner reads its black-and-white table on a line with no burst
// ([D] NTSC.cpp:603-655 updatePixels, its no-burst branch :605-629,
// @ d3c98bae), the TV's line blend included; WHICH columns have no colour
// is POM2's burst model, not AppleWin's burst counter:
//   * a line the NTSC killer cut: every column (graphics and text);
//   * NTSC, a coloured line: the MIXED band's columns when its text is not
//     coloured (the "MIXED text" choice, mixedTextDots_);
//   * a PAL //e: every text column (its LS175 latch, file header), and the
//     graphics columns of a killed line whose dots reach the monitor (the
//     trap out). A killed line with the trap in keeps the decoded colour,
//     whose chroma paintPendingBurst then takes out (`scaled`), as the
//     reduced and inverted lines;
//   * `fullText` (TV, full-screen TEXT): every column.
// A card's text colours (a VidHD's $C022): the text columns read the raw dot,
// not blended, and are tinted after — tintText maps exact white and black.
// That band (awBandDots_ off) is left black and patched by the painters.
void Apple2Display::renderAppleWinFrame(Memory& mem, const std::vector<Memory::VideoEvent>& events,
                                        const Memory::DisplayState& state, bool fullText)
{
    using AW = pom2::AppleWinNtsc;
    const AW::SubMode sub = appleWinSubMode == AppleWinSubMode::Tv        ? AW::SubMode::Tv
                          : appleWinSubMode == AppleWinSubMode::Idealized ? AW::SubMode::Idealized
                                                                          : AW::SubMode::Monitor;
    std::array<std::uint64_t, kHeight> noColour{}, raw{};
    std::uint32_t fg = 0, bg = 0;
    const uint64_t at = cardFrameStart(mem);
    Memory::DisplayState start = (!events.empty() || frameCounter > 0)
                                     ? mem.getDisplayStateAtFrameStart() : mem.getDisplayState();
    applyIdleSwitchOverride(start, mem);
    if (fullText) {
        noColour.fill(kAllCols);
    } else {
        std::array<std::uint64_t, kHeight> gfx{}, band{};
        if (lineColsValid_) { gfx = lineGfxCols_; band = lineBandCols_; }
        else lineColumns(start, events, mem.videoStandard(), gfx, band);
        for (std::size_t i = 0; i < static_cast<std::size_t>(kHeight); ++i) {
            const std::uint64_t text = ~gfx[i] & kAllCols;
            const bool killed = lineColsValid_ &&
                static_cast<pom2::LineChroma>(lineChroma_[i]) == pom2::LineChroma::Killed;
            std::uint64_t m = 0;
            if (palEncoder_)  m = text | (killed && demodLumaWide_[i] ? gfx[i] : 0);
            else if (killed)  m = kAllCols;
            else if (!mixedTextDots_) m = band[i];
            if (cardTextColoursAt(at, static_cast<int>(i), fg, bg)) {
                m |= text;
                raw[i] = text & ~band[i];
            }
            noColour[i] = m;
        }
    }
    AW::renderFrame(signalBuf.data(), frame80.data(), kSignalWidth, kSignalHeight, sub,
                    signalPhaseOffset_, signalPhaseRow_.data(), noColour.data(), raw.data());
    // The output IS native 560-wide whatever the soft switches say.
    setUseFrame80(true);
    awDecoded_ = true;
    if (mixedBandLeftBlack_) patchMixedTextBand(mem, state, events);
    if (std::all_of(raw.begin(), raw.end(), [](std::uint64_t r) { return r == 0; })) return;
    if (events.empty()) {
        textTintPass(mem, start, 0, kHeight, 0, kWidth80);
        return;
    }
    forEachBeamSegment(start, events, mem.videoStandard(), 0b11,
        [&](const Memory::DisplayState& st, int y0, int y1, int c0, int c1, std::uint8_t) {
            textTintPass(mem, st, y0, y1, c0 * 14, c1 * 14);
        }, bandHook());
}

void Apple2Display::finishBurstFrame(Memory& mem,
                                     const std::vector<Memory::VideoEvent>& events,
                                     const Memory::DisplayState& state)
{
    const bool aw     = hiResMode == HiResMode::ColorAppleWin;
    const bool oeGpu  = hiResMode == HiResMode::ColorCompositeOE;
    const bool oeCpu  = hiResMode == HiResMode::ColorCompositeOECpu;
    const bool lut    = hiResMode == HiResMode::ColorNTSC ||
                        hiResMode == HiResMode::ColorCompMedium ||
                        hiResMode == HiResMode::ColorComp4Bit ||
                        (hiResMode == HiResMode::ChatMauveRGB && !chatMauveActive());
    // The band's coloured text, LUT pipelines: before anything below, which
    // may take the frame to the 560 domain and repaint its killed lines.
    if (lut && mixedTextDots_) colourMixedBandFromTable(mem, events);

    // The GPU shader has one set of uniforms for the frame: a frame whose
    // lines differ goes to its CPU twin, row by row — exactly the route a
    // frame with mixed subcarrier phases already takes, so the two stay
    // pixel-identical (oe_demod_gpu_cpu_parity) without a shader change.
    if (oeGpu && burstDemodTouched_ && signalProducedFlag && !mixedCompositeUsesFb_ &&
        !(state.textMode && oeDemod_.textSharp)) {
        scheduleCpuDemodInto80(kSignalHeight);
        mixedCompositeUsesFb_ = true;
    }

    // The painters' framebuffer is what is shown (no demod overwrites it).
    // The OE pipelines demodulate only the rows above a patched MIXED band:
    // the band's rows — graphics again where MIXED was cleared mid-frame —
    // are the painters' too, and get the same treatment from `firstRow` down
    // (they got none until 2026-12-05, bug hunt).
    const bool oe = oeGpu || oeCpu;
    const int firstRow = (oe && pendingCpuDemodRows_ > 0) ? pendingCpuDemodRows_ : 0;
    const bool painted = lut || aw || (oe && firstRow < kHeight);
    if (!painted) return;
    // AppleWin's decoder has already given every column with no colour its
    // black-and-white table (renderAppleWinFrame): nothing here repaints from
    // the dot stream under it — only the chroma scaling and the PAL stripes
    // and cross-colour, which are POM2's monitor, not AppleWin's. (Until
    // 2026-12-05 the killed lines and the PAL text were repainted here from
    // the raw stream, unblended: sharp in TV where AppleWin's are soft, and
    // the row under kept a quarter of the fringes repainted away.)
    if (burstAllNormal_ || useCardPicture_) return;

    // Which columns each line repaints: from the dot stream (a killed line
    // whose dot pattern reaches the monitor: always on NTSC, which has no
    // trap; on PAL where the Apple's trap is out, ColourBurst.h trap), or by
    // scaling its chroma (everything else that is not Normal).
    const bool palStd = palEncoder_;   // the PAL //e's circuit (computeBurstResponse)
    //
    // A PAL line that keeps its colour with the Apple's trap out also keeps
    // the dot pattern in its luminance ([B] Sather Fig. 8.6; [A] the
    // photographs: "the same hues, paler and striped"). Such columns get the
    // stripes added to the colour they were painted — the dot stream through
    // the monitor's luminance response (BurstMonitor.h
    // kTrapOutStripeContrast) minus the trapped luminance the colour already
    // has — which is what the OE demod's wide kernel draws. On a screen with
    // a gamma the stripes average brighter than the flat colour: that is the
    // "paler". Until 2026-12-04 these pipelines kept the flat colour there.
    std::array<std::uint64_t, kHeight> mono{}, scaled{};
    std::array<std::uint8_t, kHeight> stripes{};
    bool anyMono = false, anyScaled = false, anyStripes = false;
    for (int y = firstRow; y < kHeight; ++y) {
        const auto i = static_cast<std::size_t>(y);
        const auto r = static_cast<pom2::LineChroma>(lineChroma_[i]);
        const bool trapOut = palStd && demodLumaWide_[i];
        const bool touched = r != pom2::LineChroma::Normal || lineGain_[i] != 1.0f || trapOut;
        const std::uint64_t gfx = touched ? lineGfxCols_[i] : 0;
        const bool dots = !palStd || demodLumaWide_[i];
        mono[i]   = (r == pom2::LineChroma::Killed && dots && !aw) ? gfx : 0;
        scaled[i] = (r != pom2::LineChroma::Killed || !dots) ? gfx : 0;
        stripes[i] = (trapOut && r != pom2::LineChroma::Killed && scaled[i] != 0) ? 1 : 0;
        anyMono    = anyMono || mono[i] != 0;
        anyScaled  = anyScaled || scaled[i] != 0;
        anyStripes = anyStripes || stripes[i] != 0;
    }
    if (!anyMono && !anyScaled) return;
    if (anyMono || anyStripes) {
        // The dot stream: build it if this pipeline has none (the LUT/MAME
        // paths; rows it blanks — a mixed band — are text, never touched).
        // It is 560 samples a line and an HGR stripe is one sample wide where
        // the half-dot delay moved it: a 280-wide frame cannot hold it, so
        // the frame goes to the 560 domain first (each 280 pixel doubled).
        if (!signalProducedFlag) {
            const bool band = mixedBandLeftBlack_;
            (void)fillCompositeSignal(mem, events);
            mixedBandLeftBlack_ = band;
        }
        if (!useFrame80_) {
            upscaleFrameToFrame80(0, kHeight);
            setUseFrame80(true);
        }
    }
    // The painting itself — per pixel, with the cross-colour's demodulation —
    // is DEFERRED to paintPendingBurst(), run by finishPendingCpuDemod() once
    // the caller has dropped its lock, like the OE-CPU demod and for its
    // reason: it reads only display-owned buffers (the dot stream, the
    // framebuffer, the per-line arrays), and under the lock it stalled the
    // CPU worker for about 2 ms a UI frame on a picture whose every line has
    // its trap out (measured, bug hunt 2026-12-05). What needed the machine
    // (the dot stream, the 560 domain) is done above.
    // The stripes: the dot stream through {k, 1-2k, k} (what the monitor's
    // luminance keeps with the trap out) minus the same stream through
    // {1,2,2,2,1}/8, which is null at fs/4 — the trapped luminance, the one
    // the painted colour carries. Zero on a flat area, +-0.3 on a 2-in-4
    // pattern at the contrast of 0.6.
    // AppleWin's Monitor and Idealized sub-modes are the exception: their own
    // luminance filter already keeps part of fs/4 on EVERY line. [D] AppleWin
    // @ d3c98bae (NTSC.cpp), run through POM2's port (AppleWinNtsc.cpp): the
    // fs/4 swing of an untouched line's luminance is 0.261 in Monitor and
    // 0.179 in Idealized (whose chroma boost and RGB clamp eat some of it)
    // where the stripes at full contrast would swing 0.65 — a keep of 0.40
    // and 0.275. Printed by colour_burst_pipelines, not asserted; a figure of
    // this port, not of a monitor. Its default, Tv, keeps 0.02 and is left
    // alone. So there the stripes are only what is missing to reach the one
    // contrast. They are drawn where the dot stream is: the decoded picture
    // is placed as AppleWin places it (AppleWinNtsc::kLead, since
    // 2026-12-05), which brings that picture's own pattern from about 155
    // degrees behind the dot stream (it was then drawn two dots late, the
    // nearest whole dot) to about 25 degrees ahead of it.
    // [F] The 25 degrees (a third of a dot) are left. Settled by: a
    //     fractional-dot placement of the stripes, if a picture shows it.
    // Until 2026-12-05 the stripes were first added whole and in the dot
    // stream's place while the picture lay two dots late: the two patterns,
    // half a cycle apart, mostly cancelled (a swing of 0.13 for 0.39 in the
    // other pipelines).
    const float kc = pom2::kTrapOutStripeContrast;
    constexpr float kAwMonitorKeep = 0.40f, kAwIdealizedKeep = 0.275f;
    const bool awOwnStripes = hiResMode == HiResMode::ColorAppleWin &&
                              appleWinSubMode != AppleWinSubMode::Tv;
    const float awKeep = appleWinSubMode == AppleWinSubMode::Idealized ? kAwIdealizedKeep : kAwMonitorKeep;
    const float stripeScale = awOwnStripes ? std::max(0.0f, (kc - awKeep) / kc) : 1.0f;
    // Only on the rows AppleWin's filter painted (awDecoded_: a frame of
    // full-screen TEXT in Monitor is the painters'), and not on the rows of a
    // patched MIXED band (a card's text colours), which are the LUT
    // painter's, graphics included: there the stripes are whole, as in the
    // LUT pipelines (they came out at a third of the contrast: bug hunt
    // 2026-12-05).
    const bool awPainted = awOwnStripes && awDecoded_;
    burstJob_.awRows = !awPainted ? 0 : mixedBandLeftBlack_ ? kMixedTextFirstScanline : kHeight;
    burstJob_.mono    = mono;
    burstJob_.scaled  = scaled;
    burstJob_.stripes = stripes;
    burstJob_.palStd      = palStd;
    // Once: one value for the frame. Times the monitor's colour control: the
    // cross-colour goes through the same chroma channel as the picture's
    // colour, which the palette already carries (PalColourEncoder.cpp);
    // without it the texture stood 1/0.75 too strong against the colours.
    // [B] Panasonic "ICs for TV", AN5625N p. 292 (page image): pin 7 ->
    //     band-pass amp -> colour control -> pin 5 -> delay line -> matrix ->
    //     demodulators — one path for everything in the chroma band.
    // [F] kMonitorSaturation itself is an estimate (PalColourEncoder.h), and
    //     so is the amount it multiplies (BurstMonitor.h kCrossColourGain).
    burstJob_.xcAmount    = crossColour_.load() * pom2::palenc::kMonitorSaturation;
    burstJob_.stripeScale = stripeScale;
    pendingBurstPaint_ = true;
    framebufferMutated();
}

// The MIXED band's text in colour, LUT pipelines (ColorNTSC, ColorCompMedium,
// ColorComp4Bit, and ChatMauveRGB with no card): run only when the MIXED text
// choice is "Coloured" under the NTSC rules (mixedTextDots_). The painters
// have drawn the band crisp; its columns are repainted here from the frame's
// dot stream, decoded exactly as the same pipeline decodes graphics.
//   * The stream is fillCompositeSignal's — the one the signal pipelines
//     demodulate: the same glyphs (inverse, FLASH phase, ALTCHARSET /
//     MouseText, lower case), 40-column dots doubled, 80-column aux then
//     main, every switch and page split replayed per segment, beam-time RAM.
//   * Each dot goes through the 7-dot window into the artifact table (row 0
//     NTSC, row 1 Medium) or the 4-dot square filter (4Bit), phase-rotated
//     by its position plus one in 80 columns — renderHiRes / renderDhgr's
//     decode. [D] MAME apple2video.cpp @ caca3844d9a9 :767-799 (text_update:
//     40-column words `double_7_bits`, 80-column aux | main << 7, through
//     render_line with `is_80_column`) and :513-521, :557-564
//     (render_line_artifact_color `rotl4b(lut[w & 0x7f], x + is_80_column)`,
//     the square filter `rotl4(w & 0x0f, x + is_80_column - 1)`) — MAME's
//     own text colouring, its "Text color" setting On; followed here.
//   * 40-column text is pair-averaged to 280 like the HGR above it, 80-column
//     text stays at 560 like DHGR. [F] A POM2 choice (MAME has no 280 frame):
//     each text cell then gets what the graphics of its width get.
//   * A line the NTSC colour killer cut (LineChroma::Killed) keeps the crisp
//     white text the painters drew: its dot stream, as the graphics there.
// [D] MAME's comment on its table (apple2video.cpp :465-466 @ caca3844d9a9):
//     "The 0010000 rule causes problems for 80-column text, but that's a lost
//     cause anyway." — the table's colours, not the machine's; the signal
//     pipelines demodulate the same dots instead.
void Apple2Display::colourMixedBandFromTable(Memory& mem,
                                             const std::vector<Memory::VideoEvent>& events)
{
    // Which byte columns of each band line are MIXED text, and which of
    // those are 80-column (the decode's phase and width): the picture's own
    // column rule, as computeBurstResponse.
    std::array<std::uint64_t, kHeight> band{}, cols80{};
    Memory::DisplayState start = (!events.empty() || frameCounter > 0)
                                     ? mem.getDisplayStateAtFrameStart()
                                     : mem.getDisplayState();
    applyIdleSwitchOverride(start, mem);
    const bool iie = mem.isIIE();
    if (events.empty()) {
        for (int y = kMixedTextFirstScanline; y < kHeight; ++y)
            if (bandTextAt(start, y)) {
                band[static_cast<std::size_t>(y)] = kAllCols;
                if (iie && start.eightyCol) cols80[static_cast<std::size_t>(y)] = kAllCols;
            }
    } else {
        forEachBeamSegment(start, events, mem.videoStandard(), 0b11,
            [&](const Memory::DisplayState& st, int y0, int y1, int c0, int c1, std::uint8_t) {
                if (c1 <= c0) return;
                const std::uint64_t bits =
                    (((std::uint64_t{1} << (c1 - c0)) - 1u) << c0) & kAllCols;
                for (int y = std::max(y0, kMixedTextFirstScanline); y < y1; ++y) {
                    if (!bandTextAt(st, y)) continue;
                    band[static_cast<std::size_t>(y)] |= bits;
                    if (iie && st.eightyCol) cols80[static_cast<std::size_t>(y)] |= bits;
                }
            });
    }
    bool any = false, any80 = false;
    for (int y = kMixedTextFirstScanline; y < kHeight; ++y) {
        const auto i = static_cast<std::size_t>(y);
        if (static_cast<pom2::LineChroma>(lineChroma_[i]) == pom2::LineChroma::Killed) band[i] = 0;
        any = any || band[i] != 0;
        any80 = any80 || (band[i] & cols80[i]) != 0;
    }
    if (!any) return;

    // The dot stream (this pipeline produces none of its own). The band's
    // text is in it: mixedTextDots_ is what brought us here.
    {
        const bool blank = mixedBandLeftBlack_;
        (void)fillCompositeSignal(mem, events);
        mixedBandLeftBlack_ = blank;
    }
    // 80-column text is 560 dots wide: the frame goes to that domain first.
    if (any80 && !useFrame80_) {
        upscaleFrameToFrame80(0, kHeight);
        setUseFrame80(true);
    }

    const int  lutRow = hiResMode == HiResMode::ColorCompMedium ? 1 : 0;
    const bool square = hiResMode == HiResMode::ColorComp4Bit;
    const std::uint32_t* palette = compositePalette();
    const bool w560 = useFrame80_;
    std::uint32_t* fb = w560 ? frame80.data() : frame.data();
    const int width = w560 ? kWidth80 : kWidth;
    for (int y = kMixedTextFirstScanline; y < kHeight; ++y) {
        const auto i = static_cast<std::size_t>(y);
        if (!band[i]) continue;
        const std::uint8_t* sig = signalBuf.data() + i * kSignalWidth;
        auto dot = [&](int x) -> unsigned {
            return (x >= 0 && x < kSignalWidth && sig[x]) ? 1u : 0u;
        };
        // The palette index of each of the line's 560 dots.
        std::array<std::uint8_t, kSignalWidth> idx{};
        for (int x = 0; x < kSignalWidth; ++x) {
            const unsigned ph = static_cast<unsigned>((cols80[i] >> (x / 14)) & 1u);
            unsigned v;
            if (square) {
                const unsigned nib = dot(x - 1) | (dot(x) << 1) | (dot(x + 1) << 2) | (dot(x + 2) << 3);
                v = pom2::a2v::rotl4b(nib | (nib << 4), static_cast<unsigned>(x) + ph - 1u);
            } else {
                unsigned w = 0;
                for (int k = 0; k < 7; ++k) w |= dot(x - 3 + k) << k;
                v = pom2::a2v::rotl4b(pom2::a2v::kArtifactColorLut[lutRow][w],
                                      static_cast<unsigned>(x) + ph);
            }
            idx[static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(v);
        }
        std::uint32_t* row = fb + i * static_cast<std::size_t>(width);
        for (int c = 0; c < 40; ++c) {
            if (!((band[i] >> c) & 1u)) continue;
            const bool t80 = (cols80[i] >> c) & 1u;
            for (int x = c * 14; x < (c + 1) * 14; x += 2) {
                const auto a = static_cast<std::size_t>(x);
                if (t80) {                       // 560 dots, as DHGR
                    row[x] = palette[idx[a]];
                    row[x + 1] = palette[idx[a + 1]];
                    continue;
                }
                const std::uint32_t px = pom2::a2v::avgRgb(palette[idx[a]], palette[idx[a + 1]]);
                if (w560) row[x] = row[x + 1] = px;   // 280 doubled, as HGR upscaled
                else      row[x / 2] = px;
            }
        }
    }
    framebufferMutated();
}

void Apple2Display::paintPendingBurst()
{
    if (!pendingBurstPaint_) return;
    pendingBurstPaint_ = false;
    const auto& mono = burstJob_.mono;
    const auto& scaled = burstJob_.scaled;
    const auto& stripes = burstJob_.stripes;
    const bool  palStd = burstJob_.palStd;
    const float xcAmount = burstJob_.xcAmount;
    const int   awRows = burstJob_.awRows;
    const float kc = pom2::kTrapOutStripeContrast, ks = 0.5f * (1.0f - kc);
    const bool w560 = useFrame80_;
    uint32_t* fb = w560 ? frame80.data() : frame.data();
    const int width = w560 ? kWidth80 : kWidth, perCol = w560 ? 14 : 7;
    constexpr std::uint32_t kLit = 0xFFFFFFFFu, kDark = 0xFF000000u;
    pom2::PalCrossColourCache xcCache;            // each line's demodulation serves the next
    for (int y = 0; y < kHeight; ++y) {
        const auto i = static_cast<std::size_t>(y);
        if (!mono[i] && !scaled[i]) continue;
        const float ku = lineGain_[i], kv = lineGain_[i] * lineV_[i];
        const bool uv = ku != 1.0f || kv != 1.0f;
        const float stripeScale = y < awRows ? burstJob_.stripeScale : 1.0f;
        const uint8_t* sig = signalBuf.data() + i * kSignalWidth;
        uint32_t* row = fb + i * static_cast<std::size_t>(width);
        auto dot = [&](int x) {
            return (x >= 0 && x < kSignalWidth && sig[x]) ? 1.0f : 0.0f;
        };
        // Cross-colour: the same untrapped pattern through the monitor's
        // chroma demodulator (BurstMonitor.h palCrossColour), scaled by the
        // line's chroma gain.
        std::array<float, kSignalWidth> xcU{}, xcV{};   // read only where filled; {} for GCC
        if (stripes[i])
            pom2::palCrossColour(sig, (i > 0 && demodLumaWide_[i - 1]) ? sig - kSignalWidth : nullptr,
                                 kSignalWidth, y, xcU.data(), xcV.data(), xcAmount, &xcCache);
        for (int c = 0; c < 40; ++c) {
            const bool m = (mono[i] >> c) & 1u, v = (scaled[i] >> c) & 1u;
            if (!m && !v) continue;
            for (int x = c * perCol; x < (c + 1) * perCol; ++x) {
                if (m) {
                    // A killed line shows its dot stream. On a PAL //e line
                    // whose trap is out that is the stream through the
                    // monitor's luminance response (kTrapOutStripeContrast,
                    // the OE demod's wide kernel) — one figure for every
                    // pipeline; it was the raw 1-bit stream here until
                    // 2026-12-04. NTSC has no trap: the stream as it is.
                    if (palStd && demodLumaWide_[i]) {
                        const float g = (ks * (dot(x - 1) + dot(x + 1)) + kc * dot(x)) * 255.0f;
                        const std::uint32_t v8 =
                            static_cast<std::uint32_t>(std::clamp(g, 0.0f, 255.0f) + 0.5f);
                        row[x] = 0xFF000000u | (v8 << 16) | (v8 << 8) | v8;
                    } else {
                        row[x] = sig[x] ? kLit : kDark;
                    }
                    continue;
                }
                std::uint32_t px = uv ? scaleUV(row[x], ku, kv) : row[x];
                if (stripes[i]) {
                    const float a = dot(x - 1), b = dot(x), d = dot(x + 1);
                    const float wide = ks * (a + d) + kc * b;
                    const float trapped = (dot(x - 2) + 2.0f * (a + b + d) + dot(x + 2)) * 0.125f;
                    const float add = (wide - trapped) * 255.0f * stripeScale;
                    const float du = xcU[static_cast<std::size_t>(x)] * ku * 255.0f;
                    const float dv = xcV[static_cast<std::size_t>(x)] * ku * 255.0f;
                    auto ch = [](float v8) {
                        return static_cast<std::uint32_t>(std::clamp(v8, 0.0f, 255.0f) + 0.5f);
                    };
                    const float r0 = static_cast<float>(px & 0xFFu);
                    const float g0 = static_cast<float>((px >> 8) & 0xFFu);
                    const float b0 = static_cast<float>((px >> 16) & 0xFFu);
                    px = (px & 0xFF000000u) |
                         (ch(b0 + add + 2.032062f * du) << 16) |
                         (ch(g0 + add - 0.394642f * du - 0.580622f * dv) << 8) |
                         ch(r0 + add + 1.139883f * dv);
                }
                row[x] = px;
            }
        }
    }
    framebufferMutated();
}

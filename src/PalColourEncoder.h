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

// The PAL //e's colour encoder — the circuit Apple added to the NTSC
// motherboard to make the PAL one, from the dot stream to the chroma a PAL
// monitor decodes. One concern: which colour (Y, U, V) each 4-dot pattern
// leaves the Apple as. What the monitor then does with the line's burst
// (killer, switch, delay line) is BurstMonitor.h; the burst's timing is
// ColourBurst.h.
//
// [B] Sather, Understanding the Apple IIe (1985), Fig. 8.6 p. 8-18 ("PAL
//     Motherboard Video Circuits", an Apple drawing) and pp. 8-17..8-19: an
//     LS164 shifts the dots at 14 MHz; each COLOR REFERENCE rise latches a
//     4-dot word in an LS175; summing resistors turn it into the reference
//     levels of a TCA650 used backwards, as a modulator, balanced for no
//     chroma on word 1111. LUMINANCE is the delayed dot pattern, inverted,
//     through "a gated trap which removes 3.56 MHz variations ... during
//     GRAPHICS time". (Latch outputs Q1' and Q3 are unused.)
// [B] Second source: Apple schematic 050-0054-A (A2E EURO, June 1982,
//     engineering release), sheet 4 (page image); it prints the clear net
//     "GR" where the figure has GR+2. Third: Biwave "PAL Encoder Card",
//     traced by P. Schaefer, 2000 (applefritter node 32771, page image).
// TRAP: the net Apple calls "B-Y" (TCA650 pin 7) is V, the "R-Y" net (pin 6)
//     is U. [B] Philips, Integrated Circuits Part 2, Bipolar ICs for video
//     equipment (1980), TCA650: pin 13, the PAL-switched output, feeds pin 9,
//     whose reference is pin 7. Sather's text has pin 15 alternating instead;
//     Apple's "V BAL" / "U BAL" pots, the 135-degree burst and the
//     photographs below side with the data sheet.
// Wiring, resistor table and the whole argument:
// docs/dev/display-pal-encoder.md § PAL //e colour encoder.
//
// Consequence, and the reason PAL colours are not NTSC's: with a = d0 - d2
// and b = d1 - d3 (d = the lit dots on D0..D3),
//     U = -cU * a,     V = -cV * (b - a * R49/R48)
// — a skewed, unequal pair of axes, not four hues 90 degrees apart. HGR's
// green and violet (a = b) land on the short combination, orange and blue
// (a = -b) on the long one.
//
// [A] real PAL //e + JVC TM-1010PN, photographs of 2026-12-02 (five-bar
//     test picture, private): hue within 10 degrees of the model on all
//     four HGR colours, green/violet 0.51 of orange/blue's chroma (model
//     0.58), the half-dot-less path giving green for orange and violet for
//     blue. docs/dev/display-pal-encoder.md § PAL //e colour encoder has the table.

#ifndef POM2_PAL_COLOUR_ENCODER_H
#define POM2_PAL_COLOUR_ENCODER_H

#include <array>
#include <cstdint>

namespace pom2::palenc {

/// A colour as the PAL monitor decodes it, its switch in step: luminance
/// (black 0, white 1) and the chroma's U, V in the same units.
struct Yuv {
    float y = 0.0f;
    float u = 0.0f;
    float v = 0.0f;
};

/// The 4-dot window the LS175 latches, as POM2 numbers it everywhere: bit i
/// is a lit dot at colour-reference phase i — the lo-res palette index
/// (Apple2Display::kLoResPalette) and the OpenEmulator demod's phase k.
/// [B] The order of the four latch bits and their alignment against the dot
/// stream (D0..D3 = phases 3..0): Fig. 8.6's wiring; Sather p. 8-32 and
/// Fig. 8.13 (violet lit one 14M before and one after the CLRREF rise);
/// 050-0054-A sheet 3 (S109, 74166 and LS164 all on the 14M edge). The LS175
/// takes the LS164 as it stood before that edge's shift. [A] The photographs
/// admit this one of the four alignments only. DEV § PAL colour encoder.
Yuv encodeNibble(unsigned nibble);

/// The same colour as POM2's framebuffer pixel (ABGR, R the lowest byte,
/// like kLoResPalette), through the YUV->RGB matrix the OE demod uses,
/// clamped to 0..255.
std::uint32_t rgbOf(const Yuv& c);

/// The 16 lo-res / double-hi-res colours (and HGR's through them).
const std::array<std::uint32_t, 16>& palette();

/// The encoder as a map on the chroma a 4-phase demodulator recovers from
/// the dot stream: with Un = (p1 - p3) / 2 and Vn = (p0 - p2) / 2 (what the
/// OE demod's FIR gives for a steady pattern), the PAL colour is
///     U = uu * Un + uv * Vn,    V = vu * Un + vv * Vn.
/// Exact while the circuit is linear in the latched bits (kVOverU's note).
/// [B] The LS175 holds a word for a whole CLRREF cycle, and the luminance
/// tap (LS164 Q7) shows the word's own four dots meanwhile: phases 1, 2, 3,
/// 0 in time. [F] A sliding FIR stands for that sample-and-hold; it differs
/// only on the 4 dots around a colour edge, where the monitor's chroma
/// bandwidth blurs both.
struct ChromaMatrix {
    float uu = 1.0f, uv = 0.0f;
    float vu = 0.0f, vv = 1.0f;
};
const ChromaMatrix& chromaMatrix();

/// Which machines have this encoder: the PAL //e motherboard only.
/// [B] Sather, Understanding the Apple IIe, p. 8-17: "an American
///     motherboard with a 14.25 MHz oscillator, ... and a built-in
///     Eurocolor card".
/// [E] A collector's table of the 50 Hz //e's (Asimov, "Platinum Apple IIe -
///     USA & international versions compared", rev. 2022-12-27): from late
///     1986 the platinum board sold in PAL countries is "International
///     NTSC", without this encoder. POM2's PAL //e is the 1983-86 board.
/// [B] Sather, Understanding the Apple II (1983), p. 1-5 and p. 8-14: the
///     ][ / ][+ "Eurapple" jumpers give 50 Hz scanning "but not color signal
///     compatibility"; "a 'Eurocolor' card in slot seven is necessary for
///     European color compatibility". POM2 has no Eurocolor card, so a
///     ][ / ][+ on PAL timing sends its own NTSC-style signal.
/// The //c PAL: no PAL encoder on the board, an NTSC-style colour signal.
/// [A] Photograph, a UK //c (A2S4000B) showing two games in COLOUR on an
///     AppleColor Composite Monitor IIe A2M6021X (Asimov documentation/
///     hardware/video, "PAL Apple IIc outputs colour directly to 240V
///     AppleColor Composite Monitor IIe A2M6021X.jpg").
/// [B] Apple IIc Technical Reference (© 1984, 1986; printing of March 1987)
///     p. 257 (text layer) = Second Edition (© 1989) p. 359 (page image): IIcs
///     "used in European countries require an external adapter to provide
///     video that is compatible with the standard used there, which is
///     called PAL ... This manual describes only the NTSC version".
/// [B] AppleColor Composite Monitor Owner's Guide 030-2053-C (1986), App.
///     p. 11 (page image): colour reference "NTSC/60 Hz 3.579545 MHz, NTSC/50 Hz
///     3.562456 MHz, PAL/50 Hz 4.433618 MHz" — the monitor in the photo
///     decodes a 50 Hz NTSC-style signal.
/// [E] Owners' reports (lukazi, "IIc PAL colour", 2015; hackaday.io project
///     183445; applefritter node 33920; the photo's caption): monochrome on
///     a PAL-only monitor, a 3.56 MHz burst, PAL colour from Apple's A2M4023
///     adapter — no document or measurement for those three.
/// [A] Photographs of an A2M4023 (label readable) on a //c and of a colour
///     game picture (nightfallcrew.com, 2010-04-02): the adapter gives colour.
/// Those machines keep the NTSC colour rules with PAL line timing
/// (Apple2Display_Burst.cpp): the colours of a monitor that decodes that
/// 3.56 MHz signal. Whether POM2's composite modes should show a PAL-only
/// monitor's monochrome for them instead is an open owner question (DEV §
/// PAL colour encoder). Settled by: the European //c's and the A2M4023's
/// schematics.
/// `iieMotherboard`: the machine is a //e (Memory::isIIE() and not a //c).
inline bool fittedTo(bool palStandard, bool iieMotherboard)
{
    return palStandard && iieMotherboard;
}

/// The model's constants, each graded in PalColourEncoder.cpp.
/// [B] TCA650 typical demodulator outputs: (B-Y) 1.47 V p-p from 0.22 V
///     p-p at pin 9, (R-Y) 1.1 V p-p from 0.28 V at pin 11 — conversion
///     gains 6.68 and 3.93. Here the (B-Y) half carries V: V/U = 1.70.
/// [F] for this board: those gains are into two separate loads, and it ties
///     pins 10 and 12; the unknown ratio of the two (2.4-4.2 kOhm each, [B])
///     allows 1.0 to 3.0. The carriers, pin 13 over pin 15, are 2.8 / 3.1 at
///     mid-range ([B]; Sather: "equal amplitude"); the 90-degree network
///     gives 0.73 into 1 kOhm, 1.07 into 1.5 (computed; pin 9 is "> 1 kOhm").
///     Not fitted, but the photographs' hue residuals are smallest near it
///     (rms 9 degrees at 1.70; 9.6 at 1.5, 9.4 at 1.9). Do not retry 2.0: it
///     is best over all twelve bars only through the inverted violets, the
///     weakest, and worse on normal pictures (rms 8.4 against 7.0 at 1.70;
///     the AN3 blue bar 16 degrees off, 11 at 1.70).
/// [F] The linear modulator itself: by the [B] data sheet it should limit,
///     by the photographs' chroma ratio it does not.
/// Numbers for both: docs/dev/display-pal-encoder.md § PAL //e colour encoder.
inline constexpr float kVOverU = 1.70f;
/// Swing of an LS175 output into these loads. Scales saturation only.
/// [B] TI SN54LS174/175, SN74LS174/175 data sheet SDLS068A (rev. Oct 2001)
///     p. 5 (page image, as read by the 2026-12-10 research pass): VOH min
///     2.7 V, typ 3.5 V at IOH = -0.4 mA; VOL typ 0.25 V (max 0.4) at 4 mA —
///     a typical light-load swing of ~3.25 V.
/// [F] VOH at the 1-2 mA these loads draw, beyond the rated -0.4 mA where
///     the sheet gives no curve: 3.0 V sits inside the band. Settled by a
///     scope on the latch outputs of a PAL //e.
inline constexpr float kTtlSwingVolts = 3.0f;
/// The monitor's colour control at its centre detent, as a factor on the
/// saturation a standard decoder gives a standard signal (a burst of 0.15 V
/// against 0.7 V of white gives the burst's amplitude; 1.0 = that).
/// [A, by eye, reported 2026-12-04] POM2's window on a laptop beside the
///     JVC TM-1010PN showing the same five bars: the tube looked brighter
///     and less saturated than POM2, with its colour control at maximum as
///     well, and a brighter laptop widened the gap.
/// [A, weak] The same monitor, photograph of 2026-12-04: the bars' unclipped
///     reflection in the bezel, fitted with this encoder's colours, has its
///     least error at 0.72-0.80 (gamma 2.2-2.5); factors within 1.5 times
///     that error run from 0.4 to 1.1, so it does not exclude 1.0 on its own
///     (method: docs/dev/display-pal-encoder.md § PAL //e colour encoder).
/// [F] 0.75 is a PICK inside that band, chosen with the eye's report, not
///     itself measured. The 0.4-1.1 is that wide because of a camera's tone
///     curve, a reflection, an old tube. The CRT panel's Saturation slider is
///     the monitor's knob and multiplies this.
///     Settled by: one photograph of both screens with neither clipped
///     (exposure locked on the tube's white), or a vectorscope reading of
///     the //e's output against a PAL colour-bar generator on that monitor.
inline constexpr float kMonitorSaturation = 0.75f;

} // namespace pom2::palenc

#endif // POM2_PAL_COLOUR_ENCODER_H

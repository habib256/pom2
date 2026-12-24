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

// PalColourEncoder.cpp — the arithmetic of Fig. 8.6 (sources and grades in
// PalColourEncoder.h). Everything below is computed from the component
// values once, at first use; nothing is tuned to a picture.

#include "PalColourEncoder.h"

#include <algorithm>
#include <cmath>

namespace pom2::palenc {
namespace {

// ── Component values, kΩ and volts. [B] Sather Fig. 8.6 ────────────────────
// Net "R-Y" -> TCA650 pin 6 (carries U, see the header).
constexpr double kR47 = 2.2;   // from LS175 Q0
constexpr double kR51 = 2.2;   // from LS175 Q2'
constexpr double kR54 = 10.0;  // summing point -> pin 6
// Net "B-Y" -> TCA650 pin 7 (carries V).
constexpr double kR48 = 2.2;   // from Q0'
constexpr double kR49 = 1.0;   // from Q1
constexpr double kR50 = 2.2;   // from Q2
constexpr double kR52 = 1.0;   // from Q3'
constexpr double kR53 = 10.0;  // summing point -> pin 7
// Burst level shifts: Q9 (2N3906), emitter on R56 1k from +10 V, collector
// on R61 1.5k to ground, switched off while CLRGATE' is low (Q8, R58 47k).
// Saturated between bursts: the 10 V less V_CE(sat) across R56 + R61.
// [B] STMicroelectronics 2N3906 data sheet, electrical characteristics:
// V_CE(sat) at most 0.25 V at IC = 10 mA, IB = 1 mA (0.4 V at 50 mA). Q9
// carries ~4 mA (9.9 V / 2.5 kOhm, computed), so 0.1 V is in the typical
// range and the bound moves the level by at most 1.5 % ((10 - 0.25) /
// (10 - 0.1), computed).
// [F] The exact V_CE(sat) of this part, and an ideal cut-off (the base
// current through R58 is a few % of R56's). Settled by a scope on Q9.
constexpr double kR56 = 1.0, kR61 = 1.5, kR57 = 56.0, kR60 = 56.0;
constexpr double kSupply = 10.0, kVceSat = 0.1;
// [B] ITU-R BT.470-6 Table 2 item 2.15 (p. 13, page image): the PAL burst is
// 3/7 of blanking-to-white peak to peak, +/-10 %: 0.3 V on 0.7 V, so 0.15 V
// of amplitude.
constexpr double kBurstAmplitude = 0.15 / 0.7;

struct Model {
    double uPerA = 0.0;     // decoded U per unit of a = d0 - d2
    double vPerB = 0.0;     // decoded V per unit of b = d1 - d3
    double skew  = 0.0;     // V = vPerB * (b - skew * a)
};

// Thevenin voltage of a summing point (open circuit) for given output levels.
double summing(const double* levels, const double* ohms, int n)
{
    double g = 0.0, i = 0.0;
    for (int k = 0; k < n; ++k) {
        g += 1.0 / ohms[k];
        i += levels[k] / ohms[k];
    }
    return i / g;
}
double thevenin(const double* ohms, int n)
{
    double g = 0.0;
    for (int k = 0; k < n; ++k) g += 1.0 / ohms[k];
    return 1.0 / g;
}

// Each pin node is a Millman sum of: the summing point through R53/R54, the
// balance pot through R68/R69 1.5k, Q9 through 56k, the TCA650's own input
// (0.75-1.25 kΩ). On ONE pin the colour word and the burst divide by the
// same node conductance, so a scale common to both pins cancels after the
// monitor's A.C.C. and the two branch currents below suffice. A DIFFERENCE
// between the two nodes does not cancel: it scales V against U exactly as
// kVOverU does. R53's and R54's sources differ by 0.4 %; the two pin inputs
// (each anywhere in 0.75-1.25 kΩ) and the pots' wipers are not known apart
// — up to about ±30 % on V/U at the extremes, part of kVOverU's [F].
Model build()
{
    const double ohmsU[2] = {kR47, kR51};
    const double ohmsV[4] = {kR48, kR49, kR50, kR52};
    const double rsU = thevenin(ohmsU, 2);
    const double rsV = thevenin(ohmsV, 4);

    // Branch current (mA) of a colour word = (V_thevenin(word) - V_thevenin
    // (1111)) / (R_thevenin + R53|R54): the balance pots zero word 1111.
    // Q are the flip-flop outputs: a LIT dot is a 0 (PICTURE' is active low;
    // the luminance is the inverted stream, [B] p. 8-19).
    auto branchU = [&](const int q[4]) {
        const double lv[2] = {q[0] * kTtlSwingVolts, (1 - q[2]) * kTtlSwingVolts};
        return summing(lv, ohmsU, 2);
    };
    auto branchV = [&](const int q[4]) {
        const double lv[4] = {(1 - q[0]) * kTtlSwingVolts, q[1] * kTtlSwingVolts,
                              q[2] * kTtlSwingVolts, (1 - q[3]) * kTtlSwingVolts};
        return summing(lv, ohmsV, 4);
    };
    const int dark[4] = {1, 1, 1, 1};
    const int d0[4]   = {0, 1, 1, 1};   // a = +1, b = 0
    const int d1[4]   = {1, 0, 1, 1};   // a = 0, b = +1
    const double baseU = branchU(dark), baseV = branchV(dark);
    const double uA = (branchU(d0) - baseU) / (rsU + kR54);   // U branch, a = 1
    const double vA = (branchV(d0) - baseV) / (rsV + kR53);   // V branch, a = 1
    const double vB = (branchV(d1) - baseV) / (rsV + kR53);   // V branch, b = 1

    // The burst through the same nodes: pin 7 (V) up by Q9's emitter, pin 6
    // (U) down by its collector. The decoder references U to the burst's
    // mean phase (-U) and sets its switch so the burst's V is positive:
    // these signs ARE the decoded signs.
    const double iSat = (kSupply - kVceSat) / (kR56 + kR61);
    const double burstU = -(iSat * kR61) / kR60;            // collector 5.94 V -> 0
    const double burstV = (iSat * kR56) / kR57;             // emitter 6.04 V -> +10
    // sqrt, not hypot: IEEE-exact everywhere, so the palette is the same
    // bytes on every host (golden hashes, netplay).
    const double burstVk = kVOverU * burstV;
    const double burst = std::sqrt(burstU * burstU + burstVk * burstVk);
    const double scale = kBurstAmplitude * kMonitorSaturation / burst;

    Model m;
    m.uPerA = uA * scale;
    m.vPerB = kVOverU * vB * scale;
    m.skew  = -vA / vB;          // vA = -vB * R49/R48: the a-term of the V net
    return m;
}

const Model& model()
{
    static const Model m = build();
    return m;
}

} // namespace

Yuv encodeNibble(unsigned nibble)
{
    // Phase i <-> LS175 D(3 - i) ([A] alignment, see the header).
    const int d0 = static_cast<int>((nibble >> 3) & 1u);
    const int d1 = static_cast<int>((nibble >> 2) & 1u);
    const int d2 = static_cast<int>((nibble >> 1) & 1u);
    const int d3 = static_cast<int>(nibble & 1u);
    const Model& m = model();
    const double a = d0 - d2, b = d1 - d3;
    Yuv c;
    // [B] LUMINANCE: the dot stream with its 3.56 MHz part trapped out — the
    // window's mean.
    c.y = static_cast<float>(d0 + d1 + d2 + d3) / 4.0f;
    c.u = static_cast<float>(m.uPerA * a);
    c.v = static_cast<float>(m.vPerB * (b - m.skew * a));
    return c;
}

std::uint32_t rgbOf(const Yuv& c)
{
    // The OE demod's YUV->RGB (Apple2Display_OeDemod.cpp), so a palette entry
    // and a demodulated pixel of the same word agree. [B] ITU-R BT.470-6
    // Table 2 items 2.4-2.5 (text layer): U = 0.493 (B - Y), V = 0.877 (R - Y);
    // these digits are its inverse within 0.2 %.
    const float r = c.y + 1.139883f * c.v;
    const float g = c.y - 0.394642f * c.u - 0.580622f * c.v;
    const float b = c.y + 2.032062f * c.u;
    auto q = [](float v) {
        return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    return 0xFF000000u | (q(b) << 16) | (q(g) << 8) | q(r);
}

const std::array<std::uint32_t, 16>& palette()
{
    static const std::array<std::uint32_t, 16> table = [] {
        std::array<std::uint32_t, 16> t{};
        for (unsigned n = 0; n < 16; ++n) t[n] = rgbOf(encodeNibble(n));
        return t;
    }();
    return table;
}

const ChromaMatrix& chromaMatrix()
{
    // a = d0 - d2 = p3 - p1 = -2 Un,  b = d1 - d3 = p2 - p0 = -2 Vn.
    static const ChromaMatrix mx = [] {
        const Model& m = model();
        ChromaMatrix k;
        k.uu = static_cast<float>(-2.0 * m.uPerA);
        k.uv = 0.0f;
        k.vu = static_cast<float>(2.0 * m.vPerB * m.skew);
        k.vv = static_cast<float>(-2.0 * m.vPerB);
        return k;
    }();
    return mx;
}

} // namespace pom2::palenc

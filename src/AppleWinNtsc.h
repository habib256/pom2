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

// AppleWin-style NTSC composite simulation (CPU-only).
//
// A port of AppleWin `source/NTSC.cpp` (Sheldon Simms / Tom Charlesworth /
// Michael Pohoreski — GPL v2+): its table builder `initChromaPhaseTables()`
// and the part of its scanner that places a line and picks a table.
// [D] AppleWin @ d3c98bae, another emulator: this is PARITY WITH APPLEWIN,
// not a model of a monitor. What is taken and what is deliberately not is
// the pin table in docs/dev/display-applewin-ntsc.md § AppleWin NTSC (`ColorAppleWin`); the citations are inline in the
// .cpp.
//
// Algorithm in three steps:
//
//   1. Walk the 14.318 MHz 1-bit luminance bitstream sample by sample.
//      For each sample, push it into a 12-bit shift register (history).
//   2. Look up `lut[phase][history]` where `phase = sample & 3` — Apple II's
//      pixel clock is 4× the NTSC color subcarrier, so the subcarrier
//      rotates 90° per sample. The LUT bakes three 2-pole IIR filters
//      (signal pre-filter, chroma band-pass, luma low-pass), the I/Q
//      quadrature demodulation and the YIQ→RGB matrix into one RGBA8
//      value. Three colour tables — Monitor (luma y0), Color-TV (comb luma
//      y1) and POM2's saturated "Idealized" (y0, chroma ×1.6: POM2's own,
//      NOT AppleWin's VT_COLOR_IDEALIZED, which is a palette-cell renderer)
//      — and AppleWin's two black-and-white tables for a column with no
//      colour (the raw bit; the TV's y1). Output dot x reads the history
//      ending at sample x + kLead (AppleWin's placement, see the .cpp).
//   3. Tv sub-mode: AppleWin's in-between line, a 50 % blend with the
//      previous Apple scanline of the same frame, folded into one row per
//      line (3/4 this line + 1/4 the previous).
//
// Cost is one LUT lookup per output dot — typical scanlines render in
// well under 100 µs on a single x86 core, comparable to the existing
// MAME LUT path.

#ifndef POM2_APPLEWIN_NTSC_H
#define POM2_APPLEWIN_NTSC_H

#include <cstdint>

namespace pom2 {

struct AppleWinNtsc
{
    enum class SubMode { Monitor, Tv, Idealized };

    /// Dots a decoded line is moved left of the history it reads
    /// (AppleWin's `g_pVideoAddress -= 2`, NTSC.cpp:766-769).
    static constexpr int kLead = 2;

    // Initialise the static tables (three `[4][4096]` colour tables and two
    // `[4096]` black-and-white ones — ~224 KB). Idempotent — the second call
    // is a no-op. Safe to call from any thread (tables written once,
    // read-only after).
    static void ensureInitialized();

    // Diagnostic/calibration only: rebuild the tables with an additive
    // offset (radians) to the CYCLESTART subcarrier angle, to pin the
    // column→hue alignment against the MAME reference. Used by the render
    // tool's phase sweep. NOT thread-safe; call before any concurrent render.
    static void rebuildForPhase(float phaseShiftRadians);

    /// The tables themselves, packed RGBA (0xAABBGGRR): the colour table of
    /// `mode`, `[4][4096]` row-major by phase; the black-and-white table a
    /// column with no colour reads, `[4096]` by history (Tv: y1, else the
    /// raw bit). For the pin test (applewin_ntsc_tables).
    static const uint32_t* colourTable(SubMode mode);
    static const uint32_t* bnwTable(SubMode mode);

    // Render one scanline of width `w` samples (`w` is typically 560)
    // from the 1-bit luminance signal `src` into RGBA destination `dst`,
    // with no vertical blend. `phaseOffset` is 1 for the 14 MHz modes
    // (MAME rotl4 absX+1), else 0. Bit c of `noColour` set: byte column c
    // (samples [14c, 14c+14)) goes through the black-and-white table; of
    // `rawCols`: it is the raw dot whatever the sub-mode (POM2's, for a
    // card's text colours — not AppleWin's).
    static void renderLine(const uint8_t* src,
                           uint32_t*      dst,
                           int            w,
                           SubMode        mode,
                           int            phaseOffset = 0,
                           uint64_t       noColour = 0,
                           uint64_t       rawCols = 0);

    // Render the whole signal buffer (h scanlines of `w` samples each)
    // into `dst`, the Tv blend included (not over `rawCols`). `rowPhase`
    // (per row) overrides `phaseOffset`; `noColour` and `rawCols` (per row)
    // are renderLine's masks.
    static void renderFrame(const uint8_t* src,
                            uint32_t*      dst,
                            int            w, int h,
                            SubMode        mode,
                            int            phaseOffset = 0,
                            const uint8_t* rowPhase = nullptr,
                            const uint64_t* noColour = nullptr,
                            const uint64_t* rawCols = nullptr);
};

} // namespace pom2

#endif // POM2_APPLEWIN_NTSC_H

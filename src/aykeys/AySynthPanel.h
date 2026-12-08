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

// AySynthPanel — the drawing primitives of the AY Keyboard's front panel: an
// original instrument face in the manner of an early-1980s polyphonic
// synthesiser (charcoal panel, wooden end cheeks, silk-screened section
// boxes, capped buttons with an LED, rotary knobs, a fluorescent display,
// LED bar meters, a real-looking keyboard). It is no maker's panel: no logo,
// no name, no artwork is reproduced.
//
// Everything is procedural (ImDrawList): no image, no extra font. Every size
// is a multiple of the current font size (`em`), so the panel follows the UI
// scale and the monitor's DPI the way the rest of the UI does. Nothing here
// allocates: the primitives draw from their arguments and keep no state,
// except a knob's value at the start of a drag (ImGui's own state storage).
//
// This file knows nothing of the AY chip nor of the window's layout: it
// draws controls, AyKeysEditor decides which and where. ImGui and the
// standard library only.

#ifndef AYKEYS_AY_SYNTH_PANEL_H
#define AYKEYS_AY_SYNTH_PANEL_H

#include "imgui.h"

namespace aykeys::panel {

/// `n` times the current font size.
float em(float n);

// ── colours ────────────────────────────────────────────────────────────
inline constexpr ImU32 kSilk       = IM_COL32(214, 212, 204, 255);   // silk-screen lettering
inline constexpr ImU32 kSilkDim    = IM_COL32(128, 128, 124, 255);
inline constexpr ImU32 kAccent     = IM_COL32(232, 112, 44, 255);    // the panel's orange stripe
inline constexpr ImU32 kVfd        = IM_COL32(118, 255, 214, 255);   // fluorescent display, lit
inline constexpr ImU32 kVfdDim     = IM_COL32(58, 150, 128, 255);
inline constexpr ImU32 kVfdGhost   = IM_COL32(13, 42, 37, 255);      // an unlit segment
inline constexpr ImU32 kVfdAmber   = IM_COL32(255, 190, 80, 255);
inline constexpr ImU32 kVfdRed     = IM_COL32(255, 86, 70, 255);     // an error on the display
inline constexpr ImU32 kCapIvory   = IM_COL32(216, 210, 192, 255);
inline constexpr ImU32 kCapGrey    = IM_COL32(128, 132, 138, 255);
inline constexpr ImU32 kCapAmber   = IM_COL32(224, 172, 60, 255);
inline constexpr ImU32 kCapRed     = IM_COL32(200, 66, 50, 255);
inline constexpr ImU32 kLedRed     = IM_COL32(255, 60, 44, 255);
inline constexpr ImU32 kLedGreen   = IM_COL32(80, 240, 110, 255);
inline constexpr ImU32 kLedAmber   = IM_COL32(255, 186, 50, 255);

/// `c` with its RGB multiplied by `f` (alpha kept).
ImU32 shade(ImU32 c, float f);
/// `a` to `b` by `t` (0 = a).
ImU32 blend(ImU32 a, ImU32 b, float t);

// ── lettering ──────────────────────────────────────────────────────────
/// The silk-screen lettering's size, as a fraction of the UI font.
inline constexpr float kSilkScale = 0.78f;
/// Size of `text` in the silk-screen lettering (smaller than the UI font);
/// `text` may hold '\n'.
ImVec2 silkSize(const char* text);
/// `text` centred on `centreX`, its LAST line ending at `bottomY`.
void silkText(ImDrawList* dl, float centreX, float bottomY, ImU32 colour, const char* text);
/// One line of text at `scale` times the UI font, top-left at `pos`.
void scaledText(ImDrawList* dl, ImVec2 pos, float scale, ImU32 colour, const char* text);
float scaledTextWidth(float scale, const char* text);
/// One line at the UI font in a field `width` wide at `pos`. A text too long
/// for the field scrolls through it, slowly, after a pause at its start (as
/// a display of the time would); `seconds` is the time since it was set.
void marqueeText(ImDrawList* dl, ImVec2 pos, float width, ImU32 colour, const char* text, double seconds);

// ── the instrument's body ──────────────────────────────────────────────
/// The panel face over [min, max], with a wooden cheek of the given widths
/// at each end.
void chassis(ImDrawList* dl, ImVec2 min, ImVec2 max, float leftCheek, float rightCheek);
/// The name strip: `name` at the left, the stripe, `tagline` at the right
/// (dropped when it does not fit). Takes `width` at the cursor.
void brandStrip(const char* name, const char* tagline, float width);

/// A section box of `size` at the cursor: a child window (it clips), its
/// title silk-screened over a coloured rule. `origin` / `inner` receive the
/// rectangle left for the controls. Always pair with endSection().
bool beginSection(const char* id, const char* title, ImVec2 size, ImU32 rule, ImVec2* origin, ImVec2* inner);
void endSection();
/// What a section adds around its controls.
float sectionChromeHeight();
float sectionPadX();

/// A display window: the fluorescent display, or (`smoked`) the dark window
/// of the LED meters.
void displayFrame(ImDrawList* dl, ImVec2 min, ImVec2 max, bool smoked = false);

// ── controls ───────────────────────────────────────────────────────────
enum class Glyph { None, Play, Pause, Stop, Load, Up, Down };

/// Column width a button with this caption wants, and a button's height
/// (two caption lines + the cap).
float ledButtonWidth(const char* caption);
float ledButtonHeight();
/// A capped button, its caption silk-screened above it, top-left of its
/// column at `pos`. `ledColour` 0 = no LED. Returns true when pressed. The
/// button is the last item: the caller may hang a tooltip on it.
bool ledButton(const char* id, const char* caption, ImVec2 pos, float columnWidth, bool lit, ImU32 capColour,
               ImU32 ledColour, Glyph glyph = Glyph::None, bool disabled = false);

float knobWidth();
float knobHeight();
/// A rotary knob over `lo..hi`. Drag (up or right = more; Shift = fine),
/// double-click = `reset`, right-click or Ctrl+click = type the value (Enter
/// or a click elsewhere keeps it, Escape gives the old one back). The wheel
/// steps it ONLY while the knob is held, so wheeling a panel past a knob
/// never changes it; with the keyboard focus the numeric keypad's + and -
/// step it (never the main row's: those are note keys on some layouts).
/// `curve` > 1 gives the low end of the range more of the travel. The
/// tooltip is `tooltip` followed by the gestures. Returns true when `*value`
/// changed.
bool knob(const char* id, const char* caption, ImVec2 pos, float columnWidth, int* value, int lo, int hi, int reset,
          float curve, const char* valueText, bool disabled, const char* tooltip);

// ── indicators ─────────────────────────────────────────────────────────
float sevenSegWidth(const char* text, float height);
/// Seven-segment digits (0-9, '-', ' ', and ':' '.' as narrow marks), the
/// unlit segments showing through as on a real display.
void sevenSeg(ImDrawList* dl, ImVec2 pos, float height, const char* text, ImU32 on, ImU32 ghost);
/// A bar of `total` LED segments, the first `lit` on at `brightness`.
void ledBar(ImDrawList* dl, ImVec2 min, ImVec2 size, int lit, int total, ImU32 colour, float brightness = 1.0f);
/// An AY envelope shape (R13, 0-15) drawn over four periods.
void envelopeShape(ImDrawList* dl, ImVec2 min, ImVec2 size, int shape, ImU32 colour, float thickness);

// ── the keyboard ───────────────────────────────────────────────────────
/// A white / black key over [p0, p1]. `tint` 0 = at rest, else the colour
/// of what sounds on it; `down` = pressed by the player.
void whiteKey(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 tint, bool down);
void blackKey(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 tint, bool down);
/// The felt strip and the shadow the panel casts on the keys' far end.
void keyBed(ImDrawList* dl, ImVec2 min, ImVec2 max, float felt);

}  // namespace aykeys::panel

#endif  // AYKEYS_AY_SYNTH_PANEL_H

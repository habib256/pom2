// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// CrtPanelPolicy — which controls of the CRT Settings window act on the
// picture now, and so which ones the window shows. No ImGui, no GL, no
// renderer: the same shape and the same reason as `KeyChord.h`,
// `MouseGrab.h` and `CardShortcutMenu.h` — the rule lived in the panel's
// drawing code, where no test could reach it, and it had drifted from the
// renderers (owner's report, 2026-12-05: "Sharp text does strictly nothing"
// on a MIXED screen, after it had come to govern full-screen TEXT only).
//
// WHERE EACH KNOB IS READ (the audit of 2026-12-05; the window obeys this,
// and `crt_panel_wiring` / `crt_glass_knobs` measure it):
//
//   * The GLASS PASS (`CrtEffectStack`, MainWindow_Screen.cpp) runs on every
//     display mode, and only while "CRT effects" is on. It reads brightness,
//     contrast, saturation, hue, sharpness (as a spatial unsharp mask),
//     persistence, phosphor gamma, scanlines, barrel, vignette, shadow mask,
//     luminance gain, the cable bandwidth and the glow.
//   * The OPENEMULATOR DECODER (the GPU shader, `NtscPostProcessor`, and its
//     CPU twin, `Apple2Display_OeDemod.cpp`) reads hue, sharpness (as the
//     chroma bandwidth: only ABOVE 0.5 — at and below it the decoder keeps
//     its soft kernel) and the PAL delay line, whether or not the glass runs.
//     On those two modes the glass pass is handed hue 0 and sharpness 0.5, so
//     the two knobs act once, in the decoder.
//   * "Crisp full-screen TEXT" (`textSharp`) is read by the two OpenEmulator
//     modes only: the colour tables and AppleWin draw full-screen TEXT from
//     the painters' crisp framebuffer, except AppleWin's TV, which decodes
//     it through its soft black-and-white table.
//   * "MIXED text" (`mixedText`, MixedTextChoice.h) acts on every composite
//     colour mode — the two OpenEmulator modes, AppleWin and the colour
//     tables — on any machine but a PAL //e (whose text carries no colour
//     anyway): it decides whether the MIXED band's dots are coloured
//     (`Apple2Display_Burst.cpp` mixedTextDots_). Its default is each mode's
//     own way: the decoders colour the band, the tables draw it crisp, so
//     on a decoder "Coloured" changes nothing and on a table "Crisp" does
//     not (mixedTextDefaultText says which, in the window).
//   * The PAL monitor and the cross-colour act on a PAL //e through a
//     composite colour mode (`Apple2Display::compositeColourPipeline`); every
//     other machine answers with the one NTSC monitor.
//   * The Monitor II frame is drawn around the picture in every mode, glass
//     or not — but not under the 3D voxel view, which replaces the picture.
//
// Monochrome and RGB carry no colour burst: no signal control acts there.

#ifndef POM2_CRT_PANEL_POLICY_H
#define POM2_CRT_PANEL_POLICY_H

#include "CrtPresets.h"   // pom2::crt::Monitor

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace pom2 {
namespace crtpanel {

/// What decides which controls exist: how the mode turns the Apple's video
/// into colour.
enum class Family : std::uint8_t {
    Decoded,     ///< Composite (OpenEmulator, GPU / CPU): the signal is demodulated
    AppleWin,    ///< AppleWin NTSC: the signal through AppleWin's filters
    Table,       ///< NTSC (MAME) x3, or the RGB mode with no RGB card: a colour table
    Monochrome,  ///< white / green / amber
    Rgb,         ///< RGB card (Le Chat Mauve) plugged: digital colour
};

/// Plain values, filled by the host.
struct Inputs {
    crt::Monitor monitor = crt::Monitor::CompositeOE;
    bool rgbCardPlugged = false;  ///< a Le Chat Mauve card behind the RGB mode
    bool palEncoder     = false;  ///< the last frame was of a PAL //e (Apple2Display::palEncoderActive)
    bool crtEffects     = true;   ///< the master toggle
    bool voxelView      = false;  ///< the 3D view is open: no Monitor II frame is drawn
    bool shadowMaskOn   = false;  ///< NtscParams::shadowMask != Off
    bool glowOn         = false;  ///< NtscParams::bloom > 0
    bool shaderFailed   = false;  ///< NtscPostProcessor::failed()
};

enum class Control : std::uint8_t {
    MonitorFrame,
    // ── Signal — shared by every display mode, glass or not ──
    PalMonitor, NtscMonitor, CrossColour, PalDelayLine, CrispText, MixedText,
    // ── Picture — per display mode ──
    Brightness, Contrast, Saturation, Hue, Sharpness, CableBandwidth,
    // ── Glass — per display mode ──
    Scanlines, ShadowMask, MaskStrength, Curvature, Vignette, Glow, GlowRadius,
    GlowThreshold, Persistence, PhosphorGamma, LuminanceGain,
    Count
};
constexpr std::size_t kControls = static_cast<std::size_t>(Control::Count);

enum class State : std::uint8_t {
    Hidden,    ///< cannot act in this mode: not drawn
    Disabled,  ///< could act, does not now (greyed, `reason` on hover)
    Live,
};

enum class Group : std::uint8_t { Header, Signal, Picture, Glass };

inline Group groupOf(Control c)
{
    if (c == Control::MonitorFrame) return Group::Header;
    if (c < Control::Brightness)    return Group::Signal;
    if (c < Control::Scanlines)     return Group::Picture;
    return Group::Glass;
}

struct Layout {
    Family family = Family::Decoded;
    std::array<State, kControls> state{};
    std::array<const char*, kControls> reason{};  ///< why Disabled; nullptr otherwise
    /// The lowest Sharpness that changes the picture: the decoder's kernel
    /// only sharpens above 0.5. Everything else takes the field's 0..1.
    float sharpnessMin = 0.0f;
    /// The OpenEmulator GPU shader could not be built: say so (only on the
    /// mode that uses it).
    bool shaderWarning = false;

    State at(Control c) const { return state[static_cast<std::size_t>(c)]; }
    bool shown(Control c) const { return at(c) != State::Hidden; }
    bool live(Control c) const { return at(c) == State::Live; }
    const char* why(Control c) const { return reason[static_cast<std::size_t>(c)]; }
    bool groupShown(Group g) const
    {
        for (std::size_t i = 0; i < kControls; ++i)
            if (groupOf(static_cast<Control>(i)) == g && state[i] != State::Hidden) return true;
        return false;
    }
};

inline Family familyOf(crt::Monitor m, bool rgbCardPlugged)
{
    using M = crt::Monitor;
    switch (m) {
        case M::CompositeOE:
        case M::CompositeOECpu: return Family::Decoded;
        case M::AppleWin:       return Family::AppleWin;
        case M::MonoWhite:
        case M::MonoGreen:
        case M::MonoAmber:      return Family::Monochrome;
        // The RGB mode with no card paints composite colour exactly as the
        // NTSC (MAME) table does (Apple2Display::chatMauveActive).
        case M::ChatMauve:      return rgbCardPlugged ? Family::Rgb : Family::Table;
        case M::ColorNtsc:
        case M::ColorMedium:
        case M::Color4Bit:
        case M::Count:          break;
    }
    return Family::Table;
}

/// One line, in plain words, for the window's header.
inline const char* familyText(Family f)
{
    switch (f) {
        case Family::Decoded:    return "Composite colour, decoded from the video signal (OpenEmulator)";
        case Family::AppleWin:   return "Composite colour, decoded from the video signal (AppleWin)";
        case Family::Table:      return "Composite colour, from a colour table";
        case Family::Monochrome: return "Monochrome: no colour signal";
        case Family::Rgb:        return "RGB: digital colour from the card, no colour signal";
    }
    return "";
}

/// The name the Display menu gives the mode (MainWindow_Chrome.cpp
/// renderColorPipelineItems).
inline const char* modeLabel(crt::Monitor m)
{
    static const char* const k[crt::kMonitors] = {
        "NTSC (MAME)", "NTSC (MAME) — medium", "NTSC (MAME) — 4-bit square",
        "RGB card — Le Chat Mauve", "Composite (OpenEmulator, GPU)",
        "Composite (OpenEmulator, CPU)", "Monochrome — White",
        "Monochrome — Green (P31)", "Monochrome — Amber",
        "AppleWin NTSC (TV line blur)",
    };
    const auto i = static_cast<std::size_t>(m);
    return i < crt::kMonitors ? k[i] : "";
}

/// What "MIXED text: as this display mode does" means for a family, in
/// plain words (CrtSettings_ImGui.cpp shows it under the choice).
inline const char* mixedTextDefaultText(Family f)
{
    switch (f) {
        case Family::Decoded:
        case Family::AppleWin:
            return "This display mode colours it, as an NTSC Apple II does.";
        case Family::Table:
            return "This display mode draws it crisp, as MAME does by default.";
        case Family::Monochrome:
        case Family::Rgb:
            break;
    }
    return "";
}

constexpr const char* kNeedsGlass = "Needs the CRT effects on (the button at the top).";

inline Layout layoutFor(const Inputs& in)
{
    Layout l;
    l.family = familyOf(in.monitor, in.rgbCardPlugged);
    const bool decoded   = l.family == Family::Decoded;
    const bool composite = decoded || l.family == Family::AppleWin || l.family == Family::Table;

    auto put = [&](Control c, State s, const char* why = nullptr) {
        l.state[static_cast<std::size_t>(c)]  = s;
        l.reason[static_cast<std::size_t>(c)] = s == State::Disabled ? why : nullptr;
    };
    // A control the glass pass reads.
    auto glass = [&](Control c) {
        put(c, in.crtEffects ? State::Live : State::Disabled, kNeedsGlass);
    };

    if (in.voxelView)
        put(Control::MonitorFrame, State::Disabled, "The 3D view replaces the picture: no frame is drawn.");
    else
        put(Control::MonitorFrame, State::Live);

    // ── Signal ──
    put(Control::PalMonitor,   composite && in.palEncoder  ? State::Live : State::Hidden);
    put(Control::CrossColour,  composite && in.palEncoder  ? State::Live : State::Hidden);
    put(Control::NtscMonitor,  composite && !in.palEncoder ? State::Live : State::Hidden);
    put(Control::PalDelayLine, decoded ? State::Live : State::Hidden);
    put(Control::CrispText,    decoded ? State::Live : State::Hidden);
    put(Control::MixedText,    composite && !in.palEncoder ? State::Live : State::Hidden);

    // ── Picture ──
    glass(Control::Brightness);
    glass(Control::Contrast);
    glass(Control::Saturation);
    glass(Control::CableBandwidth);
    if (decoded) {
        // The decoder's own knobs: live with the glass off.
        put(Control::Hue, State::Live);
        put(Control::Sharpness, State::Live);
        l.sharpnessMin = 0.5f;
    } else {
        glass(Control::Hue);
        glass(Control::Sharpness);
    }

    // ── Glass ──
    for (Control c : {Control::Scanlines, Control::ShadowMask, Control::Curvature,
                      Control::Vignette, Control::Glow, Control::Persistence,
                      Control::PhosphorGamma, Control::LuminanceGain})
        glass(c);
    glass(Control::MaskStrength);
    if (in.crtEffects && !in.shadowMaskOn)
        put(Control::MaskStrength, State::Disabled, "The shadow mask is off.");
    glass(Control::GlowRadius);
    glass(Control::GlowThreshold);
    if (in.crtEffects && !in.glowOn) {
        put(Control::GlowRadius, State::Disabled, "The glow is off.");
        put(Control::GlowThreshold, State::Disabled, "The glow is off.");
    }

    l.shaderWarning = in.shaderFailed && in.monitor == crt::Monitor::CompositeOE;
    return l;
}

}  // namespace crtpanel
}  // namespace pom2

#endif  // POM2_CRT_PANEL_POLICY_H

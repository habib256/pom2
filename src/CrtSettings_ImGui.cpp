// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// CrtSettings_ImGui — the CRT Settings window (see the header). Four parts,
// top to bottom:
//
//   header   what is on screen (the display mode and, in plain words, how it
//            makes colour — that decides which controls exist), the CRT
//            effects switch, the Monitor II frame;
//   Signal   what the Apple sends and how the monitor decodes it — one
//            setting for every display mode, live with the glass off;
//   Picture  the monitor's knobs, per display mode;
//   Glass    the tube, per display mode, greyed as a block with the glass off;
//   footer   the preset button and the one sentence on what is kept where.
//
// A control that cannot act on the mode on screen is not drawn; one that
// could but does not now is greyed and says why (CrtPanelPolicy.h).

#include "CrtSettings_ImGui.h"

#include "Pom2Theme.h"

#include "imgui.h"
#include "imgui_internal.h" // TempInputIsActive: Ctrl-click edits must stay opaque

#include <algorithm>
#include <cfloat>
#include <cstddef>
#include <cstdio>
#include <initializer_list>

namespace pom2 {

namespace {

using crt::Field;
using crtpanel::Control;
using crtpanel::State;

const char* const kPalMonitors[] = {"JVC TM-1010PN (PAL)", "Philips CM8802 (PAL)"};

constexpr const char* kMonitorTip =
    "Which colour monitor POM2 answers as when a beam-synchronised\n"
    "program disturbs the colour reference of some lines: when colour\n"
    "is cut, and how it comes back. An ordinary picture is the same on\n"
    "all of them.\n\n"
    "JVC TM-1010PN (PAL): fitted to photographs of a real PAL //e on\n"
    "that monitor. It answers line by line.\n\n"
    "Philips CM8802 (PAL): the rules the author of AccurApple drew\n"
    "from his own monitor. It answers for the whole frame.\n\n"
    "AppleColor Composite IIe (NTSC): the rules the author of\n"
    "GSSquared fitted to photographs. Colour holds through many\n"
    "disturbed lines.\n\n"
    "The machine's colour circuit picks the list: a PAL //e has the\n"
    "two PAL monitors; every other machine, a //c PAL included, the\n"
    "NTSC one.";

}  // namespace

void renderCrtSettingsWindow(CrtSettingsView& v, bool* open)
{
    if (!open || !*open) return;
    ImGui::SetNextWindowSize(ImVec2(400, 620), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kCrtSettingsWindowName, open)) {
        ImGui::End();
        return;
    }

    const Palette& pal = palette();
    const auto u32 = ImGui::ColorConvertU32ToFloat4;
    crt::Overrides& ov = *v.overrides;
    const crt::Monitor mon = v.inputs.monitor;
    const NtscParams base = crt::preset(mon);
    NtscParams& p = v.params;
    const NtscParams before = p;
    bool restored = false;
    // Vertex range of the mouse-dragged slider row. The draw list is rebuilt
    // each frame, so opacity restores immediately on release/close/collapse.
    int draggedRowFirst = -1, draggedRowEnd = -1;

    // ── Header ───────────────────────────────────────────────────────────
    // What is being shown decides what exists below, so it comes first. It
    // follows the display mode; there is no selector here on purpose —
    // editing a monitor that is not on screen is moving sliders blind.
    ImGui::PushStyleColor(ImGuiCol_Text, u32(pal.textDim));
    ImGui::TextUnformatted("Display mode:");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextUnformatted(crtpanel::modeLabel(mon));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Chosen in the Display menu. This window edits the look of\n"
                          "the mode on screen, and shows only what acts on it.");
    {
        const crtpanel::Family family = crtpanel::familyOf(mon, v.inputs.rgbCardPlugged);
        ImGui::PushStyleColor(ImGuiCol_Text, u32(pal.textDim));
        ImGui::TextWrapped("%s", crtpanel::familyText(family));
        ImGui::PopStyleColor();
    }

    // Master ON/OFF for the glass pass. Tint the face at low alpha and put
    // the full-strength colour on the text: a saturated full-width slab was
    // the loudest thing in the UI.
    {
        const ImVec4 col = u32(v.crtEffects ? pal.ok : pal.danger);
        ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(col.x, col.y, col.z, 0.20f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(col.x, col.y, col.z, 0.32f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(col.x, col.y, col.z, 0.44f));
        ImGui::PushStyleColor(ImGuiCol_Text, col);
        if (ImGui::Button(v.crtEffects ? "CRT effects: ON  —  click to disable"
                                       : "CRT effects: OFF  —  click to enable",
                          ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
            v.crtEffects = !v.crtEffects;
        ImGui::PopStyleColor(4);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The tube: Picture and Glass below. Off, the picture goes to the\n"
                              "screen as the display mode made it.\n"
                              "The Signal settings and the Monitor II frame act either way.");
    }

    v.inputs.crtEffects   = v.crtEffects;
    v.inputs.shadowMaskOn = p.shadowMask != NtscParams::ShadowMask::Off;
    v.inputs.glowOn       = p.bloom > 0.0f;
    const crtpanel::Layout lay = crtpanel::layoutFor(v.inputs);

    ImGui::BeginDisabled(!lay.live(Control::MonitorFrame));
    ImGui::Checkbox("Monitor II frame", &v.monitorFrame);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Draws an Apple Monitor II's case around the picture,\n"
                          "with the CRT effects on or off.%s%s",
                          lay.why(Control::MonitorFrame) ? "\n\n" : "",
                          lay.why(Control::MonitorFrame) ? lay.why(Control::MonitorFrame) : "");

    if (lay.shaderWarning) {
        // Only on the GPU mode, and only once its shader was asked for and
        // failed (NtscPostProcessor::failed): the warning used to show for a
        // shader nobody had used yet, and named both OpenEmulator modes when
        // the CPU one has no shader at all.
        ImGui::PushStyleColor(ImGuiCol_Text, u32(pal.warn));
        ImGui::TextWrapped("The OpenEmulator GPU shader could not be built: most frames are "
                           "shown through the NTSC colour table instead. "
                           "Composite (OpenEmulator, CPU) decodes without it.");
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered() && !v.shaderError.empty())
            ImGui::SetTooltip("%s", v.shaderError.c_str());
    }

    // Labels lead, controls fill the rest of the row: ImGui's native
    // SliderFloat puts its label on the RIGHT, which made the panel read
    // "bar → number → name" and clipped the longest label. Measured from the
    // widest label rather than hardcoded so it survives the UI zoom.
    float labelW = 0.0f;
    for (const char* s : {"Cable bandwidth", "Colour sharpness", "Glow threshold",
                          "Phosphor gamma", "Luminance gain", "Cross-colour"})
        labelW = std::max(labelW, ImGui::CalcTextSize(s).x);
    labelW += ImGui::GetStyle().ItemSpacing.x * 2.0f;

    auto hoverTip = [&](const char* tip, const char* why, Field f, const char* fmt) {
        const bool mine = f != Field::Count && ov.has(mon, f);
        if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) return;
        if (!tip && !why && !mine) return;
        ImGui::BeginTooltip();
        if (tip) ImGui::TextUnformatted(tip);
        if (why) {
            if (tip) ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, u32(pal.warn));
            ImGui::TextUnformatted(why);
            ImGui::PopStyleColor();
        }
        if (mine) {
            char preset[48];
            std::snprintf(preset, sizeof preset, fmt,
                          static_cast<double>(crt::get(base, f)));
            ImGui::TextDisabled("Changed on this display mode — preset %s.\n"
                                "Right-click the control to restore it.", preset);
        }
        ImGui::EndTooltip();
    };
    // The label of a control the user changed on this monitor is drawn in the
    // accent colour; its tooltip says what the preset is.
    auto label = [&](const char* text, Field f, const char* tip, const char* why,
                     const char* fmt) {
        const bool mine = f != Field::Count && ov.has(mon, f);
        if (mine) ImGui::PushStyleColor(ImGuiCol_Text, u32(pal.accent));
        ImGui::TextUnformatted(text);
        if (mine) ImGui::PopStyleColor();
        hoverTip(tip, why, f, fmt);
        return mine;
    };
    // One per-monitor slider row, drawn only if the policy shows it.
    auto slider = [&](Control c, const char* text, const char* id, float* value,
                      float lo, float hi, const char* tip, const char* fmt = "%.2f") {
        if (!lay.shown(c)) return;
        const int rowFirst = ImGui::GetWindowDrawList()->VtxBuffer.Size;
        const Field f = crt::fieldAt(p, value);
        ImGui::BeginDisabled(!lay.live(c));
        const bool mine = label(text, f, tip, lay.why(c), fmt);
        ImGui::SameLine(labelW);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::SliderFloat(id, value, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        hoverTip(tip, lay.why(c), f, fmt);
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
            !ImGui::TempInputIsActive(ImGui::GetItemID())) {
            draggedRowFirst = rowFirst;
            draggedRowEnd = ImGui::GetWindowDrawList()->VtxBuffer.Size;
        }
        if (mine && lay.live(c) && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            ov.clear(mon, f);
            restored = true;
        }
    };
    auto checkbox = [&](Control c, const char* text, bool* value, const char* tip) {
        if (!lay.shown(c)) return;
        ImGui::Checkbox(text, value);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    };
    auto groupNote = [&](const char* text) {
        ImGui::PushStyleColor(ImGuiCol_Text, u32(pal.textDim));
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
    };

    // ── Signal ───────────────────────────────────────────────────────────
    // The machine and the monitor's decoder: one setting for every display
    // mode, and none of them needs the glass.
    if (lay.groupShown(crtpanel::Group::Signal)) {
        ImGui::SeparatorText("Signal (all display modes)");
        if (lay.shown(Control::PalMonitor)) {
            ImGui::TextUnformatted("Monitor");
            const bool hovered = ImGui::IsItemHovered();
            ImGui::SameLine(labelW);
            ImGui::SetNextItemWidth(-FLT_MIN);
            int which = std::clamp(v.palMonitor, 0, 1);
            if (ImGui::Combo("##burstmonitor", &which, kPalMonitors, 2)) {
                v.palMonitor = which;
                v.palMonitorChanged = true;
            }
            if (hovered || ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kMonitorTip);
        }
        if (lay.shown(Control::NtscMonitor)) {
            // One NTSC monitor is modelled: named, not chosen.
            ImGui::TextUnformatted("Monitor");
            const bool hovered = ImGui::IsItemHovered();
            ImGui::SameLine(labelW);
            ImGui::TextUnformatted("AppleColor Composite IIe (NTSC)");
            if (hovered || ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kMonitorTip);
        }
        if (lay.shown(Control::CrossColour)) {
            // The fine coloured texture of a line whose luminance carries the
            // dot pattern. Its amount is the one unmeasured figure of that
            // model, so it is the user's.
            constexpr const char* tip =
                "The fine coloured texture a PAL monitor shows on lines where\n"
                "the Apple's luminance filter is out: the dot pattern, at\n"
                "3.56 MHz, beating against the monitor's 4.43 MHz colour\n"
                "reference. Only beam-synchronised programs make such lines.\n\n"
                "0 = none. 0.50 = the model's figure. How strong it really is on\n"
                "a given monitor was not measured. Nothing else in the picture\n"
                "changes.";
            ImGui::TextUnformatted("Cross-colour");
            const bool hovered = ImGui::IsItemHovered();
            ImGui::SameLine(labelW);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::SliderFloat("##crosscolour", &v.crossColour, 0.0f, 1.0f, "%.2f",
                                   ImGuiSliderFlags_AlwaysClamp))
                v.crossColourChanged = true;
            if (hovered || ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        }
        // PAL composite, line-phase averaging. Off by default (POM2 ships with
        // the NTSC look most users associate with the Apple II). It describes
        // the decoder, not a look — one setting for every monitor.
        checkbox(Control::PalDelayLine, "PAL decoding (delay line)", &p.palMode,
                 "Decodes the colour as a PAL set does, with its delay line: each\n"
                 "line's colour is averaged with the line above. Softer colour\n"
                 "from line to line.\n\n"
                 "Only the two Composite (OpenEmulator) modes decode the signal\n"
                 "this way, so this is not shown on the others.");
        checkbox(Control::CrispText, "Crisp full-screen TEXT", &p.textSharp,
                 "When the WHOLE screen is in TEXT mode, show it crisp instead of\n"
                 "through the colour decoder (which softens the letters and\n"
                 "fringes them with colour).\n\n"
                 "No effect on graphics, nor on the four text lines of a MIXED\n"
                 "screen: \"MIXED text\" is for those.");
        // The MIXED band's text (MixedTextChoice.h). An NTSC machine sends
        // it with its burst, so a colour monitor fringes it ([B] Sather IIe
        // pp. 8-6, 8-16); the colour tables draw it crisp by default, as
        // MAME does. One choice for every composite colour mode.
        if (lay.shown(Control::MixedText)) {
            constexpr const char* tip =
                "An NTSC Apple II sends the four text lines under a MIXED\n"
                "graphics screen with its colour signal, so a colour monitor\n"
                "fringes them green and violet.\n\n"
                "As this display mode does: the Composite (OpenEmulator) and\n"
                "AppleWin modes colour them, as the machine does; the NTSC\n"
                "(MAME) modes draw them crisp, as MAME does unless asked.\n"
                "Coloured (real NTSC machine): every colour mode colours them,\n"
                "through the same colour decoding as the graphics above.\n"
                "Crisp, no colour (as on PAL): every mode draws them crisp and\n"
                "white, as a PAL //e does. Not what an NTSC machine shows;\n"
                "easier to read, 80-column text above all.\n\n"
                "Not shown on a PAL //e: its text is never coloured.";
            const char* const items[] = {"As this display mode does",
                                         "Coloured (real NTSC machine)",
                                         "Crisp, no colour (as on PAL)"};
            ImGui::TextUnformatted("MIXED text");
            const bool hovered = ImGui::IsItemHovered();
            ImGui::SameLine(labelW);
            ImGui::SetNextItemWidth(-FLT_MIN);
            int which = std::clamp(static_cast<int>(p.mixedText), 0, 2);
            if (ImGui::Combo("##mixedtext", &which, items, 3))
                p.mixedText = static_cast<MixedText>(which);
            if (hovered || ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
            if (p.mixedText == MixedText::PipelineDefault)
                groupNote(crtpanel::mixedTextDefaultText(lay.family));
        }
    }

    // ── Picture ──────────────────────────────────────────────────────────
    const bool decoded = lay.family == crtpanel::Family::Decoded;
    ImGui::SeparatorText("Picture (this display mode)");
    if (!v.crtEffects)
        groupNote(decoded ? "With the CRT effects off, only Hue and Colour sharpness act: "
                            "they are the decoder's."
                          : "Off with the CRT effects.");
    slider(Control::Brightness, "Brightness", "##bright", &p.brightness, -0.5f, 0.5f,
           "Raises or lowers the whole picture.");
    slider(Control::Contrast, "Contrast", "##contrast", &p.contrast, 0.5f, 1.5f,
           "Stretches the picture around mid-grey.");
    slider(Control::Saturation, "Saturation", "##sat", &p.saturation, 0.0f, 2.0f,
           "How strong the colours are. 0 = black and white.");
    slider(Control::Hue, "Hue", "##hue", &p.hue, -0.5f, 0.5f,
           decoded ? "Turns the decoded colours around the colour wheel:\n"
                     "+/-0.50 = a quarter turn either way. Done in the\n"
                     "decoder, so it acts with the CRT effects off too."
                   : "Turns every colour around the colour wheel (on a\n"
                     "monochrome tube: the phosphor's tint).\n"
                     "+/-0.50 = a quarter turn either way.");
    // The decoder's kernel only widens ABOVE 0.5 (NtscPostProcessor.cpp
    // `sharp`, Apple2Display_OeDemod.cpp): the slider starts where it acts.
    slider(Control::Sharpness, decoded ? "Colour sharpness" : "Sharpness", "##sharp",
           &p.sharpness, lay.sharpnessMin, 1.0f,
           decoded ? "The decoder's colour bandwidth. 0.50 = the composite\n"
                     "monitor's: soft colour edges (the default). Higher =\n"
                     "sharper colour edges, with coloured ringing."
                   : "Sharpens (above 0.50) or softens (below) the picture.\n"
                     "0.50 = unchanged.");
    // The cable between the machine and the tube, as one figure in MHz: the
    // interesting case — Le Chat Mauve — is a choice of connector, the TTL
    // RGB header (square dots, 0 = off) or the analog Péritel socket. The
    // filter runs on the source sample grid, so the same figure lands
    // differently per video mode and needs no per-mode knob.
    slider(Control::CableBandwidth, "Cable bandwidth", "##rgbbw", &p.rgbBandwidthMHz,
           0.0f, 8.0f,
           "Bandwidth of the video cable, in MHz.\n"
           "0 = off: a direct (TTL) link, square dots.\n"
           "About 5-6 = an analog RGB (Peritel/SCART) cable: 560-dot\n"
           "detail (DHGR, 80 columns) softens, 280-dot HGR barely moves.\n"
           "Above what a mode can carry, nothing changes.",
           "%.1f MHz");

    // ── Glass ────────────────────────────────────────────────────────────
    ImGui::SeparatorText("Glass (this display mode)");
    if (!v.crtEffects) groupNote("Off with the CRT effects.");
    slider(Control::Scanlines, "Scanlines", "##scan", &p.scanlines, 0.0f, 1.0f,
           "Dark gaps between the lines of the picture.\n0 = none, 1 = black.");
    if (lay.shown(Control::ShadowMask)) {
        // Procedural — no texture upload, no cost when Off.
        static const char* kMaskNames[] = {
            "Off", "Triad (3-stripe)", "Aperture grille (Trinitron)",
            "Dot mask (offset triads)"
        };
        constexpr const char* tip = "The pattern of coloured stripes or dots of a colour tube.";
        int maskIdx = static_cast<int>(p.shadowMask);
        ImGui::BeginDisabled(!lay.live(Control::ShadowMask));
        const bool mine = label("Shadow mask", Field::ShadowMask, tip,
                                lay.why(Control::ShadowMask), "%.0f");
        ImGui::SameLine(labelW);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##mask", &maskIdx, kMaskNames, IM_ARRAYSIZE(kMaskNames)))
            p.shadowMask = static_cast<NtscParams::ShadowMask>(maskIdx);
        ImGui::EndDisabled();
        hoverTip(tip, lay.why(Control::ShadowMask), Field::ShadowMask, "%.0f");
        if (mine && lay.live(Control::ShadowMask) && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            ov.clear(mon, Field::ShadowMask);
            restored = true;
        }
    }
    slider(Control::MaskStrength, "Mask strength", "##maskstr", &p.shadowMaskStrength,
           0.0f, 1.0f, "How visible the shadow mask is.");
    slider(Control::Curvature, "Curvature", "##barrel", &p.barrel, 0.0f, v.barrelMax,
           "The bulge of the tube's glass. 0 = flat.");
    slider(Control::Vignette, "Vignette", "##vign", &p.centerLighting, 0.5f, 1.0f,
           "Darker edges, as on a real tube. 1.00 = even lighting.");
    // Light scattered in the glass and the phosphor layer: the bright parts
    // of the picture spill a soft halo over their surroundings. Off on the
    // colour presets, on (modestly) on the monochrome ones.
    slider(Control::Glow, "Glow", "##bloom", &p.bloom, 0.0f, 1.0f,
           "Light spilling out of the bright parts of the picture.\n"
           "0 = off (and costs nothing).");
    slider(Control::GlowRadius, "Glow radius", "##bloomrad", &p.bloomRadius, 0.5f, 6.0f,
           "How far the halo reaches, in 560-dot columns per blur tap.", "%.1f");
    slider(Control::GlowThreshold, "Glow threshold", "##bloomthr", &p.bloomThreshold,
           0.0f, 1.0f,
           "Only what is brighter than this glows.\n"
           "Lower = the whole picture hazes; higher = highlights only.");
    slider(Control::Persistence, "Persistence", "##persist", &p.persistence, 0.0f, 0.95f,
           "The phosphor's afterglow: how much of one frame is still\n"
           "lit on the next. 0 = none.");
    slider(Control::PhosphorGamma, "Phosphor gamma", "##gamma", &p.phosphorGamma, 0.6f, 2.6f,
           "The tube's response curve. 1.00 = flat; above 1 deepens\n"
           "the shadows, below lifts them.");
    slider(Control::LuminanceGain, "Luminance gain", "##lumgain", &p.luminanceGain, 1.0f, 2.0f,
           "Brightens the picture after the glass, to make up for what\n"
           "the scanlines and the shadow mask darken.");

    // ── Presets ──────────────────────────────────────────────────────────
    ImGui::Separator();
    const int mineCount = ov.count(mon);
    ImGui::BeginDisabled(mineCount == 0);
    if (ImGui::Button("Back to this display mode's preset")) {
        ov.clear(mon);
        restored = true;
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Puts every Picture and Glass control of this display mode back to\n"
                          "its built-in preset. The Signal settings are not touched.");
    ImGui::SameLine();
    if (mineCount == 0) ImGui::TextDisabled("nothing changed");
    else ImGui::TextDisabled("%d control%s changed", mineCount, mineCount == 1 ? "" : "s");
    groupNote("Picture and Glass are kept for each display mode: a built-in preset, "
              "plus what you changed (highlighted; right-click one to put it back). "
              "Signal settings are shared by every mode.");

    // Whatever moved this frame becomes this monitor's own value. Read off the
    // difference rather than reported control by control, so a control added
    // to the window cannot forget to register.
    bool changed = false;
    for (std::size_t f = 0; f < crt::kFields; ++f) {
        const auto field = static_cast<Field>(f);
        const float now = crt::get(p, field);
        if (now != crt::get(before, field)) {
            ov.set(mon, field, now);
            changed = true;
        }
    }
    changed = changed || p.palMode != before.palMode || p.textSharp != before.textSharp ||
              p.mixedText != before.mixedText;
    v.paramsChanged = changed || restored;

    if (draggedRowFirst >= 0 && !ImGui::IsWindowDocked()) {
        // Fade only this window, including its already-drawn background and
        // title bar. Global style alpha would also affect popups and would
        // need last-frame state before Begin(). Keep the active row readable.
        // Docked panels do not cover the picture and share their host's bg.
        auto& vertices = ImGui::GetWindowDrawList()->VtxBuffer;
        for (int i = 0; i < vertices.Size; ++i) {
            if (i >= draggedRowFirst && i < draggedRowEnd) continue;
            ImU32& colour = vertices[i].col;
            const ImU32 alpha = (colour & IM_COL32_A_MASK) >> IM_COL32_A_SHIFT;
            colour = (colour & ~IM_COL32_A_MASK) |
                (static_cast<ImU32>(alpha * 0.25f) << IM_COL32_A_SHIFT);
        }
    }

    ImGui::End();
}

}  // namespace pom2

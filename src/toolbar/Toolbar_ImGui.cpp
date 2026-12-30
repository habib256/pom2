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

#include "Toolbar_ImGui.h"
#include "SlowMotion.h"

#include <cmath>

#include "IconsFontAwesome6.h"
#include "Pom2Theme.h"
#include "imgui.h"
// BeginViewportSideBar is declared in imgui_internal.h (it is what
// BeginMainMenuBar itself is built on). We use it so the toolbar reserves its
// height in the viewport work area — see the comment in render(). MainWindow
// already depends on imgui_internal.h for the same family of helpers.
#include "imgui_internal.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace pom2 {

namespace {

// Convenience: icon + text fallback in one place. When `fa-solid-900.ttf`
// failed to load the icon glyph renders as `?`; the tooltip carries the
// long label either way.
//
// `tint` colours the GLYPH, not the button face. A row of fully coloured
// buttons reads as decoration; a neutral face with a coloured icon reads as
// meaning — and it's what lets power-off (destructive) stop looking exactly
// like single-step (harmless), which was the toolbar's core legibility
// problem. 0 = inherit the normal text colour.
struct Btn {
    const char* icon;
    const char* id;
    const char* tip;
    ImU32       tint = 0;
};

bool iconButton(const Btn& b, bool enabled = true) {
    ImGui::BeginDisabled(!enabled);
    if (b.tint) ImGui::PushStyleColor(ImGuiCol_Text,
                                      ImGui::ColorConvertU32ToFloat4(b.tint));
    char label[64];
    std::snprintf(label, sizeof(label), "%s##%s", b.icon, b.id);
    const bool clicked = ImGui::Button(label);
    if (b.tint) ImGui::PopStyleColor();
    ImGui::EndDisabled();
    // AllowWhenDisabled: a greyed-out button is exactly when the user needs
    // the tooltip that says WHY, and plain IsItemHovered() never reports a
    // disabled item.
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && b.tip)
        ImGui::SetTooltip("%s", b.tip);
    return clicked;
}

// Width for a combo that must never clip its widest entry. The old toolbar
// hardcoded pixel widths (86 / 90 / 110), which broke the moment the theme
// grew FramePadding — "//e PAL" clipped to "//e PA" — and would break again
// at any UI zoom. Measuring the widest label plus the frame chrome makes the
// control self-sizing at every scale.
float comboWidth(const char* widest) {
    return ImGui::CalcTextSize(widest).x
         + ImGui::GetStyle().FramePadding.x * 2.0f
         + ImGui::GetFrameHeight();          // the dropdown arrow button
}

// A toolbar toggle that is currently ON: accent-tinted face + accent glyph,
// so "this mode is active" is legible without hovering for the tooltip.
struct ToggleStyle {
    bool pushed = false;
    void begin(bool on) {
        if (!on) return;
        ImGui::PushStyleColor(ImGuiCol_Button,
            ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
        pushed = true;
    }
    void end() { if (pushed) { ImGui::PopStyleColor(); pushed = false; } }
};

const char* profileShortLabel(SystemProfile p) {
    switch (p) {
        case SystemProfile::AppleII:             return "][";
        case SystemProfile::AppleIIPlus:         return "][+";
        case SystemProfile::AppleIIeUnenhanced:  return "//e-U";
        case SystemProfile::AppleIIe:            return "//e";
        case SystemProfile::AppleIIc:            return "//c";
        case SystemProfile::AppleIIcPlus:        return "//c+";
        case SystemProfile::AppleIIePAL:         return "//e PAL";
        case SystemProfile::AppleIIcPAL:         return "//c PAL";
        case SystemProfile::AppleIIeUnenhancedPAL: return "//e-U PAL";
    }
    return "??";
}

// Compact label shown inside the toolbar combo when collapsed. Full
// names live in the dropdown rows (e.g. "//e — French Unenhanced (no MouseText)")
// but those wouldn't fit in the toolbar's ~110 px width.
const char* shortLocaleLabel(CharRomLocale l) {
    switch (l) {
        case CharRomLocale::ProfileDefault:                   return "Default";
        case CharRomLocale::AppleIIClassic:                   return "Classic";
        case CharRomLocale::VidexLowerCase:                   return "Videx LC";
        case CharRomLocale::AppleIIeUS_Enhanced:              return "US";
        case CharRomLocale::AppleIIeUS_Unenhanced:            return "US-U";
        case CharRomLocale::AppleIIeFrench:                   return "FR";
        case CharRomLocale::AppleIIeFrenchCanadian:           return "FR-CA";
        case CharRomLocale::AppleIIeFrenchCanadianUnenhanced: return "FR-CA-U";
        case CharRomLocale::AppleIIeUK_Enhanced:              return "UK";
        case CharRomLocale::AppleIIeUK_Unenhanced:            return "UK-U";
        case CharRomLocale::AppleIIeGerman:                   return "DE";
        case CharRomLocale::AppleIIeGermanImproved:           return "DE+";
        case CharRomLocale::AppleIIeGermanEnhanced:           return "DE-E";
        case CharRomLocale::AppleIIeFrench8k_FR:              return "FR-8K";
        case CharRomLocale::AppleIIeFrench8k_US:              return "US-8K";
        case CharRomLocale::AppleIIeFrenchTouchBlock:        return "FT-Blk";
        case CharRomLocale::AppleIIeUS_MouseTextIIgs:        return "US-GS";
        case CharRomLocale::AppleIIeReActive:                return "ReAct";
    }
    return "?";
}

} // anon namespace

Toolbar_ImGui::Result Toolbar_ImGui::render(const Snapshot& snap)
{
    Result r;

    // A viewport side bar rather than a hand-positioned window (changed when
    // docking landed). Two reasons: `BeginViewportSideBar` *reserves* its
    // height in the viewport work area, so the DockSpace below it — and any
    // window that positions from `WorkPos` — automatically starts underneath;
    // and the reservation follows the bar's real height, so a UI zoom that
    // makes the toolbar taller no longer lets the dockspace slide under it.
    //
    // The height has to be computed rather than measured: side bars take
    // their axis size up front. One frame of content = frame height + the
    // window padding we push below.
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float barPadY  = 4.0f;
    const float barHeight = ImGui::GetFrameHeight() + barPadY * 2.0f;
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoScrollbar    |
        ImGuiWindowFlags_NoSavedSettings|
        ImGuiWindowFlags_NoDocking      |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, barPadY));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,   ImVec2(4.0f, 4.0f));
    if (!ImGui::BeginViewportSideBar("##POM2_Toolbar", vp, ImGuiDir_Up,
                                     barHeight, flags)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        return r;
    }

    const Palette& pal = palette();
    const VideoTiming& vt = pom2VideoTiming(snap.videoStandard);
    const auto clockLabel = clock_.sample(snap.activeProfile, snap.accelerator,
                                          snap.machineCpuHz, vt.cpuClockHz, snap.timeSeconds);

    // ── Profile selector ─────────────────────────────────────────────
    // Short-label combo. Switching = full cold reset under the hood
    // (the host calls `applyProfile()`), so the user picks rarely.
    char profileBuf[16];
    std::snprintf(profileBuf, sizeof(profileBuf),
                  ICON_FA_COMPUTER " %s", profileShortLabel(snap.activeProfile));
    ImGui::SetNextItemWidth(comboWidth(ICON_FA_COMPUTER " //e-U PAL"));
    if (ImGui::BeginCombo("##POM2ToolbarProfile", profileBuf)) {
        for (SystemProfile p : pom2::allProfiles()) {
            // std::string, not a fixed char[32]: five of the nine profile
            // display names are longer than that ("Apple //e Enhanced PAL
            // (50 Hz)" alone is 31 chars before the short label and the
            // parentheses), so the rows were truncated mid-word — and two
            // of them truncated to the SAME text.
            const std::string rowBuf =
                std::string(profileShortLabel(p)) + "  (" +
                std::string(pom2::profileConfig(p).displayName) + ")";
            if (ImGui::Selectable(rowBuf.c_str(), snap.activeProfile == p)) {
                r.setProfileRequested = true;
                r.setProfile          = p;
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("System profile (cold-reset switch)");

    verticalRule();

    // ── Char ROM (locale) selector ───────────────────────────────────
    // Hot swap: changing the locale calls Memory::loadCharRom(path)
    // immediately — no profile-switch / cold-reset. Apple2Display
    // re-reads `mem.charRom()` on every frame so the new glyph table
    // shows up at the next refresh. The dropdown filters entries by
    // active profile so a II+ user doesn't see a German //e font
    // (which would render as garbage on a 2 KB-expecting profile).
    {
        const CharRomEntry& active = charRomEntry(snap.charRomLocale);
        char buf[40];
        std::snprintf(buf, sizeof(buf), ICON_FA_FONT " %s",
                      snap.charRomLocale == CharRomLocale::ProfileDefault
                          ? "Default"
                          : shortLocaleLabel(snap.charRomLocale));
        ImGui::SetNextItemWidth(comboWidth(ICON_FA_FONT " FR-CA-U"));
        if (ImGui::BeginCombo("##POM2ToolbarCharRom", buf)) {
            for (const auto& e : charRomCatalog()) {
                if (!charRomFitsProfile(e, snap.activeProfile)) continue;
                if (ImGui::Selectable(e.displayName,
                                      snap.charRomLocale == e.locale)) {
                    r.setCharRomRequested = true;
                    r.setCharRomLocale    = e.locale;
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) {
            const char* path = active.path[0] ? active.path
                                              : "(profile probe order)";
            ImGui::SetTooltip("Character-generator ROM\n%s\n→ %s",
                              active.displayName, path);
        }
    }

    // Center the CPU controls as one group. Use the same widths ImGui uses
    // for these icon buttons and the speed combo, so changing the UI scale
    // or font keeps the group centered in the toolbar.
    const auto buttonWidth = [](const char* icon) {
        return ImGui::CalcTextSize(icon).x +
               2.0f * ImGui::GetStyle().FramePadding.x;
    };
    const float cpuWidth = buttonWidth(ICON_FA_POWER_OFF)
                         + buttonWidth(ICON_FA_ROTATE_LEFT)
                         + buttonWidth(ICON_FA_ARROWS_ROTATE)
                         + buttonWidth(ICON_FA_BACKWARD_FAST)
                         + buttonWidth(snap.isRunning ? ICON_FA_CIRCLE_PAUSE
                                                      : ICON_FA_CIRCLE_PLAY)
                         + buttonWidth(ICON_FA_FORWARD_STEP)
                         + comboWidth(ICON_FA_BOLT " MAX")
                         + buttonWidth(ICON_FA_VOLUME_HIGH)      // Sound, after the speed
                         + 7.0f * ImGui::GetStyle().ItemSpacing.x
                         + (snap.restartShown
                                ? buttonWidth(ICON_FA_HAMMER) + ImGui::GetStyle().ItemSpacing.x : 0.0f)
                         // The machine-clock label, when it is drawn: the
                         // group stays centred with it (its widest form).
                         + (clockLabel.visible
                                ? ImGui::CalcTextSize(ICON_FA_BOLT " 16.60 MHz").x + ImGui::GetStyle().ItemSpacing.x
                                : 0.0f);
    const float contentCenter = (ImGui::GetWindowContentRegionMin().x +
                                 ImGui::GetWindowContentRegionMax().x) * 0.5f;
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),
                                  contentCenter - cpuWidth * 0.5f));

    // ── Power and resets ─────────────────────────────────────────────
    // Restart sits left of the power-cycle: both wipe RAM and boot, but it
    // takes the new disk images and moves the breakpoints with their labels.
    if (snap.restartShown) {
        if (iconButton({ ICON_FA_HAMMER, "Restart",
                         "Restart on the last build: rebuilt disks and symbol files are\n"
                         "read again, breakpoints follow their labels. With symbols loaded,\n"
                         "breakpoints without a label are removed.", pal.danger })) {
            r.requestRestart = true;
        }
        ImGui::SameLine();
    }
    // Power-cycle wipes RAM, so its icon keeps the danger colour.
    if (iconButton({ ICON_FA_POWER_OFF,    "ColdBoot",
                     "Power-cycle (wipe RAM + cold boot)", pal.danger })) {
        r.requestColdBoot = true;
    }
    ImGui::SameLine();

    // ── Resets ───────────────────────────────────────────────────────
    // Soft = Ctrl-Reset (RAM and, on a ][+, the display survive); hard also
    // wipes the CPU registers and, on a //e-class machine, the MMU.
    if (iconButton({ ICON_FA_ROTATE_LEFT,  "SoftReset",
                     "Reset (Ctrl-Reset / F11)" })) {
        r.requestSoftReset = true;
    }
    ImGui::SameLine();
    if (iconButton({ ICON_FA_ARROWS_ROTATE, "HardReset",
                     "Hard reset (F12) — also clears CPU registers" })) {
        r.requestHardReset = true;
    }
    ImGui::SameLine();

    // ── Run group ─────────────────────────────────────────────────────
    // Rewind sits on the opposite side of Pause from Step: hold it to replay
    // backwards (same gesture as F6 / the Machine ▸ Rewind bar). Enabled only
    // when there's recorded history; iconButton can't report "held", so it's
    // drawn inline to read IsItemActive().
    {
        const bool canRewind = snap.rewindEnabled && snap.rewindHasFrames;
        ImGui::BeginDisabled(!canRewind);
        char lbl[64];
        std::snprintf(lbl, sizeof(lbl), "%s##RewindHold", ICON_FA_BACKWARD_FAST);
        ImGui::Button(lbl);
        if (ImGui::IsItemActive()) r.requestRewindHeld = true;
        ImGui::EndDisabled();
        // The interesting half of this tooltip is the disabled one ("turn on
        // recording"), which is the half IsItemHovered() could never show.
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", canRewind
                ? "Hold to rewind (live) — also F6, or Machine \xe2\x96\xb8 Rewind"
                : "Rewind: turn on recording in Machine \xe2\x96\xb8 Rewind");
        ImGui::SameLine();
    }

    // Running → amber pause glyph ("click to stop"); paused → green play
    // glyph ("click to go"). The colour tracks the ACTION, matching every
    // media transport the user already knows.
    const char* runIcon = snap.isRunning
        ? ICON_FA_CIRCLE_PAUSE : ICON_FA_CIRCLE_PLAY;
    const char* runTip  = snap.isRunning
        ? "Pause at the next instruction boundary (F3)"
        : "Resume from the current PC (F3)";
    if (iconButton({ runIcon, "PauseToggle", runTip,
                     snap.isRunning ? pal.warn : pal.ok })) {
        r.requestPauseToggle = true;
    }
    ImGui::SameLine();
    if (iconButton({ ICON_FA_FORWARD_STEP, "Step",
                     "Single-instruction step (only useful when paused)" },
                   !snap.isRunning)) {
        r.requestStep = true;
    }

    ImGui::SameLine();

    // ── Speed selector ───────────────────────────────────────────────
    // Combo: 1× / 2× / 4× / 8× / MAX. The current speed sticks to whichever
    // bucket the cyclesPerFrame value rounds into; off-bucket values
    // (the user typed a custom speed) read as
    // "custom" with no checkmark. The buckets follow the active video
    // standard (1× = one video frame: 17030 NTSC, 20280 PAL) so "1×" is real
    // time on both; 2×, 4× and 8× pace the WHOLE machine (HostPacing.h).
    // 1× is the profile's stock budget. Every profile's is the stock clock
    // now — the //c Plus's 4 MHz is its built-in accelerator (a ZipChip the
    // ROM drives, Esc at reset for 1 MHz), which multiplies on top of this
    // like a //e's Zip Chip does; until 2026-10-21 it was a 68180 budget and
    // "1×" meant 4.09 MHz on that machine only.
    const int kSpeed1x  = pom2::profileConfig(snap.activeProfile).defaultCyclesPerFrame;
    const int kSpeed2x  = kSpeed1x * 2;
    const int kSpeed4x  = kSpeed1x * 4;
    const int kSpeed8x  = kSpeed1x * 8;
    static constexpr int kSpeedMax = 1'000'000;
    const char* speedLabel = "Speed";
    if      (snap.cyclesPerFrame == kSpeed1x)  speedLabel = ICON_FA_GAUGE_SIMPLE " 1×";
    else if (snap.cyclesPerFrame == kSpeed2x)  speedLabel = ICON_FA_GAUGE      " 2×";
    else if (snap.cyclesPerFrame == kSpeed4x)  speedLabel = ICON_FA_GAUGE_HIGH " 4×";
    else if (snap.cyclesPerFrame == kSpeed8x)  speedLabel = ICON_FA_GAUGE_HIGH " 8×";
    else if (snap.cyclesPerFrame == kSpeedMax) speedLabel = ICON_FA_BOLT       " MAX";
    else                                        speedLabel = ICON_FA_GAUGE      " …";
    char slowLabel[32];
    for (const pom2::SlowSpeed& slow : pom2::kSlowSpeeds)
        if (snap.cyclesPerFrame == pom2::slowSpeedBudget(kSpeed1x, slow.factor)) {
            std::snprintf(slowLabel, sizeof slowLabel, ICON_FA_HOURGLASS_HALF " %s", slow.label);
            speedLabel = slowLabel;
        }
    // Widest collapsed label is the icon + "MAX".
    ImGui::SetNextItemWidth(comboWidth(ICON_FA_HOURGLASS_HALF " 0.25 %"));
    if (ImGui::BeginCombo("##POM2ToolbarSpeed", speedLabel)) {
        char lbl[64];
        // Host pacing, not a CPU frequency (an accelerator's unit): the
        // whole machine runs k times faster in the host's time.
        if (ImGui::Selectable(ICON_FA_GAUGE_SIMPLE " 1× real time", snap.cyclesPerFrame == kSpeed1x))
            r.setCyclesPerFrame = kSpeed1x;
        if (ImGui::Selectable(ICON_FA_GAUGE " 2× whole machine", snap.cyclesPerFrame == kSpeed2x))
            r.setCyclesPerFrame = kSpeed2x;
        if (ImGui::Selectable(ICON_FA_GAUGE_HIGH " 4× whole machine", snap.cyclesPerFrame == kSpeed4x))
            r.setCyclesPerFrame = kSpeed4x;
        if (ImGui::Selectable(ICON_FA_GAUGE_HIGH " 8× whole machine", snap.cyclesPerFrame == kSpeed8x))
            r.setCyclesPerFrame = kSpeed8x;
        if (ImGui::Selectable(ICON_FA_BOLT       " MAX (uncapped, no sound)",
                              snap.cyclesPerFrame == kSpeedMax))
            r.setCyclesPerFrame = kSpeedMax;
        // Slow motion, to watch an effect being drawn (SlowMotion.h).
        ImGui::Separator();
        for (const pom2::SlowSpeed& slow : pom2::kSlowSpeeds) {
            const int budget = pom2::slowSpeedBudget(kSpeed1x, slow.factor);
            std::snprintf(lbl, sizeof lbl, ICON_FA_HOURGLASS_HALF " %s", slow.label);
            if (ImGui::Selectable(lbl, snap.cyclesPerFrame == budget))
                r.setCyclesPerFrame = budget;
        }
        ImGui::EndCombo();
    }
    // Before the clock label: SetTooltip overrides the previous one, and the
    // "last item" below would be the label (bug hunt 2026-11-25).
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Speed of the whole machine — CPU, cards, drives, printer and sound\n"
                          "together; the program cannot tell. An accelerator (Zip Chip,\n"
                          "FASTChip, TransWarp) is the other thing: the 6502 alone.\n"
                          "MAX runs as fast as this computer can, without sound.\n"
                          "F4 switches between 1× and the last non-normal speed.");
    // The machine's own clock, when it is not the stock one or the machine
    // has an accelerator on board: "1×" is the pacing, and a //c Plus at "1×"
    // runs at 4 MHz. Without this the Esc-at-reset switch to 1 MHz was
    // invisible (a //c Plus user reported "still too fast", 2026-10-20).
    {
        const double stockHz = vt.cpuClockHz;
        const bool plus = snap.activeProfile == SystemProfile::AppleIIcPlus;
        if (clockLabel.visible) {
            ImGui::SameLine();
            const bool fast = clockLabel.hz > stockHz * 1.02;
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(fast ? ImVec4(1.0f, 0.78f, 0.35f, 1.0f) : ImVec4(0.65f, 0.85f, 1.0f, 1.0f),
                               fast ? ICON_FA_BOLT " %.2f MHz" : ICON_FA_GAUGE_SIMPLE " %.2f MHz",
                               clockLabel.hz / 1e6);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(plus
                    ? "The //c Plus runs at 4 MHz with its built-in accelerator.\n"
                      "Hold Esc while pressing Reset (F11 or F12) to run at 1 MHz,\n"
                      "as on the real machine; reset without Esc for 4 MHz again.\n"
                      "It also slows to 1 MHz while it reads a disk."
                    : "An accelerator sets the machine's clock.\n"
                      "The speed menu paces the emulation on top of it.");
        }
    }

    ImGui::SameLine();
    // Sound, right after the emulation speed (owner, 2026-11-29: the two
    // controls one reaches for while the machine runs; it sat at the far end
    // of the tooling group before). The whole bus at once — the same switch as the mixer's Master
    // mute, so the two always agree. Lit while muted, like the other
    // toggles: the unusual state is the one that shows.
    {
        ToggleStyle t;
        t.begin(snap.audioMuted);
        if (iconButton({ snap.audioMuted ? ICON_FA_VOLUME_XMARK : ICON_FA_VOLUME_HIGH, "Sound",
                         snap.audioMuted ? "Sound is off - click to turn it on"
                                         : "Sound is on - click to mute everything",
                         snap.audioMuted ? pal.accent : 0 })) {
            r.requestMuteToggle = true;
        }
        t.end();
    }

    verticalRule();

    // ── Display color / monochrome toggle ────────────────────────────
    // One-click flip between color and B&W phosphor. The host remembers
    // the specific submode on each side (e.g. Mono Green ↔ Color 4-bit).
    // Tinted active when a mono mode is showing.
    {
        ToggleStyle t;
        t.begin(snap.displayIsMono);
        if (iconButton({ ICON_FA_CIRCLE_HALF_STROKE, "MonoColorToggle",
                         snap.displayIsMono
                             ? "Monochrome — click for color (Paint Editor too)"
                             : "Color — click for black & white (Paint Editor too)",
                         snap.displayIsMono ? pal.accent : 0 })) {
            r.requestMonoColorToggle = true;
        }
        t.end();
    }

    verticalRule();

    // ── Tooling ──────────────────────────────────────────────────────
    if (iconButton({ ICON_FA_CAMERA,       "Screenshot",
                     "Save PNG screenshot in the user-data screenshots folder  (F9)" })) {
        r.requestScreenshot = true;
    }
    ImGui::SameLine();
    // Full screen = kiosk. Deliberately NOT a ToggleStyle button: the
    // toolbar is never drawn in kiosk (renderFrame early-outs before the
    // menu bar), so an "on" state is unreachable here and painting one
    // would be a lie. ICON_FA_EXPAND matches the View menu item, which is
    // the same action under a different name.
    if (iconButton({ ICON_FA_EXPAND, "Kiosk",
                     "Full screen (kiosk) — no UI chrome  (Ctrl+Alt+F)" })) {
        r.requestKioskToggle = true;
    }
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::GetFrameHeight());
    if (iconButton({ ICON_FA_CIRCLE_INFO, "About",
                     "About POM2" })) {
        r.requestAbout = true;
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
    return r;
}

} // namespace pom2

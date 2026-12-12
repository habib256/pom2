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

// MainWindow_SettingsPanels — the ImGui bodies for the settings/input panels:
// No-Slot Clock, the 3D voxel view settings, the joystick/paddle panel and
// the mouse inspector (the CRT panel: MainWindow_CrtPanel.cpp). Moved out of MainWindow.cpp
// verbatim; none touch the anonymous-namespace helpers that keep the storage
// panels there. See the file-size ratchet.

#include "MainWindow.h"
#include "EmulationController.h"

#include "JoystickInput.h"
#include "JoystickPanel_ImGui.h"
#include "Logger.h"
#include "Voxel3DRenderer.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "MouseCoordinator.h"
#include "NoSlotClock.h"
#include "Settings.h"

#include "IconsFontAwesome6.h"
#include "imgui.h"

#include <algorithm>
#include <cstdio>

void MainWindow::renderNoSlotClockPanelWindow()
{
    if (!show(pom2::PanelId::NoSlotClock)) return;

    ImGui::SetNextWindowSize(ImVec2(420, 200), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("No-Slot Clock (Dallas DS1216E)###nsclockPanel",
                      &show(pom2::PanelId::NoSlotClock))) {
        ImGui::End();
        return;
    }

    pom2::NoSlotClock& nsc = controller->noSlotClock();
    bool enabled = nsc.isEnabled();
    if (ImGui::Checkbox("Enabled", &enabled)) {
        auto st = controller->lockState();       // the CPU thread reads both
        controller->noteWiringChangedLocked();   // a recording cannot keep it
        nsc.setEnabled(enabled);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Dallas DS1216E SmartWatch — virtual chip under a ROM.\n"
            "Motherboard placement (AppleWin parity):\n"
            "  II / II+   : under Monitor ROM at $F800-$FFFF\n"
            "  //e / //c  : under $C300 + $C800 internal ROM\n"
            "The ProDOS NSC drivers (NS.CLOCK.SYSTEM) scan the slot\n"
            "ROMs $C300..$C700, then $C800 — never the Monitor ROM —\n"
            "so on a II+ the chip must also sit under a card's ROM.\n"
            "Drivers walk the 64-bit key 0x5CA33AC55CA33AC5 (A0 = next\n"
            "bit), then read 64 clock bits on D0 via A2=1 reads.");
    }
    {
        // Which slot card's ROM the chip also sits under. 0 = none.
        static const char* kSocket[] = {
            "motherboard ROM only", "slot 1 card ROM", "slot 2 card ROM",
            "slot 3 card ROM", "slot 4 card ROM", "slot 5 card ROM",
            "slot 6 card ROM", "slot 7 card ROM" };
        int socket = nsc.slot() < 0 ? 0 : nsc.slot();
        if (ImGui::Combo("Also under", &socket, kSocket, 8)) {
            auto st = controller->lockState();
            controller->noteWiringChangedLocked();
            nsc.setSlot(socket == 0 ? -1 : socket);
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(
                "A real SmartWatch went into a peripheral card's ROM socket\n"
                "(Grappler+, Videoterm, Super Serial). Only answers while a\n"
                "card is plugged in that slot. Needed on a II/II+ for ProDOS\n"
                "to see a clock; harmless elsewhere.");
        }
    }

    ImGui::Separator();
    const auto phase = nsc.phase();
    const char* phaseName = (phase == pom2::NoSlotClock::Phase::Idle)
        ? "idle (pass-through)"
        : (phase == pom2::NoSlotClock::Phase::MatchingKey)
            ? "matching magic key"
            : "reading clock register";
    ImGui::Text("Phase: %s", phaseName);
    ImGui::Text("Key bits matched : %d / 64", nsc.keyBitsMatched());
    ImGui::Text("Clock bits read  : %d / 64", nsc.clockBitsRead());

    ImGui::Separator();
    ImGui::TextWrapped(
        "ProDOS 8 has no built-in No-Slot Clock support at any version: "
        "run a driver such as NS.CLOCK.SYSTEM (a2stuff prodos-drivers). "
        "Place a ThunderClock card in a slot instead for software that "
        "expects one.");

    ImGui::End();
}

// ─── 3D voxel view settings (MicroM8 "Voxel Cube") ───────────────────────
//
// Live sliders for the geometry knobs the Voxel3DRenderer exposes: cube
// thickness, the per-colour forward "pop", footprint fill, supersample
// (anti-alias) factor and the ambient floor. The grid resolution is NOT a
// knob — it always tracks the live display (one voxel per Apple II pixel).
// Values persist under the `voxel_*` keys; they bind straight to `voxel3d_`
// (owned up-front at settings-load, so the panel works before the view is on).
void MainWindow::renderVoxelSettingsWindow()
{
    if (!show(pom2::PanelId::VoxelSettings)) return;
    if (!voxel3d_) voxel3d_ = std::make_unique<pom2::Voxel3DRenderer>();

    ImGui::SetNextWindowSize(ImVec2(360, 300), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("3D Voxel View", &show(pom2::PanelId::VoxelSettings))) {
        ImGui::End();
        return;
    }

    // Quick enable toggle, mirroring the View-menu item so the panel is usable
    // stand-alone. Greys out the knobs while the 3D view is off.
    ImGui::Checkbox("Enable 3D voxel view", &show(pom2::PanelId::Voxel));
    ImGui::SameLine();
    ImGui::TextDisabled("(left-drag orbit · middle-drag pan · wheel zoom)");
    ImGui::Separator();

    ImGui::BeginDisabled(!show(pom2::PanelId::Voxel));

    pom2::Voxel3DRenderer& v = *voxel3d_;
    ImGui::SliderFloat("Voxel depth",  &v.voxelDepth, 0.0f, 12.0f, "%.1f cells", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Uniform Z-thickness of every cube (in pixel units).");
    ImGui::SliderFloat("Colour pop",   &v.colorShift, 0.0f, 24.0f, "%.1f cells", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("MicroM8 'Z-axis 3D offset': brighter pixels push\n"
                          "toward the viewer for pin-art relief. 0 = flat slab.");
    ImGui::SliderFloat("Cube fill",    &v.cubeFill,   0.2f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Footprint as a fraction of the cell. 1.0 = contiguous\n"
                          "(no gap grid — best against moiré); lower = visible gaps.");
    ImGui::SliderInt  ("Anti-alias",   &v.superSample, 1, 4, "%dx supersample", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("FBO render scale, minify-downsampled. Higher = smoother\n"
                          "edges (kills moiré) but more GPU. 1 = off.");
    ImGui::SliderFloat("Ambient",      &v.ambient,    0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Lighting floor so no cube face goes pure black.");

    ImGui::Checkbox("Mono", &v.mono);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("MicroM8 'Voxel Cube Mono' — grey output, relief kept.");
    ImGui::SameLine();
    ImGui::Checkbox("Per-colour depth", &v.perColorDepth);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Snap each pixel to the nearest lo-res palette colour and\n"
                          "drive 'Colour pop' from that — discrete, blocky relief\n"
                          "(MicroM8 per-index Z) instead of the smooth luminance field.");

    ImGui::Separator();
    if (ImGui::Button("Reset view")) {
        voxelCam_ = pom2::OrbitCamera{};
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset settings")) {
        pom2::Voxel3DRenderer def;
        v.voxelDepth    = def.voxelDepth;
        v.colorShift    = def.colorShift;
        v.cubeFill      = def.cubeFill;
        v.superSample   = def.superSample;
        v.ambient       = def.ambient;
        v.mono          = def.mono;
        v.perColorDepth = def.perColorDepth;
    }

    ImGui::EndDisabled();
    ImGui::End();
}

// The CRT Settings panel lives in MainWindow_CrtPanel.cpp, with the per-monitor
// presets it edits.

void MainWindow::renderJoystickPanelWindow()
{
    if (!show(pom2::PanelId::Joystick)) return;

    pom2::JoystickPanel_ImGui::Snapshot snap;
    {
        auto st = controller->lockState();
        snap.joyportMode = st.memory().joyportMode();
        snap.joyportAvailable = !st.memory().isIIcClass();
        snap.gamePortConnected = st.memory().gamePortConnected();
    }
    for (int h = 0; h < JoystickInput::kHostCount; ++h) {
        const auto& d = joystick->deviceState(h);
        if (!d.present) continue;
        pom2::JoystickPanel_ImGui::HostDevice hd;
        hd.index   = h;
        hd.name    = d.name;
        hd.axis    = d.axis;
        hd.trigger = d.trigger;
        hd.raw     = d.raw;
        hd.rawCount = d.rawCount;
        hd.buttons = d.buttons;
        snap.hosts.push_back(std::move(hd));
    }
    const auto& cf = joystick->binding();
    snap.mode = cf.mode;
    snap.velocitySpeed = cf.velocitySpeed;
    snap.automaticHost = joystick->hostPreference() == JoystickInput::kAutomaticHost;
    snap.keyboard = cf.keyboard;
    snap.secondHost = cf.secondHost;
    snap.secondResolvedHost = joystick->secondHostIndex();
    snap.secondSource = cf.secondSource;
    snap.hostIdx    = cf.hostIdx;
    snap.deadzone   = cf.deadzone;
    snap.invert     = cf.invert;
    snap.squareGate = cf.squareGate;
    snap.source     = cf.source;
    for (int i = 0; i < 4; ++i) snap.appleIIPaddle[i] = joystick->paddleValue(i);
    for (int i = 0; i < 3; ++i) snap.appleIIButton[i] = joystick->gamePortButton(i);
    if (keyboardJoystick_.active()) {
        for (int i = 0; i < 2; ++i) {
            snap.appleIIPaddle[i] = keyboardJoystick_.paddle(i);
            snap.appleIIButton[i] |= keyboardJoystick_.button(i);
        }
    }
    // Issue #26: the mouse buttons as PB0-PB2, with the verdict the last
    // game-port poll reached (MousePaddleButtons.h).
    {
        const auto map = mousePaddleButtonsMapping();
        snap.mouseButtonsMode = static_cast<int>(mousePaddleButtonsMode());
        snap.mouseButtonsMap  = map.pb;
        const char* why = pom2::mousepaddle::inactiveReason(mousePaddleLastCtx_);
        snap.mouseButtonsStatus = why ? why : "";
        snap.mouseMiddleInert = !pom2::mousepaddle::usable(mousePaddleLastCtx_,
                                                           pom2::mousepaddle::kMiddle);
        for (int i = 0; i < 3; ++i)
            snap.appleIIButton[i] |= mousePaddleTracker_.held(map.pb[i]);
    }

    auto result = joystickPanel->render("Joystick", show(pom2::PanelId::Joystick), snap);
    if (result.mouseButtonsChanged) {
        setMousePaddleButtonsMode(static_cast<pom2::mousepaddle::Mode>(
            std::clamp(result.mouseButtonsMode, 0, 2)));
        for (int i = 0; i < 3; ++i) setMousePaddleButtonMapping(i, result.mouseButtonsMap[i]);
    }
    if (result.centreMask) joystick->centrePaddles(result.centreMask);
    if (result.changed) {
        {
            auto st = controller->lockState();
            if (static_cast<int>(st.memory().joyportMode()) != result.joyportMode)
                controller->noteWiringChangedLocked();   // a recording cannot keep it
            st.memory().setJoyportMode(result.joyportMode);
        }
        auto& bind = joystick->binding();
        if (bind.keyboard != result.keyboard) keyboardJoystick_.setActive(false);
        bind.keyboard = result.keyboard;
        bind.secondHost = result.secondHost;
        bind.secondSource = result.secondSource;
        if (result.hostPicked) {
            if (result.automaticHost) joystick->useAutomaticBinding();
            else {
                bind.hostIdx = result.hostIdx;
                joystick->markBindingExplicit();
            }
        }
        bind.deadzone   = result.deadzone;
        bind.invert     = result.invert;
        bind.squareGate = result.squareGate;
        bind.source     = result.source;
        bind.mode = result.mode;
        bind.velocitySpeed = result.velocitySpeed;
        // The whole binding persists, not just the square gate: deadzone,
        // invert and the chosen pad were re-derived from defaults on every
        // launch, so a user with drift dialled out got it back each session.
        if (settings) {
            settings->setInt("joystick_joyport", result.joyportMode);
            settings->setBool ("joystick_keyboard", bind.keyboard);
            settings->setInt("joystick_second_host", bind.secondHost);
            for (int i = 0; i < 2; ++i)
                settings->setInt("joystick_second_source_" + std::to_string(i), bind.secondSource[i]);
            settings->setBool ("joystick_square_gate", bind.squareGate);
            settings->setInt  ("joystick_host", joystick->hostPreference());
            settings->setFloat("joystick_deadzone",    bind.deadzone);
            settings->setBool ("joystick_invert_x",    bind.invert[0]);
            settings->setBool ("joystick_invert_y",    bind.invert[1]);
            settings->setBool ("joystick_invert_right_x", bind.invert[2]);
            settings->setBool ("joystick_invert_right_y", bind.invert[3]);
            for (int i = 0; i < 4; ++i) {
                settings->setInt("joystick_source_pdl" + std::to_string(i),
                                 bind.source[i]);
                settings->setInt("joystick_mode_pdl" + std::to_string(i), bind.mode[i]);
                settings->setFloat("joystick_speed_pdl" + std::to_string(i), bind.velocitySpeed[i]);
            }
        }
    }
}

// Machine ▸ Mouse buttons = fire buttons (issue #26). The Joystick panel
// carries the same controls; both write through the same setters.
void MainWindow::renderMousePaddleButtonsMenu()
{
    using namespace pom2::mousepaddle;
    if (!ImGui::BeginMenu(ICON_FA_COMPUTER_MOUSE "  Mouse buttons = fire buttons")) {
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "The host mouse buttons press the game-port buttons PB0-PB2\n"
                "($C061-$C063), the paddle / joystick fire buttons.\n"
                "Auto (default): only while no game controller is plugged in.");
        return;
    }
    const Mode cur = mousePaddleButtonsMode();
    if (ImGui::MenuItem("Off", nullptr, cur == Mode::Off)) setMousePaddleButtonsMode(Mode::Off);
    if (ImGui::MenuItem("Auto (no game controller plugged in)", nullptr, cur == Mode::Auto))
        setMousePaddleButtonsMode(Mode::Auto);
    if (ImGui::MenuItem("On (even with a controller)", nullptr, cur == Mode::On))
        setMousePaddleButtonsMode(Mode::On);
    ImGui::Separator();
    const Mapping map = mousePaddleButtonsMapping();
    const bool middleInert = !usable(mousePaddleLastCtx_, kMiddle);
    for (int pb = 0; pb < kPaddleButtons; ++pb) {
        char label[48];
        std::snprintf(label, sizeof(label), "PB%d ($C06%d) = %s###pb%d", pb, pb + 1,
                      buttonKey(map.pb[pb]), pb);
        if (ImGui::BeginMenu(label, cur != Mode::Off)) {
            for (int b = kNone; b < kHostButtons; ++b) {
                char item[48];
                std::snprintf(item, sizeof(item), "%s%s", buttonKey(b),
                              (b == kMiddle && middleInert) ? "  (inert: capture toggle)" : "");
                if (ImGui::MenuItem(item, nullptr, map.pb[pb] == b))
                    setMousePaddleButtonMapping(pb, b);
            }
            ImGui::EndMenu();
        }
    }
    ImGui::Separator();
    if (const char* why = inactiveReason(mousePaddleLastCtx_))
        ImGui::TextDisabled("Inactive now: %s", why);
    else
        ImGui::TextDisabled("Active now");
    ImGui::TextDisabled("A press counts only if it starts on the");
    ImGui::TextDisabled("Apple II screen. Captured pointer, or a");
    ImGui::TextDisabled("program that switched the mouse on: the");
    ImGui::TextDisabled("clicks are the mouse's. Middle = capture");
    ImGui::TextDisabled("toggle while a Mouse Card is plugged.");
    ImGui::EndMenu();
}

// ─── Mouse Inspector ─────────────────────────────────────────────────────
//
// Diagnostic panel for tuning Apple II Mouse Card alignment. Live readout
// of: host cursor (window coords + widget-local + in-widget fraction),
// Apple II Screen widget rect + per-axis logical→host scale, MouseCard's
// 8-bit running counter + sub-pixel accumulator, AppleWin HLE firmware
// state (clamp window, current iX/iY, MOUSE_READ snapshot, mode/state
// bits, PIA port latches, last command), and the AppleMouse firmware
// screen holes for the active slot. Optional CSV log at ~30 Hz so a
// session of cursor motion can be replayed offline.

void MainWindow::renderMouseInspectorWindow()
{
    if (!show(pom2::PanelId::Mouse)) return;
    ImGui::SetNextWindowPos (ImVec2(40, 80), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(520, 640), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Mouse Inspector", &show(pom2::PanelId::Mouse))) {
        ImGui::End();
        return;
    }

    const float widgetW = screenRectMax.x - screenRectMin.x;
    const float widgetH = screenRectMax.y - screenRectMin.y;
    const double hostLocalX = lastMouseHostX - double(screenRectMin.x);
    const double hostLocalY = lastMouseHostY - double(screenRectMin.y);
    const bool hostInside =
        widgetW > 0.0f && widgetH > 0.0f &&
        lastMouseHostX >= double(screenRectMin.x) &&
        lastMouseHostX <= double(screenRectMax.x) &&
        lastMouseHostY >= double(screenRectMin.y) &&
        lastMouseHostY <= double(screenRectMax.y);
    const double fracX = widgetW > 0.0f ? hostLocalX / double(widgetW) : 0.0;
    const double fracY = widgetH > 0.0f ? hostLocalY / double(widgetH) : 0.0;
    const int dispW = display->width();
    const int dispH = display->height();
    // Apple-cursor pixels per host pixel — what onMouseMove uses to scale
    // host deltas to MCU 8-bit counts. Always derived from the constant
    // kWidth/kHeight (the widget is rendered at that aspect, not at the
    // current display resolution — see the comment in onMouseMove).
    const double sxRatio =
        widgetW > 0.0f ? double(Apple2Display::kWidth)  / double(widgetW) : 0.0;
    const double syRatio =
        widgetH > 0.0f ? double(Apple2Display::kHeight) / double(widgetH) : 0.0;

    // One immutable snapshot for the whole panel body. It resolves both card
    // implementations AND reads the AppleMouse screen holes inside a single
    // lockState(), where this panel used to hold a card alias across the frame
    // and then take the lock a second time just for the holes.
    const auto mouseInventory = mouseCoordinator_->capture();

    const auto& mouse = mouseInventory;
    const char* model = mouse.appleWinActive() ? "AppleWin HLE" :
        mouse.iicPlugged ? "Apple //c IOU" : mouse.mamePlugged ? "AppleMouse card" : "No mouse card";
    ImGui::TextWrapped("%s · %s · Button %s", model,
                       mouseGrabbed_ ? "Captured" : hostInside ? "Over Apple II screen" : "Outside Apple II screen",
                       mouseButtonHeld ? "down" : "up");

    const auto& hle = mouse.appleWin;
    const auto& iic = mouse.iic;
    const bool knownClamp = mouse.appleWinActive() || (mouse.iicPlugged && iic.clampKnown);
    const int minX = mouse.appleWinActive() ? hle.iMinX : iic.minX;
    const int maxX = mouse.appleWinActive() ? hle.iMaxX : iic.maxX;
    const int minY = mouse.appleWinActive() ? hle.iMinY : iic.minY;
    const int maxY = mouse.appleWinActive() ? hle.iMaxY : iic.maxY;
    const int appleX = mouse.appleWinActive() ? hle.iX : mouse.holes.x();
    const int appleY = mouse.appleWinActive() ? hle.iY : mouse.holes.y();

    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 area(width, std::min(width * 0.62f, ImGui::GetFontSize() * 13.0f));
    const bool canDraw = area.x >= 12 && area.y >= 12;
    const bool withinClamp = knownClamp && maxX > minX && maxY > minY &&
        appleX >= minX && appleX <= maxX && appleY >= minY && appleY <= maxY;
    const bool showHost = canDraw && hostInside && !mouseGrabbed_;
    const bool showApple = canDraw && withinClamp;
    if (canDraw) {
        const ImVec2 top = ImGui::GetCursorScreenPos();
        const ImVec2 bottom(top.x + area.x, top.y + area.y);
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(top, bottom, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f);
        draw->AddRect(top, bottom, ImGui::GetColorU32(ImGuiCol_Border), 4.0f);
        const auto point = [&](double x, double y) {
            return ImVec2(top.x + 6 + float(std::clamp(x, 0.0, 1.0)) * (area.x - 12),
                          top.y + 6 + float(std::clamp(y, 0.0, 1.0)) * (area.y - 12));
        };
        if (showHost)
            draw->AddCircle(point(fracX, fracY), 5.0f, IM_COL32(115, 200, 255, 255), 0, 2.0f);
        if (showApple)
            draw->AddCircleFilled(point((double(appleX) - minX) / (double(maxX) - minX),
                                        (double(appleY) - minY) / (double(maxY) - minY)),
                                  3.5f, IM_COL32(255, 185, 88, 255));
        ImGui::Dummy(area);
    }
    if (showHost || showApple) {
        ImGui::TextWrapped("%s%s%s", showHost ? "Blue ring · Host position" : "",
                           showHost && showApple ? "   " : "",
                           showApple ? "Amber dot · Apple position in clamp range" : "");
    } else if (mouseGrabbed_) {
        ImGui::TextDisabled("Relative input while captured");
    } else if (canDraw && !hostInside) {
        ImGui::TextDisabled("Move the pointer over the Apple II screen");
    }
    ImGui::TextWrapped("Input counters X %u · Y %u", mouseAppleX, mouseAppleY);
    if (mouse.plugged()) ImGui::TextWrapped("%s X %d · Y %d%s",
        mouse.appleWinActive() ? "Apple cursor" : "Firmware coordinates", appleX, appleY,
        mouse.iicPlugged && !iic.settled ? " (awaiting firmware update)" :
        knownClamp && maxX > minX && maxY > minY && !withinClamp ? " (outside clamp range)" : "");

    const bool showDetails = ImGui::TreeNode("Details");
    if (showDetails) {
        // ── Host cursor ────────────────────────────────────────────────────
        if (ImGui::CollapsingHeader("Host cursor")) {
            ImGui::Text("Window coords : (%.1f, %.1f)", lastMouseHostX, lastMouseHostY);
            ImGui::Text("Widget-local  : (%.1f, %.1f)", hostLocalX, hostLocalY);
            ImGui::Text("Fraction      : (%.3f, %.3f)", fracX, fracY);
            ImGui::Text("Button held   : %s", mouseButtonHeld ? "YES" : "no");
            ImGui::TextColored(
                hostInside ? ImVec4(0.4f, 1.0f, 0.4f, 1.0f)
                           : ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                "Inside Apple II Screen widget: %s", hostInside ? "YES" : "no");
            // Captured, "Window coords" above is GLFW's *virtual* unbounded
            // position — it walks past the window edges and the widget-local /
            // fraction rows below it stop meaning anything. Say so rather than
            // letting the numbers read as a bug.
            ImGui::TextColored(
                mouseGrabbed_ ? ImVec4(0.4f, 1.0f, 0.4f, 1.0f)
                              : ImVec4(0.6f, 0.6f, 0.6f, 1.0f),
                "Pointer captured (grab)     : %s",
                mouseGrabbed_ ? "YES — coords above are virtual" : "no");
        }

        // ── Apple II Screen widget rect ───────────────────────────────────
        if (ImGui::CollapsingHeader("Apple II Screen widget")) {
            ImGui::Text("Rect min      : (%.1f, %.1f)", screenRectMin.x, screenRectMin.y);
            ImGui::Text("Rect max      : (%.1f, %.1f)", screenRectMax.x, screenRectMax.y);
            ImGui::Text("Size          : %.1f x %.1f host px", widgetW, widgetH);
            ImGui::Text("Display res   : %d x %d (kWidth=%d kHeight=%d)",
                        dispW, dispH, Apple2Display::kWidth, Apple2Display::kHeight);
            ImGui::Text("Apple px/host : %.4f x %.4f (used by onMouseMove)",
                        sxRatio, syRatio);
        }

        // ── MouseCard 8-bit running counter (MainWindow side) ─────────────
        if (ImGui::CollapsingHeader("MouseCard input (8-bit counter)",
                                    ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Text("Apple counter : (%3u, %3u)  [0x%02X, 0x%02X]",
                        mouseAppleX, mouseAppleY, mouseAppleX, mouseAppleY);
            ImGui::Text("Sub-pixel acc : (%.3f, %.3f)",
                        mouseSubAppleX, mouseSubAppleY);
            const char* cardName =
                mouseInventory.appleWinActive() ? "AppleWin HLE (mouseaw)" :
                mouseInventory.iicPlugged ? "Apple //c IOU (native firmware)" :
                mouseInventory.mamePlugged     ? "MAME-faithful (mouse)" :
                                                 "(no card plugged)";
            ImGui::Text("Active card   : %s", cardName);
        }

        // ── AppleWin HLE card-internal state ──────────────────────────────
        if (mouseInventory.appleWinActive()) {
            if (ImGui::CollapsingHeader("AppleWin HLE — firmware state",
                                        ImGuiTreeNodeFlags_DefaultOpen)) {
                const auto& s = mouseInventory.appleWin;
                ImGui::Text("Clamp X       : [%d .. %d]", s.iMinX, s.iMaxX);
                ImGui::Text("Clamp Y       : [%d .. %d]", s.iMinY, s.iMaxY);
                ImGui::Text("Cursor iX/iY  : (%d, %d)", s.iX, s.iY);
                ImGui::Text("Read   nX/nY  : (%d, %d)  (last MOUSE_READ snap)",
                            s.nX, s.nY);
                ImGui::Text("Buttons curr  : btn0=%d btn1=%d   prev: btn0=%d btn1=%d",
                            s.bBtn0, s.bBtn1, s.bPrevBtn0, s.bPrevBtn1);
                ImGui::Text("MODE  ($00)   : 0x%02X  on=%d intMove=%d intBtn=%d intVBL=%d",
                            s.byMode,
                            (s.byMode & 0x01) ? 1 : 0,
                            (s.byMode & 0x02) ? 1 : 0,
                            (s.byMode & 0x04) ? 1 : 0,
                            (s.byMode & 0x08) ? 1 : 0);
                ImGui::Text("STATE byte    : 0x%02X  curBtn0=%d curBtn1=%d moved=%d",
                            s.byState,
                            (s.byState & 0x80) ? 1 : 0,
                            (s.byState & 0x10) ? 1 : 0,
                            (s.byState & 0x20) ? 1 : 0);
                const char* cmdName = "(unknown)";
                switch (s.lastCmd & 0xF0) {
                    case 0x00: cmdName = "MOUSE_SET";   break;
                    case 0x10: cmdName = "MOUSE_READ";  break;
                    case 0x20: cmdName = "MOUSE_SERV";  break;
                    case 0x30: cmdName = "MOUSE_CLEAR"; break;
                    case 0x40: cmdName = "MOUSE_POS";   break;
                    case 0x50: cmdName = "MOUSE_INIT";  break;
                    case 0x60: cmdName = "MOUSE_CLAMP"; break;
                    case 0x70: cmdName = "MOUSE_HOME";  break;
                    case 0x90: cmdName = "MOUSE_TIME";  break;
                }
                ImGui::Text("Last cmd byte : 0x%02X (%s)  buffPos=%d dataLen=%d",
                            s.lastCmd, cmdName, s.buffPos, s.dataLen);
                ImGui::Text("PIA latches   : A=0x%02X  B=0x%02X", s.by6821A, s.by6821B);
            }
        } else if (mouseInventory.iicPlugged) {
            ImGui::TextWrapped("Native //c IOU mouse: system ROM, edge detection and hardware interrupts.");
        } else if (mouseInventory.mamePlugged) {
            if (ImGui::CollapsingHeader("MAME-faithful — card state",
                                        ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::TextDisabled(
                    "Firmware position lives inside the 68705P3 MCU RAM —");
                ImGui::TextDisabled(
                    "use the screen-hole readout below for the cursor state.");
            }
        }

        // ── AppleMouse firmware screen holes (per Apple II Mouse FAQ) ─────
        if (ImGui::CollapsingHeader("Screen holes (AppleMouse firmware)",
                                    ImGuiTreeNodeFlags_DefaultOpen)) {
            const int activeSlot = mouseInventory.slot > 0 ? mouseInventory.slot : 0;
            if (activeSlot < 1 || activeSlot > 7) {
                ImGui::TextDisabled("(no mouse card plugged)");
            } else {
                const auto& holes = mouseInventory.holes;
                const int holeXlo = holes.xLo, holeXhi = holes.xHi;
                const int holeYlo = holes.yLo, holeYhi = holes.yHi;
                const int holeMode = holes.mode, holeStatus = holes.status;
                const int holeX = holes.x();
                const int holeY = holes.y();
                ImGui::Text("Slot          : %d", activeSlot);
                ImGui::Text("X = $%04X     : %d  (lo $%04X=0x%02X  hi $%04X=0x%02X)",
                            0x0478 + activeSlot, holeX,
                            0x0478 + activeSlot, holeXlo,
                            0x0578 + activeSlot, holeXhi);
                ImGui::Text("Y = $%04X     : %d  (lo $%04X=0x%02X  hi $%04X=0x%02X)",
                            0x04F8 + activeSlot, holeY,
                            0x04F8 + activeSlot, holeYlo,
                            0x05F8 + activeSlot, holeYhi);
                ImGui::Text("Mode  $%04X   : 0x%02X (bit0=mouseOn=%d)",
                            0x07F8 + activeSlot, holeMode, holeMode & 0x01);
                ImGui::Text("Status $%04X  : 0x%02X (bit7=btnDown bit5=moved)",
                            0x0778 + activeSlot, holeStatus);
            }
        }

        // ── CSV logging ───────────────────────────────────────────────────
        ImGui::Separator();
        const bool logging = mouseInspectorLogStream != nullptr;
        if (!logging) {
            if (ImGui::Button("Start logging to CSV")) {
                mouseInspectorLogPath = "mouse_inspector.csv";
                mouseInspectorLogStream =
                    std::make_unique<std::ofstream>(mouseInspectorLogPath);
                if (*mouseInspectorLogStream) {
                    *mouseInspectorLogStream
                        << "t_s,hostX,hostY,inside,widgetMinX,widgetMinY,"
                           "widgetW,widgetH,appleCntX,appleCntY,btn,"
                           "awIX,awIY,awMinX,awMaxX,awMinY,awMaxY,"
                           "awMode,awState,holeX,holeY,holeMode\n";
                    mouseInspectorLastLogTime = 0.0;
                    pom2::log().info("MouseInspector",
                        "Logging to " + mouseInspectorLogPath);
                } else {
                    mouseInspectorLogStream.reset();
                    pom2::log().warn("MouseInspector",
                        "Cannot open " + mouseInspectorLogPath);
                }
            }
        } else {
            if (ImGui::Button("Stop logging")) {
                mouseInspectorLogStream.reset();
                pom2::log().info("MouseInspector",
                    "Stopped logging to " + mouseInspectorLogPath);
            }
            ImGui::SameLine();
            ImGui::TextDisabled("→ %s", mouseInspectorLogPath.c_str());
        }
        ImGui::TextDisabled(
            "CSV row per ~33 ms (panel-driven); flushed after each row.");

        ImGui::TreePop();
    } else if (mouseInspectorLogStream) {
        ImGui::TextDisabled("CSV recording active");
        ImGui::SameLine();
        if (ImGui::SmallButton("Stop")) mouseInspectorLogStream.reset();
    }

    // Rate-limit to ~30 Hz so a 5-minute capture stays small. Use
    // ImGui's frame time (monotonic, decoupled from emulated CPU
    // cycles) — the panel is paced by the UI loop, not the worker.
    if (mouseInspectorLogStream) {
        const double now = ImGui::GetTime();
        if (now - mouseInspectorLastLogTime >= 1.0 / 30.0) {
            mouseInspectorLastLogTime = now;
            const int holeX = mouseInventory.holes.x();
            const int holeY = mouseInventory.holes.y();
            const int holeMode = mouseInventory.holes.mode;
            const auto& s = mouseInventory.appleWin;
            auto& os = *mouseInspectorLogStream;
            os << now << ','
               << lastMouseHostX << ',' << lastMouseHostY << ','
               << (hostInside ? 1 : 0) << ','
               << screenRectMin.x << ',' << screenRectMin.y << ','
               << widgetW << ',' << widgetH << ','
               << int(mouseAppleX) << ',' << int(mouseAppleY) << ','
               << (mouseButtonHeld ? 1 : 0) << ','
               << s.iX << ',' << s.iY << ','
               << s.iMinX << ',' << s.iMaxX << ','
               << s.iMinY << ',' << s.iMaxY << ','
               << int(s.byMode) << ',' << int(s.byState) << ','
               << holeX << ',' << holeY << ',' << holeMode << '\n';
            os.flush();
        }
    }

    ImGui::End();
}

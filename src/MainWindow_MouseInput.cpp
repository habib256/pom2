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

#include "MainWindow.h"
#include "EmulationController.h"
#include "Memory.h"
#include "MouseCoordinator.h"
#include "MouseGrab.h"
#include "MouseSync.h"
#include "FujiNetCard.h"
#include "FujiNetConfigHostClick.h"
#include "Settings.h"
#include "imgui.h"
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdint>
#include <optional>

// ─── Mouse Card input routing ───────────────────────────────────────────

// `MouseGrab.h` stays GLFW-free so a headless test can link it. Prove its
// mirrored tokens still match the real ones here, where <GLFW/glfw3.h> is
// in scope — an upstream renumbering becomes a compile error, not a chord
// that silently stops working.
static_assert(pom2::mousegrab::kKeyG         == GLFW_KEY_G);
static_assert(pom2::mousegrab::kKeyEnter     == GLFW_KEY_ENTER);
static_assert(pom2::mousegrab::kKeyKpEnter   == GLFW_KEY_KP_ENTER);
static_assert(pom2::mousegrab::kModSuper     == GLFW_MOD_SUPER);
static_assert(pom2::mousegrab::kModControl   == GLFW_MOD_CONTROL);
static_assert(pom2::mousegrab::kModAlt       == GLFW_MOD_ALT);
static_assert(pom2::mousegrab::kButtonLeft   == GLFW_MOUSE_BUTTON_LEFT);
static_assert(pom2::mousegrab::kButtonMiddle == GLFW_MOUSE_BUTTON_MIDDLE);

pom2::mousegrab::Context MainWindow::mouseGrabContext() const
{
    pom2::mousegrab::Context c;
    c.cardPlugged = mouseCoordinator_->capture().plugged();
    c.grabbed     = mouseGrabbed_;
    c.voxelView   = show(pom2::PanelId::Voxel);
    // Hover, NOT rect containment. `screenHovered_` is ImGui's own z-order
    // aware verdict, captured next to the screen Image (renderScreenWindow).
    // A raw "is the cursor between screenRectMin and screenRectMax" test
    // cannot see what is drawn on top: an open dropdown, a popup or a panel
    // docked over the screen all sit *inside* that rect, so every click the
    // user aimed at the menu also reached the Mouse Card — and, worse, armed
    // `shouldGrabOnPress` into capturing the pointer behind the menu.
    // The rect itself is still the right tool for the *coordinate* mapping
    // in onMouseMove; it is only wrong as an ownership test.
    c.screenHovered = screenHovered_;
    return c;
}

void MainWindow::setMouseGrab(bool on)
{
    if (on == mouseGrabbed_) return;
    if (on && !kioskMode() && !mouseCoordinator_->capture().plugged()) {
        // In full screen capture also hides the host cursor for keyboard
        // games. In the windowed GUI it needs a Mouse Card to feed.
        tapeStatusMessage = "Mouse capture: no Mouse Card plugged "
                            "(Slot Configuration → mouse / mouseaw)";
        tapeStatusUntil   = lastFrameTime + 4.0;
        return;
    }
    mouseGrabbed_ = on;

    if (window) {
        // GLFW_CURSOR_DISABLED hides the OS cursor AND unbounds it: the
        // reported position keeps accumulating past the window edges, which
        // is exactly the infinite-delta source a relative quadrature mouse
        // wants. GLFW restores the pre-grab cursor position on the way out.
        glfwSetInputMode(window, GLFW_CURSOR,
                         on ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
#ifndef __EMSCRIPTEN__
        // Raw (unaccelerated, unscaled) motion while captured — the desktop's
        // pointer-acceleration curve is tuned for a screen-sized target area,
        // and it makes the guest cursor's speed depend on how fast the user
        // flicks. Only meaningful under GLFW_CURSOR_DISABLED. The browser has
        // no equivalent knob (pointer lock already delivers raw movementX/Y).
        if (glfwRawMouseMotionSupported()) {
            glfwSetInputMode(window, GLFW_RAW_MOUSE_MOTION,
                             on ? GLFW_TRUE : GLFW_FALSE);
        }
#endif
    }

    // Take the mouse away from ImGui for the duration: under a captured
    // pointer io.MousePos tracks the virtual cursor, which would hover and
    // click panels the user cannot see. The GLFW backend already skips its
    // own cursor-shape updates while GLFW_CURSOR_DISABLED is set
    // (imgui_impl_glfw.cpp `ImGui_ImplGlfw_UpdateMouseCursor`), so the two
    // do not fight over the input mode — but a browser grants the lock later,
    // says NORMAL until then, and the backend's cursor update cancelled the
    // request every time: NoMouseCursorChange.
    ImGuiIO& io = ImGui::GetIO();
    constexpr int kAway = ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange;
    if (on) io.ConfigFlags |=  kAway;
    else    io.ConfigFlags &= ~kAway;

    // Both edges warp the reported cursor position (into the virtual space on
    // entry, back to the real one on exit). Re-seed the delta baseline so the
    // first event after the transition doesn't inject that jump as motion,
    // and drop sub-pixel residue accumulated under the other regime.
    mouseInited    = false;
    mouseSubAppleX = 0.0;
    mouseSubAppleY = 0.0;

    // Never leave the guest holding a button it can no longer release.
    if (!on && mouseButtonHeld) {
        mouseButtonHeld = false;
        (void)mouseCoordinator_->routeHost(mouseAppleX, mouseAppleY, false);
    }

    tapeStatusMessage = on
        ? "Mouse captured — Ctrl+Alt+G or middle click to release"
        : "Mouse released";
    tapeStatusUntil     = lastFrameTime + (on ? 4.0 : 2.0);
    // The bar-side "how to get out" hint. 4 s was tuned for a caption
    // painted over the emulated screen, where it had to get out of the way
    // fast; in the status bar it costs only bar width, and the person who
    // needs it is the one still working out where their pointer went. Long
    // enough to notice, read and act on without it becoming furniture.
    mouseGrabHintUntil_ = on ? lastFrameTime + 30.0 : 0.0;
}

void MainWindow::toggleMouseGrab() { setMouseGrab(!mouseGrabbed_); }

bool MainWindow::syncMouseAbsolute(double x, double y)
{
    // ── Absolute closed-loop cursor sync ────────────────────────────────
    // When the guest's mouse firmware is on and its clamp window is known,
    // the Apple cursor is driven to the spot under the host pointer instead
    // of by relative deltas — the guest cursor then simply IS the pointer,
    // so it reaches every edge and the host cursor can be hidden over the
    // screen (renderScreenWindow). Two sources of the authoritative state:
    //   * the `mouseaw` card's HLE'd MCU (`iX/iY`, `[iMin..iMax]`);
    //   * the //c IOU mouse, whose ROM keeps cursor and clamp window in
    //     screen holes (MouseCoordinator::IIcSnapshot).
    // The host position is projected onto the widget rect (saturating
    // outside, so leaving the widget pins the Apple cursor at that edge)
    // and the delta toward the projected target is pushed. The earlier
    // closed-loop attempt (reverted in commit ccd9a95) failed because it
    // assumed the clamp range equalled the display resolution — wrong for
    // MousePaint's 0..559 or A2DeskTop's //c 0..139. The firmware-reported
    // window sidesteps that guess entirely.
    // Each push is bounded to ±127 (the MCU's 8-bit signed wrap range);
    // large gaps converge over several pushes. Returns true when the sync
    // owns the motion (pushed or waiting on a push in flight).
    const pom2::mousegrab::Context grabCtx = mouseGrabContext();
    const float widgetW = screenRectMax.x - screenRectMin.x;
    const float widgetH = screenRectMax.y - screenRectMin.y;
    mouseAbsoluteActive_ = false;
    if (widgetW <= 0.0f || widgetH <= 0.0f ||
        !pom2::mousegrab::shouldRouteMotion(grabCtx) ||
        !pom2::mousegrab::allowAbsoluteSync(grabCtx))
        return false;

    // The policy — and the rule that fixed the A2FILECMD jump — lives in
    // MouseSync.h: a correction is computed against the card's position
    // only once the previous push has been consumed; computing it against a
    // stale position stacked two corrections for one move and the cursor
    // overshot the pointer on every fast event.
    const auto mouseInventory = mouseCoordinator_->capture();
    pom2::mousesync::CardState cs;
    if (mouseInventory.appleWinPlugged) {
        const auto& s = mouseInventory.appleWin;
        cs.iX = s.iX;       cs.iY = s.iY;
        cs.iMinX = s.iMinX; cs.iMaxX = s.iMaxX;
        cs.iMinY = s.iMinY; cs.iMaxY = s.iMaxY;
        cs.mouseOn = s.mouseOn();
        cs.hostDrained = s.hostDrained;
    } else if (mouseInventory.kind == pom2::MouseCoordinator::Kind::IIc &&
               mouseInventory.iic.clampKnown) {
        // The ROM's IRQ handler moves the hole position one unit per serviced
        // edge, so "drained" means every queued edge emitted AND serviced.
        const auto& s = mouseInventory.iic;
        cs.iX = mouseInventory.holes.x();
        cs.iY = mouseInventory.holes.y();
        cs.iMinX = s.minX; cs.iMaxX = s.maxX;
        cs.iMinY = s.minY; cs.iMaxY = s.maxY;
        cs.mouseOn = (mouseInventory.holes.mode & 0x01) != 0;
        cs.hostDrained = s.settled;
    } else {
        return false;
    }

    pom2::mousesync::Delta d;
    const auto decision = pom2::mousesync::absoluteDelta(
        (x - double(screenRectMin.x)) / double(widgetW),
        (y - double(screenRectMin.y)) / double(widgetH), cs, d);
    if (decision == pom2::mousesync::Decision::NotApplicable) return false;
    if (decision == pom2::mousesync::Decision::Push && (d.dx || d.dy)) {
        mouseAppleX = static_cast<uint8_t>(mouseAppleX + d.dx);
        mouseAppleY = static_cast<uint8_t>(mouseAppleY + d.dy);
        (void)mouseCoordinator_->routeHost(mouseAppleX, mouseAppleY,
                                           mouseButtonHeld);
    }
    // Drop relative sub-pixel residue so a later fallback (mouse turned off
    // mid-session) doesn't replay stale fractional motion accumulated
    // before sync was active.
    mouseSubAppleX = 0.0;
    mouseSubAppleY = 0.0;
    mouseAbsoluteActive_ = true;
    return true;
}

void MainWindow::onMouseMove(double x, double y)
{
    // First call after startup just seeds last-position; no delta yet.
    if (!mouseInited) {
        lastMouseHostX = x;
        lastMouseHostY = y;
        mouseInited = true;
        return;
    }
    const double rawDx = x - lastMouseHostX;
    const double rawDy = y - lastMouseHostY;
    lastMouseHostX = x;
    lastMouseHostY = y;
    if (diskSwapHold_) return;

    // Either MAME-faithful MouseCard or AppleWin HLE MouseCardAppleWin can be
    // plugged (mutually exclusive). MouseCoordinator re-resolves both from the
    // live SlotBus under the machine lock, so the absolute / relative cursor
    // logic below stays variant-agnostic AND cannot write through a card that
    // a slot replacement has already destroyed.
    const pom2::mousegrab::Context grabCtx = mouseGrabContext();
    // Card plugged + (pointer captured, or hovering the screen widget).
    // Uncaptured motion outside the widget belongs to ImGui — see MouseGrab.h.
    if (!pom2::mousegrab::shouldRouteMotion(grabCtx)) return;
    auto pushMouse = [&](uint8_t rx, uint8_t ry, bool btn) {
        (void)mouseCoordinator_->routeHost(rx, ry, btn);
    };
    // Need a valid Apple II Screen widget rect to map host pixels into
    // Apple-cursor coordinates. Bail until renderScreen has populated it.
    const float widgetW = screenRectMax.x - screenRectMin.x;
    const float widgetH = screenRectMax.y - screenRectMin.y;
    if (widgetW <= 0.0f || widgetH <= 0.0f) return;

    if (syncMouseAbsolute(x, y)) return;

    // ── Relative drive (fallback, and the only path while captured) ──
    // Used by the MAME-faithful MouseCard (no iX/iY exposed — firmware
    // lives inside the 68705P3 MCU's internal RAM), by the AppleWin HLE
    // card before the firmware enables MOUSE_ON, and by BOTH whenever the
    // pointer is captured (a grabbed cursor has no meaningful position in
    // the widget, only deltas — see MouseGrab.h). The cursor-inside-widget
    // gate was already applied by `shouldRouteMotion` above.

    // ── Speed mapping (relative drive — the only path) ──────────────
    // The closed-loop absolute sync was an experiment that didn't survive
    // contact with real apps: the cursor's real clamp range lives behind the
    // firmware (the MCU on the //e card, the internal ROM on the //c) and the
    // app's ClampMouse parameters don't reliably land in 6502-readable holes
    // for MGTK-based apps (A2Desktop/MousePaint), so any absolute target was
    // guesswork. The proven proportional drive below — what AppleWin/MAME do
    // — gives no centre-jump and lets the app's own firmware clamp at its
    // own edges naturally.
    // Used when the AppleMouse firmware is off or its clamp window is
    // non-standard (holes out of display range). Convert host-pixel
    // deltas to Apple-cursor units so 1 host pixel of motion = 1 host
    // pixel of cursor motion visually in the widget.
    //   apple_per_host_px = logical_screen_dim / widget_host_dim
    // The widget is ALWAYS drawn at kWidth(280)×kHeight(192) aspect
    // (drawScreenImage), so the X mapping must use kWidth, NOT
    // display->width() — the latter returns 560 in DHGR/80-col, which made
    // X track 2× faster than Y in 80-column mode (where A2Desktop runs).
    // Both axes now share the same logical→widget scale. Sub-pixel motion
    // accumulates across events.
    const double sxRatio = double(Apple2Display::kWidth)  / double(widgetW);
    const double syRatio = double(Apple2Display::kHeight) / double(widgetH);
    mouseSubAppleX += rawDx * sxRatio;
    mouseSubAppleY += rawDy * syRatio;
    int dxApple = static_cast<int>(mouseSubAppleX);
    int dyApple = static_cast<int>(mouseSubAppleY);
    // Clamp BEFORE consuming the sub-pixel accumulator so big jumps
    // (>127 ticks in one event, e.g. cursor teleported across widget)
    // carry the residual forward to the next event instead of being
    // silently dropped. ±127 = MCU's 8-bit signed wrap-correction range.
    if (dxApple >  127) dxApple =  127;
    if (dxApple < -127) dxApple = -127;
    if (dyApple >  127) dyApple =  127;
    if (dyApple < -127) dyApple = -127;
    mouseSubAppleX -= dxApple;
    mouseSubAppleY -= dyApple;

    mouseAppleX = static_cast<uint8_t>(mouseAppleX + dxApple);
    mouseAppleY = static_cast<uint8_t>(mouseAppleY + dyApple);
    pushMouse(mouseAppleX, mouseAppleY, mouseButtonHeld);
}

void MainWindow::activateFujiNetConfigHost(int row)
{
    // FujiNet's Apple II CONFIG is a text application. Its Host List accepts
    // 1..8 to select a row and Return to browse it, but has no mouse driver.
    // pasteText preserves digit/Return ordering through the keyboard FIFO;
    // two queueKey calls would overwrite the first latch.
    std::optional<char> hostKey;
    {
        auto state = controller->lockState();
        auto& mem = state.memory();
        bool fujinetPresent = false;
        for (int slot = 1; slot <= 7; ++slot)
            fujinetPresent |= dynamic_cast<pom2::FujiNetCard*>(
                mem.slotBus().peripheral(slot)) != nullptr;
        if (fujinetPresent) {
            const auto videoState = mem.getDisplayState();
            hostKey = pom2::fujinet_config::hostKeyAtRow(
                [&](int addr) { return mem.peekMainRam(
                    static_cast<uint16_t>(addr)); }, row,
                videoState.textMode, videoState.page2,
                videoState.eightyCol);
        }
    }
    if (!hostKey) return;
    const char keys[2] = {*hostKey, '\r'};
    controller->memory().pasteText(keys, sizeof(keys));
}

void MainWindow::onMouseButton(int button, int action)
{
    const bool press = (action != 0);   // GLFW_RELEASE = 0, others = press/repeat
    if (press && diskSwapHold_) return;
    const pom2::mousegrab::Context grabCtx = mouseGrabContext();

    // Middle click TOGGLES the capture, matching what every VM viewer trains
    // into the user's fingers, and it is one of exactly two gestures that
    // can — Ctrl+Alt+G is the other. Checked first and on PRESS only:
    // releasing the wheel button must not toggle back, and while captured
    // ImGui has no mouse, so nothing else wants this event.
    //
    // A left press does NOT capture. That contract is gone on purpose: it
    // made an ordinary click silently change the meaning of every later
    // click, and the capturing press had to be swallowed (the guest cursor
    // is wherever its firmware left it, not under the host pointer), so the
    // user's first click simply vanished. Left presses now always route by
    // shouldRouteButton below and mean what they look like.
    if (pom2::mousegrab::isToggleButton(button)) {
        if (press && pom2::mousegrab::shouldToggleGrab(grabCtx))
            setMouseGrab(!mouseGrabbed_);
        return;
    }

    // Only the primary button is wired to the Apple Mouse Card (PB7 of the
    // MCU). Captured, every press is the guest's; uncaptured, only presses
    // over the Apple II Screen widget are (the rest belong to ImGui —
    // menus, panels). A RELEASE always passes through, so a button pressed
    // inside the screen but released outside still gets cleared on the card.
    if (!pom2::mousegrab::shouldRouteButton(grabCtx, button, press)) return;

    mouseButtonHeld = press;
    (void)mouseCoordinator_->routeHost(mouseAppleX, mouseAppleY,
                                       mouseButtonHeld);
}

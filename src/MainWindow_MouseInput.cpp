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

// `MouseGrab.h` stays GLFW-free so a headless test can link it: its mirrored
// tokens are checked against the real ones here.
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
    // Hover, NOT rect containment: ImGui's z-order aware verdict, captured
    // next to the screen Image (renderScreenWindow). A menu or panel drawn
    // over the screen sits *inside* the rect, so a rect test would hand its
    // clicks to the Mouse Card. The rect is for coordinate mapping only.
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
    // do not fight over the input mode — but a browser grants the lock later
    // and says NORMAL until then, so the backend's cursor update would cancel
    // the request: hence NoMouseCursorChange too.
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
        (void)mouseCoordinator_->routeHostDelta(0, 0, false, mouseAppleX, mouseAppleY);
    }

    tapeStatusMessage = on
        ? "Mouse captured — Ctrl+Alt+G or middle click to release"
        : "Mouse released";
    tapeStatusUntil     = lastFrameTime + (on ? 4.0 : 2.0);
    // The status bar's "how to get out" hint: 30 s, long enough to notice,
    // read and act on for a user still looking for their pointer.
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
    // and the delta toward the projected target is pushed. Never assume the
    // clamp range equals the display resolution (that attempt was reverted in
    // commit ccd9a95): MousePaint uses 0..559, A2DeskTop's //c 0..139.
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

    // The policy lives in MouseSync.h: a correction is computed only once the
    // previous push has been consumed; against a stale position two
    // corrections would stack and the cursor overshoot the pointer.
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
        (void)mouseCoordinator_->routeHostDelta(d.dx, d.dy, mouseButtonHeld,
                                                mouseAppleX, mouseAppleY);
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

    // MouseCard and MouseCardAppleWin are mutually exclusive. MouseCoordinator
    // re-resolves them from the live SlotBus under the machine lock, so
    // nothing here can write through a card a slot replacement destroyed.
    const pom2::mousegrab::Context grabCtx = mouseGrabContext();
    if (!pom2::mousegrab::shouldRouteMotion(grabCtx)) return;
    // No widget rect until renderScreen has populated it.
    const float widgetW = screenRectMax.x - screenRectMin.x;
    const float widgetH = screenRectMax.y - screenRectMin.y;
    if (widgetW <= 0.0f || widgetH <= 0.0f) return;

    if (syncMouseAbsolute(x, y)) return;

    // ── Relative drive ──────────────────────────────────────────────
    // When syncMouseAbsolute does not own the motion: the pointer captured
    // (only deltas mean anything then — MouseGrab.h), the MAME-faithful card
    // (its clamp window is in the 68705P3 MCU's internal RAM), or the
    // firmware off / its clamp window unknown. Proportional, as AppleWin/MAME
    // do: no centre-jump, and the app's own firmware clamps at its own edges.
    //
    // 1 host pixel of motion = 1 host pixel of cursor motion in the widget:
    //   apple_per_host_px = logical_screen_dim / widget_host_dim
    // The widget is ALWAYS drawn at kWidth(280)×kHeight(192) aspect
    // (drawScreenImage), so X must use kWidth, NOT display->width(): that is
    // 560 in DHGR/80-col, and X would track 2× faster than Y.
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

    (void)mouseCoordinator_->routeHostDelta(dxApple, dyApple, mouseButtonHeld,
                                            mouseAppleX, mouseAppleY);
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

    // Middle click TOGGLES the capture (so does Ctrl+Alt+G), on PRESS only:
    // releasing the wheel button must not toggle back. A left press never
    // captures, on purpose: it would have to be swallowed (the guest cursor
    // is not under the host pointer) and change what later clicks mean.
    if (pom2::mousegrab::isToggleButton(button)) {
        if (press && pom2::mousegrab::shouldToggleGrab(grabCtx))
            setMouseGrab(!mouseGrabbed_);
        return;
    }

    // Primary button only (PB7 of the MCU). A RELEASE always passes through,
    // so a press inside the screen released outside still clears on the card.
    if (!pom2::mousegrab::shouldRouteButton(grabCtx, button, press)) return;

    mouseButtonHeld = press;
    (void)mouseCoordinator_->routeHostDelta(0, 0, mouseButtonHeld, mouseAppleX, mouseAppleY);
}

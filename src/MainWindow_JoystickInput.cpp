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
#include "JoystickInput.h"
#include "MouseCoordinator.h"
#include "FourPlayCard.h"
#include "SnesMaxCard.h"
#include "PaddleInputs.h"
#include "PaddleMouse.h"
#include "MousePaddleButtons.h"
#include "Logger.h"
#include "Settings.h"
#include "imgui.h"
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

static_assert(pom2::mousepaddle::kLeft   == GLFW_MOUSE_BUTTON_LEFT);
static_assert(pom2::mousepaddle::kRight  == GLFW_MOUSE_BUTTON_RIGHT);
static_assert(pom2::mousepaddle::kMiddle == GLFW_MOUSE_BUTTON_MIDDLE);
static_assert(pom2::mousepaddle::kLeft   == ImGuiMouseButton_Left);
static_assert(pom2::mousepaddle::kRight  == ImGuiMouseButton_Right);
static_assert(pom2::mousepaddle::kMiddle == ImGuiMouseButton_Middle);

bool MainWindow::keyboardJoystickAllowed() const
{
    if (!joystick->binding().keyboard || !inputWindowFocused_ ||
        ImGui::GetIO().WantCaptureKeyboard || kioskMenuOpen_ || diskSwapHold_) return false;
    // SNES MAX owns the controllers; its current policy disconnects the
    // analogue game-port sources, so do not eat keys for an inactive port.
    for (int slot = 1; slot <= 7; ++slot)
        if (dynamic_cast<pom2::SnesMaxCard*>(
                controller->memory().slotBus().peripheral(slot))) return false;
    return true;
}

void MainWindow::pollJoystickAndPushToMemory(double deltaSeconds)
{
    keyboardJoystick_.setActive(keyboardJoystickAllowed());
    bool snesMaxInstalled = false;
    for (int slot = 1; slot <= 7; ++slot)
        snesMaxInstalled |= dynamic_cast<pom2::SnesMaxCard*>(controller->memory().slotBus().peripheral(slot)) != nullptr;
    joystick->setSnesMaxMode(snesMaxInstalled);
    joystick->poll();
    bool joyportActive = false;
    { auto st = controller->lockState(); joyportActive = st.memory().joyportActive(); }

    // One-shot diagnostic when the bound pad (or its gamepad-mapping status)
    // changes: the kiosk Start-menu only works when gamepad-mapped=yes. If a
    // pad is present but reports "no", GLFW has no standard mapping for it,
    // so use the F1 keyboard fallback (or add an SDL mapping).
    {
        const int  hi = joystick->binding().hostIdx;
        const bool gp = joystick->activeIsGamepad();
        if (hi != loggedJoyHost_ || gp != loggedJoyGamepad_) {
            loggedJoyHost_    = hi;
            loggedJoyGamepad_ = gp;
            if (hi >= 0) {
                pom2::log().debug(
                    "Joystick", "bound #" + std::to_string(hi + 1) + " '" +
                    joystick->activeName() + "' gamepad-mapped=" +
                    (gp ? (snesMaxInstalled ? "yes (SNES MAX owns Start/Select; F1 opens the menu)" : "yes (Start opens kiosk disk menu)")
                        : "no (use F1 for the kiosk disk menu)"));
            } else {
                pom2::log().debug("Joystick", "no pad bound");
            }
        }
    }

    // Apple II paddles (4) and push buttons (3). The Memory side already
    // handles the $C064-$C067 RC discharge model and $C061-$C063 push
    // buttons; we just hand it fresh values once per frame. Hold stateMutex
    // while writing: the CPU worker reads paddleValue/paddleButton inside
    // softSwitchAccess under the same lock (during processor.run()), so an
    // unlocked write here is a data race on those non-atomic arrays.
    // While the kiosk disk selector is open the pad drives the menu, not the
    // game: feed the Apple II centered paddles + released buttons so the A/B
    // navigation presses (which share physical buttons with PB0/PB1) don't
    // leak into the running title.
    const bool menuActive = kioskMenuOpen_ || diskSwapHold_;
    const JoystickInput::GamepadPlay play = joystick->play();

    // Menu → game isolation across the close. Circle/Cross double as the
    // menu's B/A and the Apple PB0/PB1, and this poll runs BEFORE
    // updateKioskMenu, so `menuActive` lags the close by a frame: the press
    // that dismissed the menu would land in the game as a fire-button hit.
    // Latch a swallow on the open→closed edge and hold it until every shared
    // button (faces + D-pad) is released. Analog paddles stay live — the
    // stick isn't a menu control and carries no edge.
    // Only gamepad-mapped pads need the latch: raw pads can't drive the menu
    // (nav requires a mapping), so a fire button held across a keyboard-
    // driven close is a legitimate game input, not a menu leftover.
    if (kioskMenuWasOpen_ && !menuActive && play.valid) kioskSwallowPad_ = true;
    kioskMenuWasOpen_ = menuActive;
    if (kioskSwallowPad_) {
        bool anyHeld = play.valid
            ? (play.button0 || play.button1 || play.dpadUp || play.dpadDown ||
               play.dpadLeft || play.dpadRight)
            : (joystick->buttonDown(0) || joystick->buttonDown(1) ||
               joystick->buttonDown(2));
        if (joystick->twoPlayers()) anyHeld |= joystick->gamePortButton(1);
        if (joyportActive)
            anyHeld |= joystick->joyportContacts(0) || joystick->joyportContacts(1);
        if (snesMaxInstalled)
            for (int player = 0; player < 2; ++player)
                anyHeld |= joystick->deviceState(player).snesButtons != 0;
        if (!anyHeld) kioskSwallowPad_ = false;
    }
    const bool suppressGame = menuActive || kioskSwallowPad_;
    const bool mousePaddles = paddleMouseEnabled() && !mouseGrabbed_ &&
                              !menuActive && !snesMaxInstalled;

    // Issue #26: the host mouse buttons as PB0-PB2. Every rule — when, which
    // button, where the press must begin — is in MousePaddleButtons.h; this
    // only gathers the facts. The mouse inventory takes the state lock, so
    // it is read here, before the locked block below (non-recursive mutex).
    std::array<bool, pom2::mousepaddle::kPaddleButtons> mouseButtonsPb{};
    {
        using namespace pom2::mousepaddle;
        Context mc;
        mc.mode = mousePaddleButtonsMode();
        if (mc.mode != Mode::Off) {
            const int host = joystick->binding().hostIdx;
            mc.padPresent  = host >= 0 && joystick->deviceState(host).present;
            mc.paddleMouse = paddleMouseEnabled();
            mc.grabbed     = mouseGrabbed_;
            const auto mice = mouseCoordinator_->capture();
            mc.mouseCardPlugged = mice.plugged();
            // Has the guest switched its mouse on? The AppleWin HLE card
            // holds the mode in its own register; the MAME card and the //c
            // firmware keep it in the MODE screen hole ($07F8 + slot), bit 0
            // = mouse on ([B] Apple II Mouse Technical Note #2 / the
            // AppleMouse II User's Manual, SETMOUSE).
            mc.guestMouseOn = mice.appleWinActive()
                ? mice.appleWin.mouseOn()
                : (mice.plugged() && (mice.holes.mode & 0x01) != 0);
            mc.voxelView     = show(pom2::PanelId::Voxel);
            mc.gamePortBusy  = suppressGame || snesMaxInstalled;
            mc.screenHovered = screenHoveredLastFrame_;
        }
        const std::array<bool, kHostButtons> down{
            ImGui::IsMouseDown(ImGuiMouseButton_Left),
            ImGui::IsMouseDown(ImGuiMouseButton_Right),
            ImGui::IsMouseDown(ImGuiMouseButton_Middle) };
        mouseButtonsPb = mousePaddleTracker_.update(mc, mousePaddleButtonsMapping(), down);
        mousePaddleLastCtx_ = mc;
    }
    unsigned velocityMask = 0;
    if (!suppressGame && !snesMaxInstalled && !joyportActive && inputWindowFocused_ &&
        !ImGui::GetIO().WantCaptureKeyboard &&
        controller->getMode() == EmulationController::Mode::Running) {
        velocityMask = (mousePaddles || keyboardJoystick_.active()) ? 0xC : 0xF;
    }
    joystick->advancePaddles(deltaSeconds, velocityMask);

    {
        auto st = controller->lockState();
        Memory& mem = st.memory();
        for (int player = 0; player < 2; ++player) {
            using S = pom2::SiriusJoyport;
            uint8_t contacts = 0;
            if (!suppressGame && !snesMaxInstalled && inputWindowFocused_ &&
                !ImGui::GetIO().WantCaptureKeyboard) {
                contacts = joystick->joyportContacts(player);
                if (player == 0 && keyboardJoystick_.active()) {
                    contacts &= S::Fire;
                    const auto x = keyboardJoystick_.paddle(0), y = keyboardJoystick_.paddle(1);
                    if (x == 0) contacts |= S::Leftward;
                    if (x == 255) contacts |= S::Rightward;
                    if (y == 0) contacts |= S::Up;
                    if (y == 255) contacts |= S::Down;
                    if (keyboardJoystick_.button(0) || keyboardJoystick_.button(1)) contacts |= S::Fire;
                }
            }
            mem.setJoyportContacts(player, contacts);
        }
        // ONE write per paddle per frame, of the value that wins: the mouse
        // and the keyboard overrides below used to be second writes, so the
        // stored value went stick -> mouse -> stick every frame, and each of
        // those is a change — an input the debugger's Step Back cannot
        // replay (HostIoEpoch.h) — with nothing moving at all.
        uint8_t paddle[4];
        for (int i = 0; i < 4; ++i)
            paddle[i] = (menuActive || snesMaxInstalled) ? 128 : joystick->paddleValue(i);

        // INPUT-003: the host mouse as paddles 0/1 — over the pad, when the
        // option is on and the Mouse Card does not hold the pointer. Its
        // buttons are issue #26's, decided above (MousePaddleButtons.h).
        bool extraButtons[3] = { mouseButtonsPb[0], mouseButtonsPb[1], mouseButtonsPb[2] };
        if (mousePaddles) {
            const ImVec2 p = ImGui::GetMousePos();
            if (ImGui::IsMousePosValid(&p)) {
                const double range = paddleMouseRange();
                paddle[0] = pom2::paddlemouse::axisToPaddle(
                    p.x, screenRectMin.x, screenRectMax.x, range);
                paddle[1] = pom2::paddlemouse::axisToPaddle(
                    p.y, screenRectMin.y, screenRectMax.y, range);
            } else {
                paddle[0] = paddle[1] = 128;
            }
        }

        // Keyboard mode owns PDL0/1, even centred, so a mouse or a drifting
        // physical stick cannot move the player behind the user's back.
        if (keyboardJoystick_.active()) {
            for (int i = 0; i < 2; ++i) {
                paddle[i] = keyboardJoystick_.paddle(i);
                extraButtons[i] |= keyboardJoystick_.button(i);
            }
        }
        for (int i = 0; i < 4; ++i) mem.setPaddle(i, paddle[i]);

        if (suppressGame || snesMaxInstalled) {
            for (int i = 0; i < 3; ++i) mem.setPaddleButton(i, false);
        } else {
            for (int i = 0; i < 3; ++i)
                mem.setPaddleButton(i, joystick->gamePortButton(i) || extraButtons[i]);
        }
    }

    // 4play: four DIGITAL joysticks, one host pad each. Separate from the
    // block above on purpose — the Apple game port carries paddles 0-3 as
    // analogue values and the card carries four whole sticks, so they are
    // different devices reading different hardware, not two views of one.
    // Host pads 1-4 (GLFW slots 0-3) map to players 1-4 in order; the pad
    // bound to the analogue game port keeps that job as well, which is what
    // a real desk with one stick and one card would do.
    //
    // The card's four bytes are atomics (see FourPlayCard.h), so this needs
    // no lock — only the slot-bus topology read, which is UI-thread-confined
    // and allowed unlocked (CLAUDE.md § Reach the emulated state).
    for (int s2 = 1; s2 <= 7; ++s2) {
        auto* fp = dynamic_cast<pom2::FourPlayCard*>(
            controller->memory().slotBus().peripheral(s2));
        if (!fp) continue;
        for (int pl = 0; pl < pom2::FourPlayCard::kPlayers; ++pl) {
            pom2::FourPlayCard::Player st4;
            const auto& dev = joystick->deviceState(pl);
            if (dev.present && !suppressGame) {
                constexpr float kGate = 0.5f;   // digital card, analogue stick
                st4.left    = dev.axis[0] < -kGate;
                st4.right   = dev.axis[0] >  kGate;
                st4.up      = dev.axis[1] < -kGate;
                st4.down    = dev.axis[1] >  kGate;
                st4.button1 = dev.buttons[0];
                st4.button2 = dev.buttons[1];
                st4.button3 = dev.buttons[2];
            }
            fp->setPlayer(pl, st4);
        }
        break;   // one card is the whole point; a second would fight it
    }

    // SNES MAX owns both pads, including Start/Select. Its atomic host input
    // remains separate from the card's guest-visible serial/latch state.
    for (int slot = 1; slot <= 7; ++slot) {
        auto* snes = dynamic_cast<pom2::SnesMaxCard*>(controller->memory().slotBus().peripheral(slot));
        if (!snes) continue;
        for (int player = 0; player < 2; ++player) {
            const auto& dev = joystick->deviceState(player);
            snes->setButtons(player, dev.present && !suppressGame ? dev.snesButtons : 0);
        }
    }

    // Keyboard routing for the digital controls — outside stateMutex, since
    // queueKey has its own keyboard lock. Only in-game (menu closed, swallow
    // drained) and only for a gamepad-mapped pad whose layout we can trust.
    //
    // Its own reference, deliberately: the paddle block above reaches Memory
    // through the state lock, this one must NOT hold that lock (queueKey
    // takes `Keyboard::mtx_`, the finer-grained one). Sharing a single
    // reference across the two, as this function used to, is what made the
    // split invisible.
    Memory& mem = controller->memory();
    // A held direction is a held KEY (tokens past GLFW's last key code):
    // the machine's own encoder repeats it, on the beam's clock (Keyboard.h
    // § Auto-repeat) — the //e and //c do, a ][ / ][+ does not. It repeated
    // on the host's clock until 2026-11-30, which the speed menu does not
    // scale (the host-pacing law).
    constexpr uint16_t kPadArrowToken = 500;
    if (suppressGame || snesMaxInstalled || joyportActive || !play.valid) {
        // Release, so a direction still held from menu navigation presses
        // afresh once the menu closes.
        for (int i = 0; i < 4; ++i)
            if (padArrowHeld_[i]) { mem.setKeyHeld(static_cast<uint16_t>(kPadArrowToken + i), false); padArrowHeld_[i] = false; }
    } else {
        if (play.spaceEdge) mem.queueKey(0x20);   // Square   → SPACE
        if (play.enterEdge) mem.queueKey(0x0D);   // Triangle → RETURN
        // D-pad → Apple II arrow codes (←$08 →$15 ↑$0B ↓$0A).
        const bool    held[4] = { play.dpadUp, play.dpadDown, play.dpadLeft, play.dpadRight };
        const uint8_t code[4] = { 0x0B, 0x0A, 0x08, 0x15 };
        for (int i = 0; i < 4; ++i) {
            const auto token = static_cast<uint16_t>(kPadArrowToken + i);
            if (!held[i]) {
                if (padArrowHeld_[i]) { mem.setKeyHeld(token, false); padArrowHeld_[i] = false; }
                continue;
            }
            if (!padArrowHeld_[i]) {                       // press: the key goes down
                mem.setKeyHeld(token, true);
                mem.queueKey(code[i]);
                padArrowHeld_[i] = true;
            }
        }
    }
}

pom2::mousepaddle::Mode MainWindow::mousePaddleButtonsMode() const
{
    if (!settings) return pom2::mousepaddle::Mode::Auto;
    return pom2::mousepaddle::parseMode(settings->getString("mouse_paddle_buttons", "auto"));
}

pom2::mousepaddle::Mapping MainWindow::mousePaddleButtonsMapping() const
{
    using pom2::mousepaddle::Mapping;
    using pom2::mousepaddle::buttonKey;
    using pom2::mousepaddle::parseButton;
    Mapping m;
    if (!settings) return m;
    // One literal per key, so tools/check_settings_keys.sh sees each of them.
    m.pb[0] = parseButton(settings->getString("mouse_paddle_button_pb0", buttonKey(Mapping::defaultFor(0))), Mapping::defaultFor(0));
    m.pb[1] = parseButton(settings->getString("mouse_paddle_button_pb1", buttonKey(Mapping::defaultFor(1))), Mapping::defaultFor(1));
    m.pb[2] = parseButton(settings->getString("mouse_paddle_button_pb2", buttonKey(Mapping::defaultFor(2))), Mapping::defaultFor(2));
    return m;
}

void MainWindow::setMousePaddleButtonsMode(pom2::mousepaddle::Mode mode)
{
    if (!settings) return;
    settings->setString("mouse_paddle_buttons", pom2::mousepaddle::modeKey(mode));
    if (!settingsReadOnly()) settings->save();
}

void MainWindow::setMousePaddleButtonMapping(int pbIdx, int hostButton)
{
    if (!settings) return;
    const char* v = pom2::mousepaddle::buttonKey(hostButton);
    switch (pbIdx) {
    case 0: settings->setString("mouse_paddle_button_pb0", v); break;
    case 1: settings->setString("mouse_paddle_button_pb1", v); break;
    case 2: settings->setString("mouse_paddle_button_pb2", v); break;
    default: return;
    }
    if (!settingsReadOnly()) settings->save();
}

bool MainWindow::paddleMouseEnabled() const
{
    return settings && settings->getBool("paddle_mouse", false);
}

double MainWindow::paddleMouseRange() const
{
    return settings ? settings->getInt("paddle_mouse_range", 100) / 100.0 : 1.0;
}

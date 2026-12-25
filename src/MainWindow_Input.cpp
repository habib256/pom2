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
#include "Keyboard.h"
#include "AppleKeyLatch.h"
#include "HostAltKeys.h"
#include "KeyChord.h"
#include "Keyboard_ImGui.h"
#include "diskcommander/DiskCommander_ImGui.h"
#include "MouseCoordinator.h"
#include "keyboard/KeyRouting.h"
#include "keyboard/NationalKeys.h"
#include "Settings.h"
#include "SystemProfile.h"
#include "hgrpaint/PaintLayout.h"
#include "imgui.h"
#include <GLFW/glfw3.h>

#include <cstdint>
#include <string>

// Same contract for the keyboard policy in `KeyChord.h`.
static_assert(pom2::keychord::kKeyA        == GLFW_KEY_A);
static_assert(pom2::keychord::kKeyZ        == GLFW_KEY_Z);
static_assert(pom2::keychord::kKeyF        == GLFW_KEY_F);
static_assert(pom2::keychord::kKey0        == GLFW_KEY_0 && GLFW_KEY_9 == GLFW_KEY_0 + 9);
static_assert(pom2::keychord::kModSuper    == GLFW_MOD_SUPER);
static_assert(pom2::keychord::kKeyP        == GLFW_KEY_P);
static_assert(pom2::keychord::kKeyLeftAlt  == GLFW_KEY_LEFT_ALT);
static_assert(pom2::keychord::kKeyRightAlt == GLFW_KEY_RIGHT_ALT);
static_assert(pom2::keychord::kModShift    == GLFW_MOD_SHIFT);
static_assert(pom2::keychord::kModControl  == GLFW_MOD_CONTROL);
static_assert(pom2::keychord::kModAlt      == GLFW_MOD_ALT);
static_assert(pom2::keychord::kKey2        == GLFW_KEY_2);
static_assert(pom2::keychord::kKey6        == GLFW_KEY_6);
static_assert(pom2::keychord::kKeyMinus    == GLFW_KEY_MINUS);
static_assert(pom2::keychord::kKeyLBracket == GLFW_KEY_LEFT_BRACKET);
static_assert(pom2::keychord::kKeyBackslash== GLFW_KEY_BACKSLASH);
static_assert(pom2::keychord::kKeyRBracket == GLFW_KEY_RIGHT_BRACKET);
static_assert(pom2::keychord::kKeyFirstModifier == GLFW_KEY_LEFT_SHIFT);
static_assert(pom2::keychord::kKeyLastModifier  == GLFW_KEY_MENU);
static_assert(pom2::KeyboardJoystick::control(GLFW_KEY_LEFT, 0) == pom2::KeyboardJoystick::Left);
static_assert(pom2::KeyboardJoystick::control(GLFW_KEY_RIGHT, 0) == pom2::KeyboardJoystick::Right);
static_assert(pom2::KeyboardJoystick::control(GLFW_KEY_UP, 0) == pom2::KeyboardJoystick::Up);
static_assert(pom2::KeyboardJoystick::control(GLFW_KEY_DOWN, 0) == pom2::KeyboardJoystick::Down);

namespace routing = pom2::keyrouting;
static_assert(routing::Space == GLFW_KEY_SPACE);
static_assert(routing::Grave == GLFW_KEY_GRAVE_ACCENT);
static_assert(routing::World1 == GLFW_KEY_WORLD_1);
static_assert(routing::World2 == GLFW_KEY_WORLD_2);
static_assert(routing::Escape == GLFW_KEY_ESCAPE);
static_assert(routing::Enter == GLFW_KEY_ENTER);
static_assert(routing::Tab == GLFW_KEY_TAB);
static_assert(routing::Backspace == GLFW_KEY_BACKSPACE);
static_assert(routing::Insert == GLFW_KEY_INSERT);
static_assert(routing::Delete == GLFW_KEY_DELETE);
static_assert(routing::Right == GLFW_KEY_RIGHT);
static_assert(routing::Left == GLFW_KEY_LEFT);
static_assert(routing::Down == GLFW_KEY_DOWN);
static_assert(routing::Up == GLFW_KEY_UP);
static_assert(routing::F1 == GLFW_KEY_F1);
static_assert(routing::F12 == GLFW_KEY_F12);
static_assert(routing::Pad0 == GLFW_KEY_KP_0);
static_assert(routing::PadEnter == GLFW_KEY_KP_ENTER);
static_assert(routing::PadEqual == GLFW_KEY_KP_EQUAL);

void MainWindow::injectAscii(uint8_t apple2Code)
{
    // Not under lockState(), on purpose: queueKey takes `Keyboard::mtx_`,
    // the finer-grained lock that lets the UI and the AI server inject keys
    // without contending with the worker on every keystroke. Same for
    // pasteText / pendingPasteSize / cancelPaste and the kiosk key path;
    // the Open/Solid-Apple, Shift and Control setters are plain atomics, and
    // setKeyHeld / releaseHeldKeys take the keyboard's own lock. Those, plus
    // the slot-bus topology reads (4play, SNES MAX), are the Memory entry
    // points this file reaches unlocked.
    controller->memory().queueKey(apple2Code);
}

void MainWindow::onChar(unsigned int codepoint)
{
    shiftedChars_.noteChar(codepoint);   // learnt before any filter below
    // Host repeat and quick-slot chords have already been handled by onKey.
    if (suppressNextHostChar_) { suppressNextHostChar_ = false; return; }
    if (kiosk_.open() || diskSwapHold_) return;
    if (keyboardJoystick_.suppressCharacter()) return;
    // Apple II accepts the full ASCII range (uppercase and lowercase). We
    // forward the codepoint as-is — Applesoft and the Monitor pick whichever
    // case the user typed.
    // An Alt driving an Apple key: onKey types that chord's key itself. A
    // character arriving here too is the host's composition of the same
    // press (macOS Option+[ is '{') and would type a second key.
    if (appleKeys_.hostOpen || appleKeys_.hostSolid) return;
    if (codepoint >= 0x20 && codepoint < 0x80) {
        injectAscii(static_cast<uint8_t>(codepoint));
        return;
    }
    // 'é' on a French //e: the code its keyboard sends. Two codes take the
    // paste queue: the latch holds one key, the second would erase the first.
    const std::string keys = pom2::nationalkeys::typed(
        pom2::nationalkeys::setFor(charRomLocale, activeProfile), codepoint);
    if (keys.size() == 1) injectAscii(static_cast<uint8_t>(keys[0]));
    else if (!keys.empty()) controller->memory().pasteText(keys);
}

void MainWindow::onKey(int key, int scancode, int action, int mods)
{
    // GLFW sends a composed character separately from its key event. Never
    // carry an unpaired repeat or quick-slot character into another event.
    suppressNextHostChar_ = false;
    const auto& io = ImGui::GetIO();
    const bool release = action == GLFW_RELEASE;
#ifdef __EMSCRIPTEN__
    // Emscripten's glfwGetKeyName aborts. Use the US position in the browser.
    (void)scancode;
    const char* name = nullptr;
#else
    const char* name = glfwGetKeyName(key, scancode);
#endif
    // The layout letter, for the keyboard joystick, the guest's Ctrl-letters
    // and the Ctrl+V / Ctrl+Shift+P chords. On AZERTY even the letter M is
    // outside GLFW_KEY_A..GLFW_KEY_Z. Ctrl+Alt+F, Ctrl+Alt+G, Alt+Enter and
    // the quick-slot digits match the GLFW key POSITION instead (KeyRouting.h,
    // MouseGrab.h): the same on QWERTY, QWERTZ and AZERTY, not on Dvorak or
    // Bépo (TODO, owner question).
    const char letter = pom2::keychord::letterFromKeyName(name, key);
    using routing::Action;
    using routing::Edge;
    using routing::Overlay;
    const auto edge = release ? Edge::Release : action == GLFW_PRESS ? Edge::Press : Edge::Repeat;
    const auto overlay = diskSwapHold_ ? Overlay::DiskSwap :
        !kiosk_.open() ? Overlay::None :
        kiosk_.keyboard() ? Overlay::KioskKeys : Overlay::KioskMenu;
    const bool commander = key >= GLFW_KEY_F3 && key <= GLFW_KEY_F8 && !kioskMode() &&
                           diskCommander_->hasFocus();
    const routing::Context ctx{io.WantCaptureKeyboard, io.WantTextInput, commander, kioskMode(),
                               overlay, hostAlt_.rightAltDown(), pom2::keychord::hostIsWindows()};
    const auto decision = routing::route(key, letter, mods, edge, ctx);
    if (decision.action == Action::Captured) return;

    // Release AKD before joystick and modifier handling can consume the edge.
    const bool characterKey = routing::characterKey(key);
    if (characterKey && action == GLFW_RELEASE)
        controller->memory().setKeyHeld(static_cast<uint16_t>(key), false);

    // Before AKD and character injection. onChar is a separate GLFW event:
    // a consumed X/Z must suppress that event as well as this key event.
    keyboardJoystick_.setActive(keyboardJoystickAllowed());
    if (keyboardJoystick_.key(key,
            pom2::KeyboardJoystick::control(key, letter),
            action != GLFW_RELEASE, action == GLFW_REPEAT,
            (mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER)) != 0)) {
        if (characterKey)
            controller->memory().setKeyHeld(static_cast<uint16_t>(key), false);
        return;
    }

    // Host Alt and the on-screen Apple keys share PB0/PB1. Publish both
    // edges through applyHostAlt so neither input releases the other's key.
    // Host Shift → the //e Shift-key mod's wire (PB2), which only reads it
    // when Machine ▸ "Shift key mod" is on (PaddleInputs.h). Either Shift;
    // not consumed — Shift still shifts. An atomic: no lock (CLAUDE.md).
    if (key == GLFW_KEY_LEFT_SHIFT || key == GLFW_KEY_RIGHT_SHIFT) {
        (key == GLFW_KEY_LEFT_SHIFT ? leftShiftDown_ : rightShiftDown_) =
            (action != GLFW_RELEASE);
        controller->memory().setShiftKey(leftShiftDown_ || rightShiftDown_);
    }
    // Host Ctrl → the ][+ Ctrl wire (PADDL3 or SW1), read only with that
    // Shift-key mod wiring. Same rules: not consumed, an atomic.
    if (key == GLFW_KEY_LEFT_CONTROL || key == GLFW_KEY_RIGHT_CONTROL) {
        (key == GLFW_KEY_LEFT_CONTROL ? leftCtrlDown_ : rightCtrlDown_) =
            (action != GLFW_RELEASE);
        controller->memory().setControlKey(leftCtrlDown_ || rightCtrlDown_);
    }
    if (key == GLFW_KEY_LEFT_ALT || key == GLFW_KEY_RIGHT_ALT) {
        // A Right Alt already proven to be Linux AltGr (below) stays off the
        // Apple keys until it is released — its auto-repeat must not re-press
        // Solid-Apple (HostAltKeys keeps the proof until the release).
        applyHostAlt(hostAlt_.setSetting(altAppleKeysSetting()));
        applyHostAlt(hostAlt_.onAlt(key == GLFW_KEY_RIGHT_ALT, action != GLFW_RELEASE,
                                    mods, ctx.windows));
        return;
    }
    // Linux AltGr (KeyChord.h rightAltIsLevel3): the Right Alt is a text
    // modifier, not Solid-Apple — release PB1 and let the composed character
    // through onChar.
    if (action == GLFW_PRESS) {
        applyHostAlt(hostAlt_.onKeyPress(key, mods, ctx.windows));
        shiftedChars_.notePress(key, mods);
    }

    suppressNextHostChar_ = decision.suppressChar;
    switch (decision.action) {
    case Action::Captured:
    case Action::Track: return;
    case Action::Swap: openDiskSwap(); return;
    case Action::Pause: toggleMachinePause(); return;
    case Action::Speed: controller->toggleNormalSpeed(); return;
    case Action::Screenshot: saveScreenshot(); return;
    case Action::Help: openShortcutHelp(); return;
    case Action::Kiosk: toggleKioskMode(); return;
    case Action::ToggleGrab: toggleMouseGrab(); return;
    case Action::FullscreenGrab:
        if (kioskMode()) {
            setKioskModeRuntime(false);
        } else {
            setKioskModeRuntime(true);
            setMouseGrab(true);
        }
        return;
    case Action::QuickSlot: {
        using QK = pom2::keychord::QuickSlotKey;
        const auto quick = decision.quick;
        const auto what = quick.action == QK::Save    ? pom2::QuickSlots::Action::Save
                        : quick.action == QK::Load    ? pom2::QuickSlots::Action::Load
                        : quick.action == QK::SaveNew ? pom2::QuickSlots::Action::SaveNew
                                                      : pom2::QuickSlots::Action::UndoLoad;
        runQuickSlot(what, quick.slot);
        return;
    }
    case Action::Paste: pasteFromClipboard(); return;
    case Action::Palette: openCommandPalette(); return;
    // The reset firmware samples Open/Solid-Apple for cold boot and self-test.
    // Publish the physical Alts first even if a text field was active.
    case Action::SoftReset:
        applyHostAlt(hostAlt_.onReset());
        controller->softReset();
        return;
    case Action::HardReset:
        applyHostAlt(hostAlt_.onReset());
        controller->hardReset();
        return;
    case Action::Guest:
        break;
    }

    controller->memory().setKeyHeld(static_cast<uint16_t>(key), true);
    const int code = routing::guestCode(key, name, letter, mods, ctx,
        pom2::profileConfig(activeProfile).iieMode, appleKeys_.hostOpen || appleKeys_.hostSolid,
        shiftedChars_.shifted(key), pom2::nationalkeys::setFor(charRomLocale, activeProfile));
    if (code >= 0) injectAscii(static_cast<uint8_t>(code));
    if (code == 0x1E) noteVidHdControlPanelKey();
}

void MainWindow::onWindowFocus(bool focused)
{
    inputWindowFocused_ = focused;
    if (!focused) {
        suppressNextHostChar_ = false;
        leftShiftDown_ = rightShiftDown_ = leftCtrlDown_ = rightCtrlDown_ = false;
        controller->memory().setShiftKey(false);
        controller->memory().setControlKey(false);
        keyboardJoystick_.setActive(false);
        setMouseGrab(false);
        controller->memory().releaseHeldKeys();
        // The host Alts too: their state is unknown from here on (desktop
        // GLFW synthesises the releases after this callback). Emscripten's
        // GLFW stores the focus callback and never calls it; main.cpp's blur
        // and focus callbacks do.
        applyHostAlt(hostAlt_.onFocusLost());
        // The button too, as setMouseGrab(false) does — which returns early
        // when the pointer was not captured, the case where a press over the
        // Apple II Screen widget is routed (bug hunt 2026-11-01 round 4).
        // GLFW synthesises a release after this callback on desktop builds;
        // that is not a guarantee every port makes, and this is idempotent.
        if (mouseButtonHeld) {
            mouseButtonHeld = false;
            (void)mouseCoordinator_->routeHostDelta(0, 0, false, mouseAppleX, mouseAppleY);
        }
    }
}

void MainWindow::pollHostModifiers()
{
    // Is the user TYPING TEXT (HostAltKeys.h)? An ImGui text field is
    // active, or an editor declared its keys text during the last frame
    // (hgrpaint::layout::keysAreText, read and cleared here). Not
    // WantCaptureKeyboard: that is also true while the mouse button is held
    // on another ImGui window. A host Alt held then is not shown to the guest
    // — the Option keys typed are not fire buttons — and shown again the
    // frame typing ends with the Alt still down.
    applyHostAlt(hostAlt_.setSetting(altAppleKeysSetting()));
    applyHostAlt(hostAlt_.onFrame(pom2::hostalt::typingText(
        ImGui::GetIO().WantTextInput, hgrpaint::layout::takeKeysAreText())));
    // A playback's end or a Step Back landing put the modifier wires up
    // (EmulationController::releaseHostLevels): publish what the host holds
    // NOW, or a modifier still held read released until pressed again —
    // the wires are published only on a change (bug hunt 2026-12-09).
    if (const uint64_t released = controller->hostLevelsReleased(); released != hostLevelsSeen_) {
        hostLevelsSeen_ = released;
        pushAppleKeys();
        controller->memory().setShiftKey(leftShiftDown_ || rightShiftDown_);
        controller->memory().setControlKey(leftCtrlDown_ || rightCtrlDown_);
    }
}

void MainWindow::applyHostAlt(const pom2::hostalt::HostAltKeys::Levels& levels)
{
    // Only on a change: an unchanged level is no input event.
    if (!levels.changed) return;
    appleKeys_.setHost(levels.open, levels.solid);
    pushAppleKeys();
}

void MainWindow::pushAppleKeys()
{
    // $C061/$C062 bit 7 is one wire with two things pressing it: the host's
    // Left/Right Alt and the on-screen keyboard's latches. Either alone is
    // enough, so the sources are OR'd rather than assigned — an assignment
    // from one source silently releases the other, which is how the panel
    // used to disable Alt for the whole session (it runs every frame).
    // `openAppleKey`/`solidAppleKey` are atomics, so no lock is needed
    // (CLAUDE.md's unlocked-Memory carve-out).
    controller->memory().setOpenAppleKey (appleKeys_.openApple());
    controller->memory().setSolidAppleKey(appleKeys_.solidApple());
}

bool MainWindow::altAppleKeysSetting() const
{
    if (!altAppleKeysLoaded_) {
        altAppleKeysLoaded_ = true;
        if (settings)
            altAppleKeysEnabled_ = settings->getBool("keyboard_alt_apple_keys", true);
    }
    return altAppleKeysEnabled_;
}

void MainWindow::setAltAppleKeysSetting(bool on)
{
    altAppleKeysLoaded_  = true;
    altAppleKeysEnabled_ = on;
    if (settings) {
        settings->setBool("keyboard_alt_apple_keys", on);
        settings->save();
    }
    // Off releases a host Alt latch that was down (it would otherwise stay
    // pressed for good); on again with an Alt held shows it again.
    applyHostAlt(hostAlt_.setSetting(on));
}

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

// MainWindow_Input — every host input on its way to the emulated machine:
// keyboard, clipboard and file paste, the Mouse Card pointer grab, mouse
// motion and buttons, the joystick/paddle poll, and file drops.
//
// Two things here are policy rather than plumbing, and both have a documented
// reason:
//
//   * The pointer grab. `MouseGrab.h` holds the policy and stays GLFW-free so
//     a headless test can link it; the token asserts below are what keep its
//     mirrored constants honest against the real GLFW ones.
//   * The keyboard latch. Left Alt and Right Alt each have TWO sources (the
//     host key and the on-screen //e keyboard), held apart and OR'd in
//     AppleKeyLatch.h — a source that assigned the wire directly released the
//     other one. Pinned by `apple_key_latch`.
//
// The keyboard latch and the paste queue own `Keyboard::mtx_`, which is why
// they are among the few things allowed to reach memory without `stateMutex`.

#include "FilePathPicker.h"
#include "Keyboard.h"
#include "MainWindow.h"
#include "MediaSource.h"
#include "PaddleMouse.h"
#include "DriveRackMount.h"
#include "BrowserFiles.h"

#include "AppleKeyLatch.h"
#include "HostAltKeys.h"
#include "EmulationController.h"
#include "JoystickInput.h"
#include "KeyChord.h"
#include "Keyboard_ImGui.h"
#include "Logger.h"
#include "Memory.h"
#include "MouseCoordinator.h"
#include "MouseGrab.h"
#include "MouseSync.h"
#include "FourPlayCard.h"
#include "FujiNetCard.h"
#include "FujiNetConfigHostClick.h"
#include "SnesMaxCard.h"
#include "PaddleInputs.h"
#include "PersistentFs.h"
#include "Pom2Theme.h"
#include "ResourcePaths.h"
#include "RomImport.h"
#include "RomStatus_ImGui.h"
#include "Settings.h"

#include "imgui.h"
#include "Utf8Path.h"
#include "hgrpaint/PaintLayout.h"   // layout::takeKeysAreText (HostAltKeys.h)
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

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
static_assert(pom2::mousepaddle::kLeft   == GLFW_MOUSE_BUTTON_LEFT);
static_assert(pom2::mousepaddle::kRight  == GLFW_MOUSE_BUTTON_RIGHT);
static_assert(pom2::mousepaddle::kMiddle == GLFW_MOUSE_BUTTON_MIDDLE);
static_assert(pom2::mousepaddle::kLeft   == ImGuiMouseButton_Left);
static_assert(pom2::mousepaddle::kRight  == ImGuiMouseButton_Right);
static_assert(pom2::mousepaddle::kMiddle == ImGuiMouseButton_Middle);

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

namespace {
// Set by onKey on a host key repeat, consumed by the onChar GLFW sends right
// after it (one MainWindow per process; UI thread only).
bool& dropRepeatChar()
{
    static bool drop = false;
    return drop;
}

}  // namespace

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
    // The character of a host key repeat: the machine repeats the key itself.
    if (dropRepeatChar()) { dropRepeatChar() = false; return; }
    if (kioskMenuOpen_ || diskSwapHold_) return;
    if (keyboardJoystick_.suppressCharacter()) return;
    if (quickSlotSwallowChar_) { quickSlotSwallowChar_ = false; return; }
    // Apple II accepts the full ASCII range (uppercase and lowercase). We
    // forward the codepoint as-is — Applesoft and the Monitor pick whichever
    // case the user typed.
    // An Alt driving an Apple key: onKey types that chord's key itself. A
    // character arriving here too is the host's composition of the same
    // press (macOS Option+[ is '{') and would type a second key.
    if (appleKeys_.hostOpen || appleKeys_.hostSolid) return;
    if (codepoint >= 0x20 && codepoint < 0x80) {
        injectAscii(static_cast<uint8_t>(codepoint));
    }
}

namespace {

// The letter the user's KEYBOARD LAYOUT prints on this key, uppercased, or 0
// when the key produces no single ASCII letter.
//
// GLFW key codes are POSITIONS on a US QWERTY board, not characters: on a
// French AZERTY keyboard GLFW_KEY_A is the key capped 'Q', GLFW_KEY_Q is
// 'A', GLFW_KEY_W is 'Z', GLFW_KEY_Z is 'W' — and the AZERTY 'M' key is
// GLFW_KEY_SEMICOLON, outside the A..Z range entirely. Deriving Ctrl-letter
// from the position therefore handed an AZERTY user Ctrl-Q when they pressed
// the key marked A, and nothing at all for M. (Ctrl-C, the one every
// Applesoft user needs, sits on the same physical key in both layouts, which
// is how this survived.)
//
// `glfwGetKeyName(key, scancode)` returns the layout's character for the key,
// independent of modifiers — that is what the `scancode` parameter of the
// callback is for. GLFW requires it on the main thread, which is where GLFW
// dispatches its own callbacks, so onKey satisfies that by construction.
//
// EMSCRIPTEN: `glfwGetKeyName` is one of the entry points Emscripten's GLFW
// port implements as an `abort()` stub, and this function is reached on
// EVERY Ctrl+key — so the browser build killed the whole session the first
// time anyone pressed Ctrl-C in Applesoft. Skipped there; a null name means
// the US-positional fallback, which is what the browser had before layout
// awareness existed.
//
// The classification itself lives in KeyChord.h so a test can drive it (the
// layouts that broke it are not ones CI has). In particular, a key that HAS
// a name which is not a letter now yields 0 rather than the US letter at
// that position: AZERTY's ',' sits where QWERTY has M, and the old fallback
// turned Ctrl+',' into Ctrl-M = RETURN.
char layoutLetter(int key, int scancode)
{
#ifdef __EMSCRIPTEN__
    (void)scancode;
    return pom2::keychord::letterFromKeyName(nullptr, key);
#else
    return pom2::keychord::letterFromKeyName(glfwGetKeyName(key, scancode), key);
#endif
}

}  // namespace

void MainWindow::onKey(int key, int scancode, int action, int mods)
{
    // AKD is a level, not the strobe. Observe releases before early returns;
    // modifiers and emulator function keys are not Apple II character keys.
    // Keys the Apple keyboard HAS: the any-key-down line ($C010 bit 7) is
    // wired to its matrix, so a host key with no Apple counterpart — Insert,
    // Home, End, Page Up/Down — must not raise it, and the ISO <> key, which
    // types a character, must (bug hunt 2026-10-23).
    const bool characterKey =
        (key >= GLFW_KEY_SPACE && key <= GLFW_KEY_GRAVE_ACCENT) ||
        key == GLFW_KEY_WORLD_1 || key == GLFW_KEY_WORLD_2 ||
        (key >= GLFW_KEY_ESCAPE && key <= GLFW_KEY_UP && key != GLFW_KEY_INSERT) ||
        (key >= GLFW_KEY_KP_0 && key <= GLFW_KEY_KP_EQUAL);
    if (characterKey && action == GLFW_RELEASE)
        controller->memory().setKeyHeld(static_cast<uint16_t>(key), false);

    // Before AKD and character injection. onChar is a separate GLFW event:
    // a consumed X/Z must suppress that event as well as this key event.
    keyboardJoystick_.setActive(keyboardJoystickAllowed());
    if (keyboardJoystick_.key(key,
            pom2::KeyboardJoystick::control(key, layoutLetter(key, scancode)),
            action != GLFW_RELEASE, action == GLFW_REPEAT,
            (mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER)) != 0)) {
        if (characterKey)
            controller->memory().setKeyHeld(static_cast<uint16_t>(key), false);
        return;
    }

    // Open-Apple / Solid-Apple are read by the IIe/IIc/IIc+ firmware via
    // $C061/$C062 bit 7 — [B] Apple IIe Technical Reference Manual (1985),
    // ch. 2 "Switch Inputs", Table 2-12: switch inputs 0 / 1, "permanently
    // connected" to the Apple keys (OCR text); [D] MAME apple2e.cpp:2157-2169
    // @ b76d72b2 (the same lines through d0e8fc89; 2148-2160 @ mame0287 —
    // docs/audits/parite-apple2e-2026-11-01.md) — and the firmware itself
    // decides cold-reboot vs self-test on Ctrl+Reset. We just source the
    // bits; observe both press and release so the firmware sees the key
    // released after Reset like on real hardware.
    // Through `applyHostAlt()` → `pushAppleKeys()`, never straight to
    // Memory: the on-screen keyboard presses the same two wires.
    //
    // What a host Alt publishes is `hostAlt_`'s (HostAltKeys.h, driven by a
    // test): physically down, not Windows / Linux AltGr, the setting
    // `keyboard_alt_apple_keys` on (default; off, the Apple keys come only
    // from the on-screen //e keyboard), and the user not TYPING TEXT — a
    // macOS AZERTY Option types { } [ ] | there and pressed fire. The typing
    // state is set once a frame (pollJoystickAndPushToMemory); a reset by
    // key publishes the physical Alts first (F11 / F12 below).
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
                                    mods, pom2::keychord::hostIsWindows()));
        return;
    }
    // Linux AltGr (KeyChord.h rightAltIsLevel3): the Right Alt is a text
    // modifier, not Solid-Apple — release PB1 and let the composed character
    // through onChar.
    if (action == GLFW_PRESS) {
        applyHostAlt(hostAlt_.onKeyPress(key, mods, pom2::keychord::hostIsWindows()));
        shiftedChars_.notePress(key, mods);
    }

    if (key == GLFW_KEY_F2) {
        if (action == GLFW_PRESS && !diskSwapHold_ &&
            !(mods & (GLFW_MOD_SHIFT | GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER)))
            openDiskSwap();
        return;
    }
    if (diskSwapHold_) return;

    // Ctrl+Alt+G toggles the Mouse Card pointer capture. Placed above every
    // other branch — including the kiosk-menu gate below — for the same
    // reason F10/F11/F12 are routed unconditionally: a captured pointer with
    // no reachable way out is a trap. PRESS only, so holding the chord can't
    // flip capture ~30×/s on auto-repeat. Note the Left-Alt half also sets
    // Open-Apple (handled above, and cleared when the user lifts it) — the
    // guest sees a modifier press it would have seen anyway.
    // Tested before the Ctrl-letter path further down, which would otherwise
    // also inject Ctrl-G ($07) into the keyboard latch.
    //
    // Not on Windows AltGr: there Ctrl+Alt IS AltGr, so AltGr+G (a legal way
    // to type a character on several layouts) grabbed the pointer — from
    // inside an ImGui text field, since this chord is routed unconditionally.
    const bool chordOk = pom2::keychord::chordMayFire(
        mods, hostAlt_.rightAltDown(), pom2::keychord::hostIsWindows());
    if (chordOk && pom2::mousegrab::isFullscreenChord(key, mods)) {
        if (action == GLFW_PRESS) {
            if (!kiosk_) {
                setKioskModeRuntime(true);
                setMouseGrab(true);
            } else {
                // The kiosk exit releases the grab before restoring the
                // window, just as it does for F10 and Ctrl+Alt+F.
                setKioskModeRuntime(false);
            }
        }
        return;
    }
    if (chordOk && pom2::mousegrab::isToggleChord(key, mods)) {
        if (action == GLFW_PRESS) toggleMouseGrab();
        return;
    }

    // Ctrl+Alt+F — the second GUI ⇄ kiosk toggle, alongside F10. Sits with
    // Ctrl+Alt+G above every other branch for the same two reasons: leaving
    // kiosk must ALWAYS work, and the chord has to be tested before the
    // Ctrl-letter path further down or it would also inject Ctrl-F ($06)
    // into the keyboard latch. Matched on either Alt and regardless of
    // Shift/Super (GLFW folds both Alts into GLFW_MOD_ALT), so a stray
    // modifier can never strand a full-screen session. PRESS only: on
    // GLFW_REPEAT a held chord would flip full-screen ⇄ windowed ~30×/s,
    // each flip doing a window-monitor change AND a synchronous
    // settings->save() to disk.
    //
    // Why a second binding at all: F10 is claimed by the window manager on
    // several desktops (GNOME/KDE open the focused window's menu with it),
    // where it never reaches GLFW. A chord in the same family as Ctrl+Alt+G
    // is reachable everywhere.
    if (chordOk && key == GLFW_KEY_F &&
        (mods & GLFW_MOD_CONTROL) && (mods & GLFW_MOD_ALT)) {
        if (action == GLFW_PRESS) toggleKioskMode();
        return;
    }

    // Quick save / load: Ctrl+Alt(+Shift)+digit (KeyChord.h quickSlotChord —
    // never AltGr, never while a text field is being typed in). Consumed, so
    // the digit and Ctrl never reach the guest; PRESS only.
    {
        using QK = pom2::keychord::QuickSlotKey;
        // Windows makes left Ctrl + left Alt an AltGr for the CHARACTER: on
        // AZERTY the chord's digit also arrives in onChar as @ # { [ … — the
        // one after a consumed chord is dropped. Any other key clears it
        // (macOS and Linux send no character with Ctrl held).
        if (action != GLFW_RELEASE &&
            !(key >= GLFW_KEY_LEFT_SHIFT && key <= GLFW_KEY_RIGHT_SUPER))
            quickSlotSwallowChar_ = false;
        const auto quick = pom2::keychord::quickSlotChord(
            key, mods, hostAlt_.rightAltDown(), pom2::keychord::hostIsWindows(),
            ImGui::GetIO().WantTextInput);
        if (quick.action != QK::None) {
            if (action != GLFW_RELEASE) quickSlotSwallowChar_ = true;   // a held chord repeats its character
            if (action == GLFW_PRESS) {
                const auto what = quick.action == QK::Save     ? pom2::QuickSlots::Action::Save
                                : quick.action == QK::Load     ? pom2::QuickSlots::Action::Load
                                : quick.action == QK::SaveNew  ? pom2::QuickSlots::Action::SaveNew
                                                               : pom2::QuickSlots::Action::UndoLoad;
                runQuickSlot(what, quick.slot);
            }
            return;
        }
    }

    const bool plainFunctionKey = action == GLFW_PRESS &&
        !(mods & (GLFW_MOD_SHIFT | GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER));
    if (key == GLFW_KEY_F3) {
        if (plainFunctionKey && (!kioskMenuOpen_ || kioskPage_ == KioskPage::Keys))
            toggleMachinePause();
        return;
    }
    if (key == GLFW_KEY_F4) {
        if (plainFunctionKey) controller->toggleNormalSpeed();
        return;
    }
    // Saving the Apple II screen is also useful while an overlay is open.
    // Press only: each capture demodulates one frame and writes a PNG.
    if (key == GLFW_KEY_F9) {
        if (action == GLFW_PRESS) saveScreenshot();
        return;
    }

    // Kiosk menu open: its arrows/Enter/Esc fallbacks are polled with
    // ImGui::IsKeyPressed and the menu window never captures the keyboard,
    // so everything below would double-deliver — Enter on the key band
    // would send the cell AND inject $0D, Esc would close the menu AND
    // type $1B into the game on resume.
    if (kioskMenuOpen_) {
        // F10 still leaves kiosk with the in-kiosk menu open — the user
        // must always have a way back to the GUI. (Ctrl+Alt+F is handled
        // above, so it works here too.)
        if (key == GLFW_KEY_F10 && action == GLFW_PRESS) toggleKioskMode();
        return;
    }
    // A held key repeats in the MACHINE, on the beam's clock (Keyboard.h
    // § Auto-repeat — the //e's and //c's encoders; a ][ / ][+ does not
    // repeat). The host's repeat runs on the host's clock, which the speed
    // menu does not scale: dropped for every key routed to the machine, and
    // so is the character the host composes with it (onChar).
    if (action == GLFW_REPEAT && characterKey) { dropRepeatChar() = true; return; }
    dropRepeatChar() = false;
    if (action != GLFW_PRESS && action != GLFW_REPEAT) return;
    // Windows AltGr disqualifies Ctrl here (AltGr+E on QWERTZ typed $05
    // instead of "€"); an Open-/Solid-Apple Alt does not. Every Ctrl+Alt
    // chord POM2 owns is matched above and has returned.
    const bool ctrl = pom2::keychord::isCtrlLetter(
        mods, hostAlt_.rightAltDown(), pom2::keychord::hostIsWindows());

    // Both host shortcuts below match on the LAYOUT's letter, like the
    // Ctrl-letter path at the bottom of this function: the user presses the
    // key marked V (resp. P) on their own keyboard, wherever GLFW thinks
    // that position is.
    const char ctrlLetter = ctrl ? layoutLetter(key, scancode) : 0;

    // Ctrl-V intercepts the host shortcut: paste system clipboard into
    // the Apple II keyboard buffer rather than injecting raw $16. The
    // Apple II's own Ctrl-V (rarely used) is reached from the clickable
    // //e keyboard panel: latch CONTROL, click V. NOT from the Edit menu —
    // that menu only carries the host clipboard actions (paste from
    // clipboard / from file / cancel). Ctrl-Shift-V is unmapped and free if
    // a future version wants a direct chord.
    if (ctrlLetter == 'V') {
        // PRESS only, like F9-F12 below: on GLFW_REPEAT a held Ctrl+V queued
        // the clipboard again ~30×/s up to the FIFO cap, typing a BASIC
        // listing in several times over (bug hunt 2026-10-23).
        if (action == GLFW_PRESS) pasteFromClipboard();
        return;
    }

    // Ctrl+Shift+P opens the command palette. Shift is what keeps it off the
    // Apple II's Ctrl-P ($10) — which CP/M under the SoftCard uses for printer
    // echo, so plain Ctrl-P must keep reaching the guest.
    if (ctrlLetter == 'P' && (mods & GLFW_MOD_SHIFT)) {
        openCommandPalette();
        return;
    }

    if (characterKey) controller->memory().setKeyHeld(static_cast<uint16_t>(key), true);
    switch (key) {
        case GLFW_KEY_ENTER:        // fallthrough — main + numpad Enter both
        case GLFW_KEY_KP_ENTER:     injectAscii(0x0D); break;
        // Backspace is the Apple's ← ($08): the key every Apple II edits a
        // line with. The //e and //c ALSO have a DELETE key ($7F, top right
        // of their keyboards — AppleWorks erases left with it); the host's
        // forward-Delete (fn+delete on a Mac) types it. A ][ / ][+ has no
        // such key, and gets nothing (bug hunt 2026-10-23).
        case GLFW_KEY_BACKSPACE:    injectAscii(0x08); break;
        case GLFW_KEY_DELETE:
            if (pom2::profileConfig(activeProfile).iieMode) injectAscii(0x7F);
            break;
        case GLFW_KEY_LEFT:         injectAscii(0x08); break;
        case GLFW_KEY_RIGHT:        injectAscii(0x15); break;
        case GLFW_KEY_UP:           injectAscii(0x0B); break;
        case GLFW_KEY_DOWN:         injectAscii(0x0A); break;
        case GLFW_KEY_ESCAPE:       injectAscii(0x1B); break;
        case GLFW_KEY_TAB:          injectAscii(0x09); break;
        case GLFW_KEY_F1:
            if (plainFunctionKey && !kiosk_) openShortcutHelp();
            break;
        // F10 = GUI <-> kiosk (Ctrl+Alt+F does the same, handled above).
        // "Full screen" in the GUI IS kiosk mode:
        // exclusive full-screen with the chrome-free render path. The
        // machine keeps running across the switch (no snapshot needed —
        // kiosk touches only windowing / rendering / settings-writes).
        // PRESS only: this switch also runs for GLFW_REPEAT, and holding
        // F10 would otherwise flip full-screen ⇄ windowed ~30×/s, each
        // entry doing a window-monitor change AND a synchronous
        // settings->save() to disk.
        case GLFW_KEY_F10:
            if (action == GLFW_PRESS) toggleKioskMode();
            break;
        // Both resets are PRESS only for the same reason as F10/F9: a held
        // key repeats, and re-vectoring the CPU through $FFFC ~30×/s means
        // the machine can never get past its reset handler — the user sees a
        // frozen screen for as long as the key is down, and (on F12) a wiped
        // register file each time.
        // The held Alts are published FIRST, on this thread (atomics, no
        // lock): Open-Apple + Ctrl-Reset is the //e cold boot, Solid-Apple +
        // Ctrl-Reset its self-test, and the ROM's RESET handler reads
        // $C061 / $C062 — from the Debugger's text fields too, where typing
        // otherwise keeps them up (HostAltKeys::onReset).
        case GLFW_KEY_F11:
            if (action == GLFW_PRESS) {
                applyHostAlt(hostAlt_.onReset());
                controller->softReset();
            }
            break;
        case GLFW_KEY_F12:
            if (action == GLFW_PRESS) {
                applyHostAlt(hostAlt_.onReset());
                controller->hardReset();
            }
            break;
        default:
            // Ctrl-A..Ctrl-Z generate $01..$1A — these matter for Applesoft
            // (Ctrl-C breaks out of a running program, Ctrl-G beeps, etc.).
            // The letter comes from the LAYOUT, not the key position: see
            // layoutLetter() above.
            if (ctrl) {
                if (const char c = layoutLetter(key, scancode)) {
                    injectAscii(static_cast<uint8_t>(c - 'A' + 1));
                } else {
                    // Ctrl+@ [ \ ] ^ _ → $00 $1B $1C $1D $1E $1F (IIe Tech
                    // Ref table 2-3): GLFW sends no character below $20.
#ifdef __EMSCRIPTEN__
                    const char* name = nullptr;
#else
                    const char* name = glfwGetKeyName(key, scancode);
#endif
                    const int code = pom2::keychord::ctrlPunctCode(name, key);
                    if (code >= 0) injectAscii(static_cast<uint8_t>(code));
                    if (code == 0x1E) noteVidHdControlPanelKey();   // a VidHD's Ctrl-6 (opt-in)
                }
            } else if (appleKeys_.hostOpen || appleKeys_.hostSolid) {
                // Open/Solid-Apple + key: no char callback comes for it (see
                // appleChordChar), so the key is typed here, from the layout.
#ifdef __EMSCRIPTEN__
                const char* name = nullptr;
#else
                const char* name = glfwGetKeyName(key, scancode);
#endif
                if (const char c = pom2::keychord::appleChordChar(
                        name, key, (mods & GLFW_MOD_SHIFT) != 0, shiftedChars_.shifted(key)))
                    injectAscii(static_cast<uint8_t>(c));
            }
            break;
    }
}

void MainWindow::pasteFromClipboard()
{
    const char* clip = ImGui::GetClipboardText();
    if (!clip || !*clip) {
        tapeStatusMessage = "Paste: clipboard is empty";
        tapeStatusUntil   = lastFrameTime + 3.0;
        return;
    }
    std::string text = clip;
    if (pasteAutoUppercase) {
        for (char& c : text) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
    }
    // Say when the clipboard did not fit. pasteText caps at kPasteMaxChars
    // and the count alone does not read as a truncation — the file-paste path
    // has said "(file truncated)" all along, and a half-pasted BASIC listing
    // that stops mid-line with no word about why is a bug report waiting to
    // happen.
    // Asked of the paste itself (lastPasteFull), not by comparing counts: CR
    // LF and multi-byte characters make fewer characters than bytes.
    // Measured AFTER the push, against the FREE ROOM rather than the cap:
    // `Keyboard::pushChars` caps on the LIVE queue
    // (`kPasteMaxChars - (queue + keyReady)`), so while a long paste is still
    // draining — 4000 bytes in flight is ordinary for a BASIC listing at the
    // ROM's poll rate — a second Ctrl-V dropped most of its characters and
    // still reported "N chars queued" with no truncation note. The dropping
    // is the documented DoS guard; only the message was wrong.
    const size_t queued = controller->memory().pasteText(text);
    const bool truncated = controller->memory().lastPasteFull();
    char buf[128];
    std::snprintf(buf, sizeof(buf), "Paste: %zu chars queued from clipboard%s",
                  queued, truncated ? " (clipboard truncated)" : "");
    tapeStatusMessage = buf;
    tapeStatusUntil   = lastFrameTime + 4.0;
}

void MainWindow::pasteFromFile(const std::string& path)
{
    std::ifstream f(pom2::fsPath(path));
    if (!f) {
        tapeStatusMessage = "Paste: cannot open " + path;
        tapeStatusUntil   = lastFrameTime + 4.0;
        return;
    }
    std::string text;
    text.resize(Memory::kPasteMaxChars);
    f.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<size_t>(f.gcount()));
    const bool truncated = f.peek() != std::char_traits<char>::eof();
    // The cap can cut a multi-byte UTF-8 character in half, and pasteText
    // judges well-formedness for the whole buffer: one cut sequence turned
    // every "é" of a 4 KB file into Apple high-ASCII, "C)" (bug hunt
    // 2026-10-23). Back off to the last character boundary.
    if (truncated) pom2::trimUtf8Tail(text);
    if (pasteAutoUppercase) {
        for (char& c : text) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
    }
    const size_t queued = controller->memory().pasteText(text);
    // Two independent truncations: the file was longer than the cap (above),
    // or the live queue had no room for what we read (same reason as the
    // clipboard path). Either one has to be reported.
    const bool queueFull = controller->memory().lastPasteFull();
    char buf[160];
    std::snprintf(buf, sizeof(buf), "Paste: %zu chars%s from %s", queued,
                  (truncated || queueFull) ? " (truncated)" : "", path.c_str());
    tapeStatusMessage = buf;
    tapeStatusUntil   = lastFrameTime + 4.0;
}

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
    if (on && !kiosk_ && !mouseCoordinator_->capture().plugged()) {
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

void MainWindow::onWindowFocus(bool focused)
{
    inputWindowFocused_ = focused;
    if (!focused) {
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
            (void)mouseCoordinator_->routeHost(mouseAppleX, mouseAppleY, false);
        }
    }
}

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

void MainWindow::renderPasteFileDialog()
{
    if (showPasteFileDialog) {
        ImGui::OpenPopup("Paste from file");
        showPasteFileDialog = false;
    }
    if (ImGui::BeginPopupModal("Paste from file", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
#ifdef __EMSCRIPTEN__
        if (ImGui::Button("Choose text file..."))
            pom2::chooseBrowserFile(pom2::BrowserFileKind::Text);
        ImGui::TextUnformatted(pasteDialogPath.empty() ? "Choose an Applesoft listing or text file." : "Text file selected.");
        ImGui::TextUnformatted("Up to 4096 characters are queued; longer files report truncation.");
#else
        ImGui::TextUnformatted("Path to a text file (Applesoft listing, etc.)");
        pom2::filePathInput("##PastePath", pasteDialogPath);
        pom2::browseFilePath(false, "Paste from file", "txt,bas", pasteDialogPath);
#endif
        ImGui::Checkbox("Auto-uppercase", &pasteAutoUppercase);
        ImGui::Separator();
        if (ImGui::Button("Paste", ImVec2(120, 0))) {
            if (!pasteDialogPath.empty()) pasteFromFile(pasteDialogPath);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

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

void MainWindow::onFileDrop(int count, const char** paths, bool atPointer)
{
    if (count <= 0 || !paths) return;
    // A recording of host input is played, not mounted.
    for (int i = 0; i < count; ++i)
        if (paths[i] && std::filesystem::u8path(paths[i]).extension() == ".pom2rec") {
            (void)playInputRecordingFile(paths[i]);
            return;
        }
    // An AY tune (.pt3/.vgm/.vgz/.ym) goes to Tools > AY Keyboard, which plays
    // it on its own chips: it is no disk, and nothing to mount or boot.
    if (routeAyTuneDrop(count, paths)) return;
    // A font (.ttf/.ttc/.otf/.bdf) goes to the Paint editor's Text tool; a
    // picture too, when dropped on that editor showing its Text tool.
    if (routePaintFontDrop(count, paths, atPointer)) return;
    // A .po/.hdv/.2mg dropped ON the ADTPro Server window is a volume to serve.
    if (routeAdtProDrop(count, paths, atPointer)) return;
    if (atPointer && window) {
        double x = 0, y = 0;
        glfwGetCursorPos(window, &x, &y);
        driveRackDropPosition_ = ImVec2(static_cast<float>(x), static_cast<float>(y));
        // The drive hits are gated on ImGui's hover, and ImGui learns the
        // pointer only from GLFW's cursor events — which an OS drag into an
        // unfocused window does not send. With a stale position no drive was
        // "hovered", the drop fell through to insert-AND-BOOT and rebooted
        // the machine. Feed the drop point, as the cursor callback would.
        ImGui::GetIO().AddMousePosEvent(driveRackDropPosition_.x,
                                        driveRackDropPosition_.y);
        driveRackPendingDrop_.clear();
        for (int i = 0; i < count; ++i) if (paths[i]) driveRackPendingDrop_.emplace_back(paths[i]);
        return; // Resolve against this frame's visible drive images, after rendering.
    }
    // Boot the first image whose extension/size we recognise; skip the
    // rest (a single Apple II has one boot path). insertAndBootImage takes
    // the state lock itself and must run on the UI thread — the GLFW drop
    // callback fires inside glfwPollEvents(), which the render loop drives,
    // so we are on that thread here.
    // The first archive that would not open, and why: a .gz that failed its
    // CRC used to fall through to the ROM import and be refused as "not a
    // disk image ... or one inside a .zip or a .gz", the reason lost.
    std::string archivePath, archiveError;
    for (int i = 0; i < count; ++i) {
        if (!paths[i]) continue;
        const std::string path = paths[i];
        // A .zip may be a disk (POM2 opens it) or a MAME romset (the ROM
        // import below): a zip holding no disk image falls through.
        if (pom2::needsMediaResolve(path)) {
            const auto got = pom2::resolveMediaSource(path, pom2::mediaCacheDir());
            if (!got.ok) {
                if (archiveError.empty()) { archivePath = path; archiveError = got.error; }
                pom2::log().info("Drop", path + ": not opened as a disk: " + got.error);
                continue;
            }
        } else if (classifyDiskForSlot(path) == DiskSlotClass::Unknown) {
            continue;
        }
        std::string err;
        if (insertAndBootImage(path, err)) {
            tapeStatusMessage = "Dropped + booted: " +
                pom2::utf8(pom2::fsPath(path).filename());
            pom2::log().info("Drop", "booted dropped image: " + path);
        } else {
            tapeStatusMessage = "Drop failed: " + err;
            pom2::log().warn("Drop", "dropped image rejected: " + err);
            showDiskRefusal(path, err);
        }
        tapeStatusUntil = lastFrameTime + 4.0;
        return;
    }
    // No disk image. The most common other drop is a ROM dump or a MAME
    // romset .zip: identify it by content and install it under the name
    // POM2 probes (RomImport.h) — a file that matches no catalogued dump is
    // left alone and falls through to the refusal below.
    {
        std::vector<std::filesystem::path> roms;
        for (int i = 0; i < count; ++i)
            if (paths[i] && pom2::romImportCandidate(pom2::fsPath(paths[i]))) roms.emplace_back(paths[i]);
        if (!roms.empty()) {
            const pom2::RomImportResult r =
                pom2::importRoms(roms, pom2::writableRomsDir());
            if (!r.items.empty()) {
                pom2::markPersistentStateDirty();
                tapeStatusMessage = r.summary;
                tapeStatusUntil   = lastFrameTime + 8.0;
                // The panel's rescan calls romsMayHaveChanged too; with the
                // panel never opened, nothing else would.
                if (romStatusPanel) romStatusPanel->noteImport(r.summary);
                else                romsMayHaveChanged();
                return;
            }
        }
    }
    // Nothing usable in the drop — tell the user rather than silently
    // ignoring it, and say why in the dialog every refusal uses.
    tapeStatusMessage =
        "Dropped file is neither a disk image "
        "(.dsk/.do/.d13/.po/.nib/.nb2/.woz/.moof/.hdv/.2mg) nor a known ROM dump";
    tapeStatusUntil = lastFrameTime + 4.0;
    if (!archiveError.empty()) {
        tapeStatusMessage = "Drop failed: " + archiveError;
        showDiskRefusal(archivePath, pom2::explainMediaSourceRefusal(archivePath, archiveError));
        return;
    }
    for (int i = 0; i < count; ++i)
        if (paths[i]) { showDiskRefusal(paths[i], pom2::explainUnknownDisk(paths[i])); break; }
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

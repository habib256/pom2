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

#pragma once

// HostAltKeys — when the host's Left / Right Alt press Open- / Solid-Apple.
//
// One concern: the HOST half of $C061 / $C062 bit 7 (`AppleKeyLatch.h` holds
// the two sources apart; this decides what the host source publishes). GLFW-
// and ImGui-free, so every ordering of the events below can be driven by a
// test (`tests/key_chord_policy_test.cpp`) — same contract as `MouseGrab.h`.
//
// [B] Apple IIe Technical Reference Manual (1985 ed., archive.org item
//     Apple_IIe_Technical_Reference_Manual), ch. 2 "Switch Inputs", about
//     p. 41 by the OCR page markers (OCR text; page image not checked):
//     "Switch 0 and switch 1 are permanently connected to the [Open-Apple]
//     and [Solid-Apple] keys on the keyboard"; Table 2-12 puts switch inputs
//     0 / 1 at $C061 / $C062. So a program reads the Apple keys as the PB0 /
//     PB1 fire buttons, and a host Alt pressed by mistake is a button press.
//
// THE RULE. An Apple key the guest sees is
//
//     published = Alt physically down
//              && this press is an Apple key (not Windows AltGr, not a
//                 Right Alt proven to be Linux AltGr)
//              && keyboard_alt_apple_keys
//              && (the user is not TYPING TEXT || the Alt was down at a reset)
//
// "Typing text" is `typingText()` below: an ImGui text field is active
// (io.WantTextInput) or an editor declared this frame that its keys are text
// (`hgrpaint::layout::keysAreText`). On a macOS AZERTY layout Option types
// [ ] { } | \ ~, and each of them pressed fire in the running program.
//
// NOT ImGui's WantCaptureKeyboard (the 2026-12-05 morning form): it is also
// true while the left mouse button is held on ANY ImGui window — the Apple II
// Screen and the kiosk window included, because ImGui::Image has no item id
// and the click goes through StartMouseMovingWindow, which sets ActiveId even
// on a NoMove window — and for any active widget or open modal. A mouse
// program's Open-Apple + click then saw the key released under the click.
//
// The state is LEVEL-driven, not edge-driven: leaving the typing state with
// an Alt still held publishes it again on the next frame (macOS sends no
// auto-repeat for a modifier, so waiting for a new press left it up), and a
// reset requested by key or by the on-screen RESET publishes the physical
// Alts BEFORE the reset is issued — Open-Apple + Ctrl + Reset (the //e cold
// boot) and Solid-Apple + Ctrl + Reset (the self-test) work from the
// Debugger's text fields too. That reset hold lasts until the Alt is
// released, so the ROM's RESET handler reads it whenever it gets there.
//
// Every entry point returns the two levels to push and whether either
// changed; the caller pushes only on a change (`AppleKeyLatch` +
// `MainWindow::pushAppleKeys`, the path input recording taps), so a level
// that did not move creates no input event.

#include "KeyChord.h"

namespace pom2 {
namespace hostalt {

/// The caller's predicate, held here so a test pins it: text is being typed
/// when an ImGui text field is active (`io.WantTextInput`) or an editor said
/// this frame that its keys are text. Deliberately NOT WantCaptureKeyboard
/// (header comment): a mouse button held on the Apple II screen is not
/// typing.
constexpr bool typingText(bool wantTextInput, bool editorKeysAreText)
{
    return wantTextInput || editorKeysAreText;
}

/// The host Alt source of Open- / Solid-Apple.
class HostAltKeys {
public:
    /// The two host levels after an event, and whether either moved.
    struct Levels {
        bool open    = false;
        bool solid   = false;
        bool changed = false;
    };

    /// `keyboard_alt_apple_keys`. Off releases a held Alt's key; on again
    /// with an Alt still held publishes it.
    Levels setSetting(bool on) { setting_ = on; return publish(); }

    /// A Left / Right Alt event (GLFW press, repeat or release). `mods` are
    /// the event's own modifier bits: a Windows Right Alt that arrives with
    /// CONTROL is AltGr (keychord::altDrivesAppleKeys) and never an Apple
    /// key for the length of that press. A release ends the press, its reset
    /// hold and — for the Right Alt — a Linux AltGr proof.
    Levels onAlt(bool rightAlt, bool down, int mods, bool hostIsWindows)
    {
        Alt& a = rightAlt ? right_ : left_;
        if (down && !a.down) {
            // The setting is applied live in publish(), not here.
            a.appleKey = keychord::altDrivesAppleKeys(mods, /*settingEnabled=*/true,
                                                     hostIsWindows, rightAlt);
        } else if (!down) {
            a.appleKey  = false;
            a.resetHold = false;
            if (rightAlt) rightLevel3_ = false;
        }
        a.down = down;
        return publish();
    }

    /// A non-modifier key PRESS that reached the machine's key path: with
    /// the Right Alt held and no ALT bit it proves that Right Alt is Linux
    /// AltGr (keychord::rightAltIsLevel3) — off Solid-Apple until released.
    Levels onKeyPress(int key, int mods, bool hostIsWindows)
    {
        if (keychord::rightAltIsLevel3(key, mods, right_.down, hostIsWindows))
            rightLevel3_ = true;
        return publish();
    }

    /// Once a frame: is the user typing text now? (`typingText` above.)
    Levels onFrame(bool typing) { typing_ = typing; return publish(); }

    /// A reset requested by key (F11 / F12) or by the on-screen RESET, called
    /// BEFORE the reset is issued: each Alt physically down is published
    /// whatever the typing state, and stays so until it is released.
    Levels onReset()
    {
        left_.resetHold  = left_.down;
        right_.resetHold = right_.down;
        return publish();
    }

    /// The host window lost the focus: its key state is unknown from here
    /// on (desktop GLFW synthesises the releases too; this is idempotent).
    Levels onFocusLost()
    {
        left_ = Alt{};
        right_ = Alt{};
        rightLevel3_ = false;
        return publish();
    }

    /// The Right Alt is physically down — the AltGr tests of the Ctrl+Alt
    /// chords need it, because GLFW's `mods` folds both Alts into one bit.
    bool rightAltDown() const { return right_.down; }
    /// What the guest is shown now.
    bool openApple()  const { return open_; }
    bool solidApple() const { return solid_; }

private:
    struct Alt {
        bool down      = false;   ///< physically held
        bool appleKey  = false;   ///< this press may be an Apple key (not AltGr)
        bool resetHold = false;   ///< down at a reset: published while typing
    };

    bool published(const Alt& a) const
    {
        return a.down && a.appleKey && setting_ && (!typing_ || a.resetHold);
    }

    Levels publish()
    {
        const bool open  = published(left_);
        const bool solid = published(right_) && !rightLevel3_;
        Levels l{open, solid, open != open_ || solid != solid_};
        open_ = open;
        solid_ = solid;
        return l;
    }

    Alt  left_, right_;
    bool rightLevel3_ = false;    ///< Right Alt proven to be Linux AltGr
    bool setting_     = true;     ///< keyboard_alt_apple_keys
    bool typing_      = false;
    bool open_        = false;    ///< published Open-Apple
    bool solid_       = false;    ///< published Solid-Apple
};

}  // namespace hostalt
}  // namespace pom2

// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// MousePaddleButtons — the host mouse BUTTONS as the game port's push-buttons
// PB0 / PB1 / PB2 ($C061-$C063), for a desk with no game controller
// (GitHub issue #26).
//
// One concern: deciding, frame by frame, which host mouse button holds which
// game-port button down. Reading the mouse (ImGui) and writing the result to
// Memory live in `MainWindow::pollJoystickAndPushToMemory`; this header only
// answers the questions, so the rules stay pinnable by a headless test that
// links no windowing stack (`tests/mouse_paddle_buttons_test.cpp`) — the same
// contract as `MouseGrab.h` and `KeyChord.h`.
//
// WHICH WIRE. The buttons go to the GAME-PORT side of PB0-PB2
// (`PaddleInputs::setPaddleButton`, OR'd there with the pad's buttons and the
// keyboard joystick's), not to `AppleKeyLatch.h`. The two meet on the same
// $C061/$C062 bit 7 on a //e, but they are not the same input:
//   • a ][ / ][+ has no Apple keys — `PaddleInputs::button0(iiPlus)` ignores
//     the Apple-key side there — while its PB0 / PB1 are exactly what a
//     paddle's fire button presses. A mouse standing in for the paddle's
//     button must reach a ][+ game; through the Apple-key latch it never
//     would.
//   • `game_port_connected = off` says nothing is plugged into the game port,
//     so the //e reads the game-port side as released and a ][+ reads it as
//     its floating pull-downs — the mouse, standing in for a controller, has
//     to obey that too, and on the game-port side it does for free.
//   • PB2 has no Apple key at all; the game-port side carries it (with
//     `button_[2]`'s grounding convention, PaddleInputs.h).
// Each frame the game-port side gets ONE write of the OR of every source, so
// no source can release another — the property AppleKeyLatch.h exists for is
// kept by construction.
//
// WHEN. The buttons are paddle buttons only when all of this holds:
//   • the setting allows it: `On`, or `Auto` with no game controller plugged
//     (the reporter's case) — or with "Mouse drives paddles 0/1" on, where
//     the mouse IS the paddle, so its buttons are the paddle's (that option
//     always pressed PB0/PB1; `Auto` keeps it doing so);
//   • the pointer is NOT captured: captured, every click belongs to the
//     Mouse Card / //c mouse (MouseGrab.h);
//   • the guest has NOT switched an emulated mouse on (the firmware's mode
//     bit 0). On a //e PB0 / PB1 are also Open- / Solid-Apple, and a mouse
//     program reads Open-Apple+click as a modified click (extend a
//     selection): pressing PB0 on every click would turn every click into
//     one. So while a mouse program runs the buttons are the mouse's, even
//     uncaptured — and a paddle game, which never turns the mouse on, gets
//     them with a Mouse Card in the slot (the default map has one in slot 4);
//   • nothing else owns the game port this frame (kiosk menu, SNES MAX).
// And per PRESS: a press counts only if it BEGAN on the Apple II screen —
// ImGui's z-order-aware hover verdict, never a rect test (MouseGrab.h
// `Context::screenHovered` says why). A click on a panel, a menu drawn over
// the screen, or a drag that starts on a panel and crosses into the screen
// is not fire. A press that began on the screen stays down until RELEASED,
// even if the pointer leaves the screen meanwhile: in "Mouse drives paddles"
// the pointer runs off the edge to hold the knob at its stop, and a fire
// button that let go there would be a bug. If the feature turns off while a
// button is held (capture, a mouse program, the menu), the press is dropped
// and does not come back until a new press.
//
// WHICH BUTTON. Left → PB0 and right → PB1 by default; PB2 unmapped (it is
// the //e Shift-key mod's wire and a pad's third button, and few games read
// it). Each PB can take none / left / right / middle. The MIDDLE button is
// the pointer-capture toggle whenever a Mouse Card is plugged (MouseGrab.h)
// and pans the camera under the 3D voxel view; those jobs win, so with
// either present a middle mapping stays inert rather than firing PB-n AND
// capturing the pointer on the same click. With no Mouse Card a middle click
// toggles nothing, and a middle mapping works. A button may feed two PBs.

#ifndef POM2_MOUSE_PADDLE_BUTTONS_H
#define POM2_MOUSE_PADDLE_BUTTONS_H

#include <array>
#include <cstdint>
#include <string_view>

namespace pom2::mousepaddle {

enum class Mode : uint8_t { Off, Auto, On };

// Host mouse buttons, numbered as GLFW / ImGui number them (left 0, right 1,
// middle 2; MainWindow_JoystickInput.cpp static_asserts the GLFW tokens). kNone = an
// unmapped PB.
inline constexpr int kNone   = -1;
inline constexpr int kLeft   = 0;
inline constexpr int kRight  = 1;
inline constexpr int kMiddle = 2;
inline constexpr int kHostButtons = 3;
inline constexpr int kPaddleButtons = 3;   // PB0..PB2

// ── Settings spelling ─────────────────────────────────────────────────────
// `mouse_paddle_buttons` = off | auto | on (default auto);
// `mouse_paddle_button_pb0..2` = none | left | right | middle.
// An unknown value falls back to the default rather than to Off: a hand-edit
// typo must not silently take the feature away.
inline constexpr const char* modeKey(Mode m)
{
    return m == Mode::Off ? "off" : m == Mode::On ? "on" : "auto";
}
inline constexpr Mode parseMode(std::string_view s)
{
    if (s == "off") return Mode::Off;
    if (s == "on")  return Mode::On;
    return Mode::Auto;
}
inline constexpr const char* buttonKey(int b)
{
    return b == kLeft ? "left" : b == kRight ? "right" : b == kMiddle ? "middle" : "none";
}
inline constexpr int parseButton(std::string_view s, int fallback)
{
    if (s == "none")   return kNone;
    if (s == "left")   return kLeft;
    if (s == "right")  return kRight;
    if (s == "middle") return kMiddle;
    return fallback;
}

/// Which host button feeds each of PB0, PB1, PB2.
struct Mapping {
    std::array<int, kPaddleButtons> pb{ kLeft, kRight, kNone };
    static constexpr int defaultFor(int pbIdx) { return pbIdx == 0 ? kLeft : pbIdx == 1 ? kRight : kNone; }
};

/// Everything the policy needs to know about this frame.
struct Context {
    Mode mode = Mode::Auto;
    bool padPresent       = false; ///< a host game controller is bound AND plugged in
    bool paddleMouse      = false; ///< "Mouse drives paddles 0/1" (INPUT-003) is on
    bool grabbed          = false; ///< host pointer captured (MouseGrab.h)
    bool mouseCardPlugged = false; ///< Mouse Card / //c mouse: middle = capture toggle
    bool guestMouseOn     = false; ///< the guest switched that mouse on (mode bit 0)
    bool voxelView        = false; ///< 3D voxel view: middle-drag pans its camera
    bool gamePortBusy     = false; ///< kiosk menu open / SNES MAX owns the port
    /// Pointer on the Apple II screen widget with nothing of the UI on top —
    /// ImGui::IsItemHovered() on the screen image, as in MouseGrab.h.
    bool screenHovered    = false;
};

/// The setting lets the mouse buttons be paddle buttons right now. Pure
/// configuration — `active()` adds the per-frame exclusions.
inline constexpr bool wanted(const Context& c)
{
    switch (c.mode) {
    case Mode::Off:  return false;
    case Mode::On:   return true;
    case Mode::Auto: return !c.padPresent || c.paddleMouse;
    }
    return false;
}

/// The feature is live this frame.
inline constexpr bool active(const Context& c)
{
    return wanted(c) && !c.grabbed && !c.guestMouseOn && !c.gamePortBusy;
}

/// Why `active()` is false, in words for the UI's status line; nullptr when
/// it is active. Checked in the order the user can act on.
inline constexpr const char* inactiveReason(const Context& c)
{
    if (c.mode == Mode::Off)  return "off";
    if (!wanted(c))           return "a game controller is plugged in (Auto)";
    if (c.grabbed)            return "the pointer is captured by the mouse";
    if (c.guestMouseOn)       return "the program has switched the mouse on";
    if (c.gamePortBusy)       return "the kiosk menu or SNES MAX has the game port";
    return nullptr;
}

/// May this host button be a paddle button? The middle one keeps its own
/// job (capture toggle, voxel pan) wherever it has one.
inline constexpr bool usable(const Context& c, int hostButton)
{
    if (hostButton < 0 || hostButton >= kHostButtons) return false;
    if (hostButton == kMiddle && (c.mouseCardPlugged || c.voxelView)) return false;
    return true;
}

/// Per-host-button press tracking across frames — where the press BEGAN is
/// what decides it (see the header comment).
class Tracker {
public:
    /// `down` = the host buttons held this frame. Returns PB0..PB2.
    std::array<bool, kPaddleButtons> update(const Context& c, const Mapping& m,
                                            const std::array<bool, kHostButtons>& down)
    {
        const bool on = active(c);
        for (int b = 0; b < kHostButtons; ++b) {
            if (!down[b])
                held_[b] = false;
            else if (!prevDown_[b])                 // press edge: where did it begin?
                held_[b] = on && c.screenHovered && usable(c, b);
            if (!on || !usable(c, b)) held_[b] = false;   // dropped for good
            prevDown_[b] = down[b];
        }
        std::array<bool, kPaddleButtons> out{};
        for (int pb = 0; pb < kPaddleButtons; ++pb) {
            const int b = m.pb[pb];
            out[pb] = b >= 0 && b < kHostButtons && held_[b];
        }
        return out;
    }

    /// Forget everything (the window lost focus, the machine was rebuilt).
    /// A button still down then needs a fresh press to count.
    void reset(const std::array<bool, kHostButtons>& down = {})
    {
        held_ = {};
        prevDown_ = down;
    }

    bool held(int hostButton) const
    {
        return hostButton >= 0 && hostButton < kHostButtons && held_[hostButton];
    }

private:
    std::array<bool, kHostButtons> held_{};
    std::array<bool, kHostButtons> prevDown_{};
};

}  // namespace pom2::mousepaddle

#endif  // POM2_MOUSE_PADDLE_BUTTONS_H

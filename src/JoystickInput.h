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

// JoystickInput — GLFW host-side joystick polling, mapped to the Apple II
// game port. One host pad by default, optionally two (one per paddle pair):
//
//   first analog stick X → PADL(0)   ($C064)  — the Apple II joystick
//   first analog stick Y → PADL(1)   ($C065)
//   host btn 0           → PB0       ($C061, "open-apple")
//   host btn 1           → PB1       ($C062, "closed-apple")
//   host btn 2           → PB2       ($C063, "shift mod" / third button)
//
// PADL(2)/PADL(3) — the second paddle pair — take the second stick by
// default. With secondHost enabled they use secondSource on another pad;
// mapped A/B (raw button 0) then fire PB0 for player 1 and PB1 for player 2.
// Every paddle's source is configurable: none,
// stick 1/2 X/Y, the L2/R2 triggers or any raw host axis 0..7, and the
// Joystick panel can learn it from a move.
//
// "Stick 1" / "stick 2" are the gamepad mapping's left / right stick when
// GLFW (or the browser's "standard" layout) knows the pad; otherwise the
// first / next two raw axes that rest centred — an axis already near -1 when
// the pad appears is a trigger, and is skipped.
//
// All 16 GLFW slots are polled each frame so a hot-plugged pad shows up
// in the selection combo immediately. The active "binding" picks one of
// them by index (or -1 for none = paddles read centered, buttons up).

#ifndef POM2_JOYSTICK_INPUT_H
#define POM2_JOYSTICK_INPUT_H

#include <array>
#include <cstdint>
#include <string>

class JoystickInput
{
public:
    static constexpr int kHostCount  = 16;     // GLFW slots
    static constexpr int kAxes       = 4;      // left X/Y, right X/Y
    static constexpr int kButtons    = 3;      // PB0, PB1, PB2
    static constexpr int kRawAxes    = 8;      // raw host axes a paddle can take
    static constexpr int kAutomaticHost = -2;
    static bool validSecondHost(int host) { return host >= kAutomaticHost && host < kHostCount; }
    enum PaddleMode : int { Joystick = 0, Velocity = 1, Absolute = 2 };
    static bool validMode(int mode) { return mode >= Joystick && mode <= Absolute; }
    static float validVelocitySpeed(float speed);

    /// Where one Apple II paddle reads from (Binding::source, persisted as
    /// `joystick_source_pdlN`). Raw axis k is `SrcRaw0 + k`.
    enum Source : int {
        SrcNone    = 0,                 // centred (128)
        SrcStick1X = 1, SrcStick1Y = 2, // first analog stick
        SrcStick2X = 3, SrcStick2Y = 4, // second analog stick
        SrcTriggerL = 5, SrcTriggerR = 6, // L2 / R2, released = -1
        SrcRaw0    = 10,                // raw host axis 0..kRawAxes-1
    };
    static bool validSource(int s) {
        return (s >= SrcNone && s <= SrcTriggerR) ||
               (s >= SrcRaw0 && s < SrcRaw0 + kRawAxes);
    }

    /// A mapped pad's face buttons and D-pad by POSITION, whichever API named
    /// them: GLFW's gamepad A/B/X/Y (bottom/right/left/top) on the desktop,
    /// the W3C "standard" layout's buttons 0/1/2/3 and 12-15 in the browser
    /// ([B] W3C Gamepad, "Standard Gamepad" table, https://w3c.github.io/gamepad/:
    /// 0 bottom, 1 right, 2 left, 3 top of the right cluster; 12-15 up, down,
    /// left, right of the left cluster).
    struct PadFace {
        bool south = false, east = false, west = false, north = false;
        bool up = false, down = false, left = false, right = false;
    };

    struct DeviceState {
        bool        present = false;
        std::string name;
        std::array<float, kAxes>    axis{};       // stick 1 X/Y, stick 2 X/Y, -1..+1
        std::array<float, 2>        trigger{ -1.0f, -1.0f }; // L2, R2: -1 released
        std::array<float, kRawAxes> raw{};        // raw host axes, -1..+1
        int  rawCount = 0;
        // Raw axes that rested near -1 when the pad appeared: triggers, never
        // a stick. `seeded` = that first sample has been taken.
        std::array<bool, kRawAxes> restsLow{};
        bool seeded = false;
        std::array<bool,  kButtons> buttons{};
        uint16_t snesButtons = 0; // B,Y,Select,Start,Up,Down,Left,Right,A,X,L,R
        bool gamepad = false;
        PadFace face{};           // the mapped pad's face + D-pad (gamepad only)
        bool playerFire = false; // mapped A/B, or raw button 0
    };

    // UI navigation edges, derived from the bound pad's *standard* gamepad
    // mapping (GLFW gamepad state / SDL DB) so the on-screen kiosk disk
    // selector can be driven without a keyboard. Each field is a rising-edge
    // pulse (true for exactly one poll), so a single press = one action.
    // Populated on desktop only; all-false under Emscripten. Distinct from
    // the 3 Apple game-port buttons above: A/B are also PB1/PB0 and the
    // D-pad types arrows; MainWindow suppresses them while a menu is open.
    struct UiNav {
        // ── Rising-edge pulses (true for exactly one poll) ──────────────
        bool menu    = false;   // Start — open/close the Start menu
        bool select  = false;   // Back/Select — open/close the keyboard band
        bool confirm = false;   // A — validate the focused item
        bool cancel  = false;   // B — dismiss / go back
        bool up      = false;   // D-pad up    / left-stick up
        bool down    = false;   // D-pad down  / left-stick down
        bool left    = false;   // D-pad left  / left-stick left
        bool right   = false;   // D-pad right / left-stick right
        // ── Raw held level (for the menu's temporal auto-repeat) ────────
        // The paused menu loop runs unthrottled, so a per-frame
        // counter would scroll hundreds of steps/s. The UI derives a clock-
        // based 1-step-then-repeat cadence from these level signals instead.
        bool upHeld    = false;
        bool downHeld  = false;
        bool leftHeld  = false;
        bool rightHeld = false;
        bool pageUpHeld   = false;
        bool pageDownHeld = false;
    };

    // In-game mapping derived from the bound pad's *standard* gamepad layout
    // (populated only when the pad is gamepad-mapped — a GLFW/SDL mapping on
    // the desktop, the "standard" layout in the browser; `valid` is false for
    // a raw joystick). Distinct from the analog stick, which stays the Apple II
    // paddle pair. Cross/Circle are the two game-port fire buttons; the D-pad
    // and the Square/Triangle face buttons are routed to the Apple II KEYBOARD
    // (arrows + Space/Return) by MainWindow. Button fields are level (held);
    // the two key-buttons are rising edges so a press queues exactly one key.
    // ONE rule for both builds (playFromPad): the browser used to fire its
    // raw buttons 0/1, so the same pad's Cross was PB1 on the desktop and PB0
    // in the browser, and its D-pad typed nothing there (bug hunt 2026-12-22).
    struct GamepadPlay {
        bool valid   = false;
        bool button0 = false;   // Circle (B)    → PB0
        bool button1 = false;   // Cross (A)     → PB1
        bool dpadUp    = false; // D-pad         → arrow keys (held; the machine's encoder repeats)
        bool dpadDown  = false;
        bool dpadLeft  = false;
        bool dpadRight = false;
        bool spaceEdge = false; // Square (X)    → SPACE (one per press)
        bool enterEdge = false; // Triangle (Y)  → RETURN (one per press)
    };

    struct Binding {
        int   hostIdx  = -1;        // GLFW slot driving the Apple II joy.
                                    // -1 = none (paddles centered, buttons up).
        float deadzone = 0.10f;
        std::array<bool, kAxes> invert{ false, false };
        // Square-gate emulation. A modern analog stick rides in a ROUND
        // gate, so a full diagonal only reaches (~0.707, ~0.707) and the
        // four extreme corners (full X *and* full Y at once) are physically
        // unreachable. The original Apple II stick rode in a SQUARE gate,
        // where the corners were reachable — which some games (Wings of
        // Fury's take-off) require. When true, paddleValue() expands the
        // circular stick region back out to the full square. See
        // JoystickInput.cpp for the transform.
        bool  squareGate = true;
        // Per paddle (PADL 0..3). Default: the Apple II joystick on the first
        // analog stick, the second paddle pair on the second.
        std::array<int, kAxes> source{ SrcStick1X, SrcStick1Y, SrcStick2X, SrcStick2Y };
        bool keyboard = false;       // arrows + X/Z, opt-in host fallback
        // -1 preserves single-pad routing; -2 chooses another connected pad.
        int secondHost = -1;
        std::array<int, 2> secondSource{ SrcStick1X, SrcStick1Y };
        std::array<int, kAxes> mode{ Joystick, Joystick, Joystick, Joystick };
        std::array<float, kAxes> velocitySpeed{1, 1, 1, 1}; // full ranges/second
    };

    JoystickInput();

    /// The value a paddle source reads on `device` (0 for none / absent).
    static float sourceValue(const DeviceState& device, int source);
    /// Stick 1 / stick 2 for an UNMAPPED pad: the first four raw axes that
    /// do not rest low, in order; the first two that do are L2/R2. Pure.
    static void resolveRawSticks(DeviceState& device);

    /// Refresh devices, resolve bindings, then derive navigation. Once per UI frame.
    void poll();
    void setSnesMaxMode(bool enabled) { snesMaxMode_ = enabled; }

    /// Resolve the first automatic binding once, and the second each poll.
    /// Automatic player 2 keeps its slot while present; explicit selections
    /// wait for that slot. Neither player can take the other's slot.
    void autoBindIfUnconfigured();

    /// "The binding is the user's now." Called by the Joystick panel when a
    /// device is picked, and at startup when a persisted `joystick_host` key
    /// is restored. Without it, choosing "(none)" was undone on the very
    /// next frame: hostIdx = -1 is exactly the state autoBindIfUnconfigured
    /// treats as unconfigured, so it re-attached the first present pad and
    /// the game port went on reading a stick the user had just unplugged.
    void markBindingExplicit() { autoBindDone = true; bindingExplicit_ = true; }
    void useAutomaticBinding() { active.hostIdx = -1; autoBindDone = false; bindingExplicit_ = false; }
    int hostPreference() const { return bindingExplicit_ ? active.hostIdx : kAutomaticHost; }
    bool twoPlayers() const { return validSecondHost(active.secondHost) && active.secondHost != -1; }
    int secondHostIndex() const { return secondResolvedHost_; }

    const DeviceState& deviceState(int hostIdx) const {
        if (hostIdx < 0 || hostIdx >= kHostCount) return devices[0];
        return devices[hostIdx];
    }

    Binding&       binding()       { return active; }
    const Binding& binding() const { return active; }

    /// 0..3: selected host/source for each pair; absent hosts are centred.
    uint8_t paddleValue(int paddleIdx) const;
    /// Advance retained positions once per host frame; bits in enabledMask
    /// identify axes not suspended/overridden. Reads never advance time.
    void advancePaddles(double seconds, unsigned enabledMask = 0xF);
    void centrePaddles(unsigned mask = 0xF);
    /// Pure position-mode routing; velocity needs instance state and returns
    /// centre here. Also used by controller regression tests.
    static uint8_t paddleValue(const DeviceState& device, const Binding& binding,
                              int paddleIdx);

    /// 0..2. PB0/PB1/PB2 = bound host buttons 0/1/2.
    bool buttonDown(int buttonIdx) const;
    /// Final physical-controller mapping: legacy single pad, or one fire
    /// per player on PB0/PB1 in two-controller mode (PB2 unused).
    bool gamePortButton(int buttonIdx) const;
    /// Sirius contact mask; instantaneous configured axes + D-pad, A/B fire.
    /// Player 2 requires a distinct second host. No velocity accumulation.
    uint8_t joyportContacts(int player) const;

    /// In-game standard-mapping snapshot (D-pad + face buttons). `.valid` is
    /// false when the bound pad has no gamepad mapping (raw layout unknown).
    const GamepadPlay& play() const { return play_; }

    /// The in-game routing of a mapped pad, pure: Circle (east) → PB0,
    /// Cross (south) → PB1, the D-pad held, Square (west) / Triangle (north)
    /// as rising edges against `prev` — none while `prevValid` is false, so a
    /// button held across a (re)bind is no fresh press.
    static GamepadPlay playFromPad(const PadFace& now, const PadFace& prev, bool prevValid);

    /// UI-navigation edges from the bound pad's standard gamepad mapping,
    /// refreshed by poll(). Rising-edge pulses (one poll each). All-false
    /// when no gamepad-mapped pad is bound (or under Emscripten).
    const UiNav& uiNav() const { return nav_; }

    /// True when the bound pad exposes a standard GLFW/SDL gamepad mapping
    /// (so Start/A/B/D-pad in uiNav() are meaningful). When false, the pad
    /// is a raw joystick with unknown button layout and uiNav() stays idle.
    bool activeIsGamepad() const { return activeIsGamepad_; }

    /// Name of the currently bound host pad (empty when none / out of range).
    std::string activeName() const {
        if (active.hostIdx < 0 || active.hostIdx >= kHostCount) return {};
        return devices[active.hostIdx].name;
    }

    /// Pure square-gate transform, exposed for unit testing. Takes a raw
    /// stick position (each component in [-1,+1]) and expands the inscribed
    /// circle out to the full square so the corners become reachable; a
    /// point already on an axis is left untouched. In-place.
    static void applySquareGate(float& x, float& y);

    /// Map a cleaned axis value (already inverted / deadzoned / gated,
    /// in [-1,+1]) to an Apple II paddle reading [0,255], 0.0 → 128.
    /// Public for unit testing (pure, side-effect free).
    static uint8_t axisToPaddle01(float axis);

    /// Full stick→paddle composition — invert → radial deadzone (rescaled,
    /// so the reading is continuous across the engage threshold) →
    /// axis-snap notch (a strong single-axis push zeroes the other axis'
    /// drift, without notching diagonals) → optional square gate →
    /// axisToPaddle01. Pure and static: paddleValue() routes through it and
    /// the unit test pins its edge cases (hostIdx in `b` is ignored).
    static void stickToPaddles(float rawX, float rawY, const Binding& b,
                               uint8_t& padX, uint8_t& padY);

private:
    /// Take a newly present pad's first sample as its rest position.
    static void seedRestingAxes(DeviceState& device);
    int paddleHost(int paddle) const;
    int paddleSource(int paddle) const;
    static bool sourceAvailable(const DeviceState& device, int source);
    struct PaddlePosition {
        double value = 128;
        int host = -1;
        int source = SrcNone;
        int mode = Joystick;
        bool invert = false;
    };
    std::array<PaddlePosition, kAxes> paddlePositions_{};

    std::array<DeviceState, kHostCount> devices{};
    Binding active;
    bool    autoBindDone = false;
    bool bindingExplicit_ = false;
    int secondResolvedHost_ = -1;

    /// play_ from the bound pad's face, once a poll, both builds.
    void updatePlay();

    UiNav                       nav_{};
    GamepadPlay                 play_{};
    PadFace                     playPrev_{};
    bool                        playPrevValid_ = false;
    int                         playPrevHost_  = -1;
#ifndef __EMSCRIPTEN__
    // Desktop UI-nav edge detection: previous GLFW gamepad buttons and
    // virtual-stick directions (-1/0/+1) so stick pushes fire like a D-pad.
    std::array<unsigned char, 15> navPrevButtons_{};
    int  navPrevStickY_   = 0;
    int  navPrevStickX_   = 0;
    bool navPrevValid_    = false;
    int  navPrevHostIdx_  = -1;
#endif
    bool activeIsGamepad_ = false;   // bound pad has a standard mapping
    bool snesMaxMode_ = false;       // Start/Select belong to the guest card
};

#endif // POM2_JOYSTICK_INPUT_H

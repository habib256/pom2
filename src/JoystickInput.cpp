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

#include "JoystickInput.h"
#include "SiriusJoyport.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/html5.h>
#else
#include <GLFW/glfw3.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>

JoystickInput::JoystickInput() = default;

namespace {
float finiteAxis(float value, bool invert)
{
    if (!std::isfinite(value)) return 0;
    return std::clamp(invert ? -value : value, -1.0f, 1.0f);
}

float validDeadzone(float deadzone)
{
    return std::isfinite(deadzone) ? std::clamp(deadzone, 0.0f, 0.9f) : 0.1f;
}

float independentAxis(float value, float deadzone)
{
    const float dz = validDeadzone(deadzone);
    const float magnitude = std::fabs(value);
    if (magnitude <= dz) return 0;
    return std::copysign((magnitude - dz) / (1.0f - dz), value);
}
}

float JoystickInput::validVelocitySpeed(float speed)
{
    return std::isfinite(speed) ? std::clamp(speed, 0.1f, 4.0f) : 1.0f;
}

void JoystickInput::applySquareGate(float& x, float& y)
{
    // Circle→square gate. A modern analog stick is limited by a ROUND gate:
    // a full diagonal only reaches (~0.707, ~0.707), so both paddles top out
    // near 217/255 at once and the extreme corners are physically
    // unreachable. The original Apple II stick rode in a SQUARE gate, so the
    // four corners (full X *and* full Y together) were reachable — which
    // games like Wings of Fury need to take off.
    //
    // Scale the vector out along its own ray until its largest component
    // hits the square edge: s = mag / max(|x|,|y|). This maps the inscribed
    // unit circle onto the full unit square (45° full-tilt → (1,1)) while
    // leaving the pure-axis directions untouched (there s = 1). Partial
    // tilts scale proportionally, so the L∞ norm of the result equals the
    // L2 norm of the input — a faithful model of a stick whose travel is
    // bounded by a square, not a disc.
    const float m = std::max(std::fabs(x), std::fabs(y));
    if (m <= 1e-4f) return;                       // centered: nothing to do
    const float mag = std::sqrt(x * x + y * y);
    const float s   = mag / m;
    x *= s;
    y *= s;
    // A stick reporting slightly outside the unit circle (mag > 1) would
    // push a component past 1.0; clamp so the paddle mapping stays in range.
    if (x < -1.0f) x = -1.0f; else if (x > 1.0f) x = 1.0f;
    if (y < -1.0f) y = -1.0f; else if (y > 1.0f) y = 1.0f;
}

uint8_t JoystickInput::axisToPaddle01(float axis)
{
    // A NaN axis (broken driver / hotplug glitch) slides through every
    // ordered comparison below and hits static_cast<uint8_t>(NaN) — UB.
    // Treat it as centered.
    if (std::isnan(axis)) return 128;
    // Map [-1, +1] → [0, 255]. The +0.5 round-to-nearest puts 0.0 on 128
    // (center, matching paddleValue()'s 128 fallback) and +1.0 on 255
    // cleanly. Clamp guards against callers passing slightly out-of-range
    // values.
    float v = (axis + 1.0f) * 127.5f;
    if (v < 0.0f)   v = 0.0f;
    if (v > 255.0f) v = 255.0f;
    return static_cast<uint8_t>(v + 0.5f);
}

void JoystickInput::poll()
{
#ifdef __EMSCRIPTEN__
    // Refused where the page's policy blocks the Gamepad API, and the count
    // then throws, which ended the main loop.
    const int browserPads = emscripten_sample_gamepad_data() == EMSCRIPTEN_RESULT_SUCCESS
                                ? emscripten_get_num_gamepads() : 0;
    for (int h = 0; h < kHostCount; ++h) {
        DeviceState& d = devices[h];
        d.present = false;
        d.name.clear();
        d.axis.fill(0.0f);
        d.buttons.fill(false);
        d.snesButtons = 0;
        d.gamepad = false;
        d.face = PadFace{};
        d.playerFire = false;

        if (browserPads <= 0 || h >= browserPads) { d.seeded = false; continue; }

        EmscriptenGamepadEvent gp{};
        if (emscripten_get_gamepad_status(h, &gp) != EMSCRIPTEN_RESULT_SUCCESS ||
            !gp.connected) {
            d.seeded = false;
            continue;
        }

        d.present = true;
        d.name = gp.id[0] ? gp.id : "Browser Gamepad";
        d.rawCount = std::min(gp.numAxes, kRawAxes);
        d.raw.fill(0.0f);
        for (int i = 0; i < d.rawCount; ++i)
            d.raw[i] = static_cast<float>(gp.axis[i]);
        seedRestingAxes(d);
        // W3C "standard" layout: axes 0/1 = left stick, 2/3 = right stick.
        // Anything else is a raw layout, resolved like an unmapped desktop pad.
        if (std::strcmp(gp.mapping, "standard") == 0) {
            d.gamepad = true;
            for (int i = 0; i < kAxes; ++i) d.axis[i] = d.raw[i];
            // Standard L2/R2 are analog BUTTONS 6/7 (0..1): put them on the
            // -1 (released) .. +1 scale the desktop triggers use.
            for (int t = 0; t < 2; ++t)
                d.trigger[t] = 6 + t < gp.numButtons
                    ? static_cast<float>(gp.analogButton[6 + t] * 2.0 - 1.0) : -1.0f;
        } else {
            resolveRawSticks(d);
        }
        const auto pressed = [&](int b) {
            return b < gp.numButtons && (gp.digitalButton[b] || gp.analogButton[b] >= 0.5);
        };
        for (int i = 0; i < kButtons; ++i) d.buttons[i] = pressed(i);
        d.playerFire = d.buttons[0] || (d.gamepad && d.buttons[1]);
        if (d.gamepad) {
            // W3C "standard": 0 bottom, 1 right, 2 left, 3 top; 12-15 the D-pad.
            d.face = PadFace{pressed(0), pressed(1), pressed(2), pressed(3),
                             pressed(12), pressed(13), pressed(14), pressed(15)};
        }
        // W3C standard Gamepad layout, in SNES serial order.
        const int snesMap[] = {0, 2, 8, 9, 12, 13, 14, 15, 1, 3, 4, 5};
        for (int bit = 0; bit < 12; ++bit)
            if (pressed(snesMap[bit])) d.snesButtons |= static_cast<uint16_t>(1u << bit);
    }
    autoBindIfUnconfigured();
    updatePlay();
#else
    for (int h = 0; h < kHostCount; ++h) {
        const int jid = GLFW_JOYSTICK_1 + h;
        DeviceState& d = devices[h];
        d.snesButtons = 0;
        d.gamepad = false;
        d.face = PadFace{};
        d.playerFire = false;
        if (!glfwJoystickPresent(jid)) {
            d.present = false;
            d.name.clear();
            d.axis.fill(0.0f);
            d.raw.fill(0.0f);
            d.rawCount = 0;
            d.seeded = false;
            d.buttons.fill(false);
            continue;
        }
        d.present = true;
        if (const char* name = glfwGetJoystickName(jid)) d.name = name;
        else d.name = "Unknown";

        int axisCount = 0;
        const float* axes = glfwGetJoystickAxes(jid, &axisCount);
        d.rawCount = axes ? std::min(axisCount, kRawAxes) : 0;
        d.raw.fill(0.0f);
        for (int i = 0; i < d.rawCount; ++i) d.raw[i] = axes[i];
        seedRestingAxes(d);
        // Unmapped: the sticks are the raw axes that rest centred (triggers
        // rest at -1). A standard mapping, below, names them exactly.
        resolveRawSticks(d);
        GLFWgamepadstate mapped{};
        if (glfwGetGamepadState(jid, &mapped)) {
            d.gamepad = true;
            d.playerFire = mapped.buttons[GLFW_GAMEPAD_BUTTON_A] == GLFW_PRESS ||
                           mapped.buttons[GLFW_GAMEPAD_BUTTON_B] == GLFW_PRESS;
            d.axis = {mapped.axes[GLFW_GAMEPAD_AXIS_LEFT_X],
                      mapped.axes[GLFW_GAMEPAD_AXIS_LEFT_Y],
                      mapped.axes[GLFW_GAMEPAD_AXIS_RIGHT_X],
                      mapped.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y]};
            d.trigger = {mapped.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER],
                         mapped.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER]};
            const auto down = [&](int b) { return mapped.buttons[b] == GLFW_PRESS; };
            d.face = PadFace{down(GLFW_GAMEPAD_BUTTON_A), down(GLFW_GAMEPAD_BUTTON_B),
                             down(GLFW_GAMEPAD_BUTTON_X), down(GLFW_GAMEPAD_BUTTON_Y),
                             down(GLFW_GAMEPAD_BUTTON_DPAD_UP), down(GLFW_GAMEPAD_BUTTON_DPAD_DOWN),
                             down(GLFW_GAMEPAD_BUTTON_DPAD_LEFT), down(GLFW_GAMEPAD_BUTTON_DPAD_RIGHT)};
            const int snesMap[] = {GLFW_GAMEPAD_BUTTON_A, GLFW_GAMEPAD_BUTTON_X,
                GLFW_GAMEPAD_BUTTON_BACK, GLFW_GAMEPAD_BUTTON_START,
                GLFW_GAMEPAD_BUTTON_DPAD_UP, GLFW_GAMEPAD_BUTTON_DPAD_DOWN,
                GLFW_GAMEPAD_BUTTON_DPAD_LEFT, GLFW_GAMEPAD_BUTTON_DPAD_RIGHT,
                GLFW_GAMEPAD_BUTTON_B, GLFW_GAMEPAD_BUTTON_Y,
                GLFW_GAMEPAD_BUTTON_LEFT_BUMPER, GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER};
            for (int bit = 0; bit < 12; ++bit)
                if (mapped.buttons[snesMap[bit]] == GLFW_PRESS)
                    d.snesButtons |= static_cast<uint16_t>(1u << bit);
        }

        int btnCount = 0;
        const unsigned char* btns = glfwGetJoystickButtons(jid, &btnCount);
        for (int i = 0; i < kButtons; ++i) {
            d.buttons[i] = (btns && i < btnCount && btns[i] == GLFW_PRESS);
        }
        if (!d.gamepad) d.playerFire = d.buttons[0];
    }
    autoBindIfUnconfigured();

    // ── UI-navigation edges for the on-screen (kiosk) disk selector ──────
    // Read the *standard* gamepad mapping of the bound pad so Start / A / B /
    // D-pad land on fixed physical buttons regardless of the raw index order.
    // A and B are also PB1 and PB0 (playFromPad): MainWindow keeps menu
    // presses from the game through Kiosk::suppressPad.
    nav_ = UiNav{};
    activeIsGamepad_ = false;
    // A different pad has its own button history. Seed from its first poll
    // rather than comparing held controls against the previous device.
    if (navPrevHostIdx_ != active.hostIdx) {
        navPrevValid_ = false;
        navPrevHostIdx_ = active.hostIdx;
    }
    const int navJid = GLFW_JOYSTICK_1 + active.hostIdx;
    GLFWgamepadstate gs{};
    if (active.hostIdx >= 0 && active.hostIdx < kHostCount &&
        glfwJoystickIsGamepad(navJid) &&
        glfwGetGamepadState(navJid, &gs)) {

        activeIsGamepad_ = true;

        auto edge = [&](int b) -> bool {
            // Require history: on the first poll after a (re)bind or a
            // transient glfwGetGamepadState failure, a button already held
            // must NOT read as a fresh press (Start held across a rebind
            // would pop the kiosk menu open). Costs at most one legitimately
            // new press in that single frame.
            return gs.buttons[b] == GLFW_PRESS &&
                   navPrevValid_ && navPrevButtons_[b] == GLFW_RELEASE;
        };

        // Left stick folded into a virtual D-pad (up/left = negative on the
        // GLFW/SDL layout), edge-detected against the previous direction so a
        // held stick steps once per push, not once per frame.
        const float sy = gs.axes[GLFW_GAMEPAD_AXIS_LEFT_Y];
        const float sx = gs.axes[GLFW_GAMEPAD_AXIS_LEFT_X];
        const int curStickY = sy < -0.5f ? -1 : (sy > 0.5f ? 1 : 0);
        const int curStickX = sx < -0.5f ? -1 : (sx > 0.5f ? 1 : 0);
        const bool stickUpEdge    = navPrevValid_ && curStickY == -1 && navPrevStickY_ != -1;
        const bool stickDownEdge  = navPrevValid_ && curStickY ==  1 && navPrevStickY_ !=  1;
        const bool stickLeftEdge  = navPrevValid_ && curStickX == -1 && navPrevStickX_ != -1;
        const bool stickRightEdge = navPrevValid_ && curStickX ==  1 && navPrevStickX_ !=  1;

        // Level (held) state — the D-pad button OR the stick past its gate.
        auto held = [&](int b) { return gs.buttons[b] == GLFW_PRESS; };

        nav_.menu     = edge(GLFW_GAMEPAD_BUTTON_START);
        nav_.select   = edge(GLFW_GAMEPAD_BUTTON_BACK);
        if (snesMaxMode_) nav_.menu = nav_.select = false;
        nav_.confirm  = edge(GLFW_GAMEPAD_BUTTON_A);
        nav_.cancel   = edge(GLFW_GAMEPAD_BUTTON_B);
        nav_.up       = edge(GLFW_GAMEPAD_BUTTON_DPAD_UP)    || stickUpEdge;
        nav_.down     = edge(GLFW_GAMEPAD_BUTTON_DPAD_DOWN)  || stickDownEdge;
        nav_.left     = edge(GLFW_GAMEPAD_BUTTON_DPAD_LEFT)  || stickLeftEdge;
        nav_.right    = edge(GLFW_GAMEPAD_BUTTON_DPAD_RIGHT) || stickRightEdge;

        nav_.upHeld       = held(GLFW_GAMEPAD_BUTTON_DPAD_UP)    || curStickY == -1;
        nav_.downHeld     = held(GLFW_GAMEPAD_BUTTON_DPAD_DOWN)  || curStickY ==  1;
        nav_.leftHeld     = held(GLFW_GAMEPAD_BUTTON_DPAD_LEFT)  || curStickX == -1;
        nav_.rightHeld    = held(GLFW_GAMEPAD_BUTTON_DPAD_RIGHT) || curStickX ==  1;
        nav_.pageUpHeld   = held(GLFW_GAMEPAD_BUTTON_LEFT_BUMPER);
        nav_.pageDownHeld = held(GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER);

        for (int i = 0; i < 15; ++i) navPrevButtons_[i] = gs.buttons[i];
        navPrevStickY_ = curStickY;
        navPrevStickX_ = curStickX;
        navPrevValid_  = true;
    } else {
        // Not a mapped gamepad (or unbound): drop edge history so a later
        // re-bind starts clean instead of firing a spurious edge. Raw pads
        // fall back to buttonDown(0/1/2) → PB0/1/2 (no arrows/keys, since the
        // physical layout is unknown).
        navPrevValid_  = false;
        navPrevStickY_ = 0;
        navPrevStickX_ = 0;
    }
    updatePlay();
#endif
}

JoystickInput::GamepadPlay JoystickInput::playFromPad(const PadFace& now, const PadFace& prev,
                                                     bool prevValid)
{
    // In-game routing (menu-gated by MainWindow). The D-pad here is the
    // *button* d-pad ONLY — the analog stick stays the Apple II paddles.
    GamepadPlay p;
    p.valid     = true;
    p.button0   = now.east;                                  // Circle → PB0
    p.button1   = now.south;                                 // Cross  → PB1
    p.dpadUp    = now.up;
    p.dpadDown  = now.down;
    p.dpadLeft  = now.left;
    p.dpadRight = now.right;
    // Require history: a button already held at a (re)bind is no fresh press.
    p.spaceEdge = now.west  && prevValid && !prev.west;      // Square   → SPACE
    p.enterEdge = now.north && prevValid && !prev.north;     // Triangle → RETURN
    return p;
}

void JoystickInput::updatePlay()
{
    const int h = active.hostIdx;
    if (playPrevHost_ != h) { playPrevValid_ = false; playPrevHost_ = h; }
    if (h < 0 || h >= kHostCount || !devices[h].present || !devices[h].gamepad) {
        // Raw pads fall back to buttonDown(0/1/2) → PB0/1/2 (no arrows or
        // keys: their layout is unknown).
        play_ = GamepadPlay{};
        playPrevValid_ = false;
        return;
    }
    play_ = playFromPad(devices[h].face, playPrev_, playPrevValid_);
    playPrev_ = devices[h].face;
    playPrevValid_ = true;
}

void JoystickInput::autoBindIfUnconfigured()
{
    // Do not promote player 2 when player 1 disconnects. Explicit "none"
    // also remains none, on desktop and browser alike.
    if (!autoBindDone && active.hostIdx < 0) {
        for (int h = 0; h < kHostCount; ++h) {
            if (devices[h].present && h != active.secondHost) {
                active.hostIdx = h;
                autoBindDone = true;
                break;
            }
        }
    }
    const auto available = [&](int h) {
        return h >= 0 && h < kHostCount && h != active.hostIdx && devices[h].present;
    };
    if (!twoPlayers()) secondResolvedHost_ = -1;
    else if (active.secondHost != kAutomaticHost)
        secondResolvedHost_ = available(active.secondHost) ? active.secondHost : -1;
    else if (!available(secondResolvedHost_)) {
        secondResolvedHost_ = -1;
        for (int h = 0; h < kHostCount; ++h) {
            if (available(h)) { secondResolvedHost_ = h; break; }
        }
    }
}

void JoystickInput::stickToPaddles(float x, float y, const Binding& b,
                                   uint8_t& padX, uint8_t& padY)
{
    // The deadzone and square-gate steps couple the two axes, so a single
    // axis can't be resolved in isolation — always transform the pair.
    x = finiteAxis(x, b.invert[0]);
    y = finiteAxis(y, b.invert[1]);

    const float dz  = validDeadzone(b.deadzone);
    const float mag = std::sqrt(x * x + y * y);
    if (mag < dz || mag <= 0.0f) {
        x = 0.0f;
        y = 0.0f;
    } else {
        // Radial deadzone, RESCALED: kill stick drift by magnitude (a
        // per-axis deadzone would notch the diagonals), and remap
        // [dz..1] → [0..1] along the ray so the paddle reading is
        // continuous across the engage threshold — a hard cutoff stepped
        // ~12 counts (128 → ~140 on a diagonal at dz=0.10) the instant the
        // stick left the dead zone. Full deflection still lands exactly on
        // 1.0, so the gate's corner guarantee is untouched.
        const float scale = (mag - dz) / ((1.0f - dz) * mag);
        x *= scale;
        y *= scale;
        // Axis-snap notch: during a strong single-axis push, zero the other
        // axis while it sits inside the same dz *proportion* of the big one
        // (5 % Y drift at full X used to read PDL(1)≈134 and creep the
        // game). The threshold scales with the dominant component, so
        // diagonals — where both components are comparable — are never
        // notched and the square-gate corners stay reachable.
        const float ax = std::fabs(x), ay = std::fabs(y);
        if      (ay < dz * ax) y = 0.0f;
        else if (ax < dz * ay) x = 0.0f;
        if (b.squareGate) applySquareGate(x, y);
    }

    padX = axisToPaddle01(x);
    padY = axisToPaddle01(y);
}

void JoystickInput::seedRestingAxes(DeviceState& d)
{
    // The first sample after the pad appears is its rest position: an axis
    // already near -1 then is a trigger (GLFW and browsers report released
    // triggers as -1), and a trigger is never one of the sticks.
    if (d.seeded || d.rawCount == 0) return;
    for (int i = 0; i < kRawAxes; ++i)
        d.restsLow[i] = i < d.rawCount && d.raw[i] < -0.75f;
    d.seeded = true;
}

void JoystickInput::resolveRawSticks(DeviceState& d)
{
    d.axis.fill(0.0f);
    d.trigger = { -1.0f, -1.0f };
    int k = 0, t = 0;
    for (int i = 0; i < d.rawCount && i < kRawAxes; ++i) {
        if (!d.restsLow[i]) { if (k < kAxes) d.axis[k++] = d.raw[i]; }
        else if (t < 2)     d.trigger[t++] = d.raw[i];
    }
}

float JoystickInput::sourceValue(const DeviceState& d, int src)
{
    if (src >= SrcStick1X && src <= SrcStick2Y) return d.axis[src - SrcStick1X];
    if (src == SrcTriggerL || src == SrcTriggerR) return d.trigger[src - SrcTriggerL];
    if (src >= SrcRaw0 && src < SrcRaw0 + kRawAxes) {
        const int k = src - SrcRaw0;
        return k < d.rawCount ? d.raw[k] : 0.0f;
    }
    return 0.0f;                                   // SrcNone / unknown
}

bool JoystickInput::sourceAvailable(const DeviceState& d, int source)
{
    if (!d.present || !validSource(source) || source == SrcNone) return false;
    if (source >= SrcRaw0) return source - SrcRaw0 < d.rawCount;
    if (d.gamepad) return true;
    int sticks = 0, triggers = 0;
    for (int i = 0; i < d.rawCount && i < kRawAxes; ++i)
        if (d.restsLow[i]) ++triggers; else ++sticks;
    if (source == SrcTriggerL || source == SrcTriggerR)
        return source - SrcTriggerL < triggers;
    return source - SrcStick1X < sticks;
}

int JoystickInput::paddleHost(int paddle) const
{
    return paddle >= 2 && twoPlayers() ? secondResolvedHost_ : active.hostIdx;
}

int JoystickInput::paddleSource(int paddle) const
{
    return paddle >= 2 && twoPlayers() ? active.secondSource[paddle - 2] : active.source[paddle];
}

void JoystickInput::centrePaddles(unsigned mask)
{
    for (int i = 0; i < kAxes; ++i)
        if (mask & (1u << i)) paddlePositions_[i].value = 128;
}

void JoystickInput::advancePaddles(double seconds, unsigned enabledMask)
{
    // Host control, not machine timing: turbo must not change hand sensitivity.
    // Discard long stalls (focus changes, debugger stops), never catch up later.
    const double dt = std::isfinite(seconds) && seconds > 0 && seconds <= 0.1 ? seconds : 0;
    for (int i = 0; i < kAxes; ++i) {
        auto& position = paddlePositions_[i];
        const int host = paddleHost(i), source = paddleSource(i);
        const bool available = host >= 0 && host < kHostCount &&
                               sourceAvailable(devices[host], source);
        const int resolvedHost = available ? host : -1;
        const bool changed = position.host != resolvedHost || position.source != source ||
                             position.mode != active.mode[i] || position.invert != active.invert[i];
        position.host = resolvedHost; position.source = source;
        position.mode = active.mode[i]; position.invert = active.invert[i];
        if (!available || changed || active.mode[i] != Velocity) position.value = 128;
        if (!available || changed || active.mode[i] != Velocity || !(enabledMask & (1u << i))) continue;
        const float axis = independentAxis(finiteAxis(sourceValue(devices[host], source),
                                                       active.invert[i]), active.deadzone);
        position.value = std::clamp(position.value + axis *
            validVelocitySpeed(active.velocitySpeed[i]) * 255.0 * dt, 0.0, 255.0);
    }
}

uint8_t JoystickInput::paddleValue(int paddleIdx) const
{
    if (paddleIdx < 0 || paddleIdx >= kAxes) return 128;
    if (active.mode[paddleIdx] == Velocity) {
        const int host = paddleHost(paddleIdx), source = paddleSource(paddleIdx);
        const auto& position = paddlePositions_[paddleIdx];
        if (host < 0 || host >= kHostCount || !sourceAvailable(devices[host], source) ||
            position.host != host || position.source != source || position.mode != Velocity ||
            position.invert != active.invert[paddleIdx]) return 128;
        return static_cast<uint8_t>(std::lround(position.value));
    }
    if (paddleIdx >= 2 && paddleIdx < kAxes && twoPlayers()) {
        if (secondResolvedHost_ < 0) return 128;
        Binding pair = active;
        pair.source[2] = active.secondSource[0];
        pair.source[3] = active.secondSource[1];
        return paddleValue(devices[secondResolvedHost_], pair, paddleIdx);
    }
    if (active.hostIdx < 0 || active.hostIdx >= kHostCount) return 128;
    return paddleValue(devices[active.hostIdx], active, paddleIdx);
}

uint8_t JoystickInput::paddleValue(const DeviceState& d, const Binding& b, int paddleIdx)
{
    if (!d.present || paddleIdx < 0 || paddleIdx >= kAxes) return 128;
    if (b.mode[paddleIdx] == Velocity) return 128;
    if (b.mode[paddleIdx] == Absolute) {
        if (!sourceAvailable(d, b.source[paddleIdx])) return 128;
        return axisToPaddle01(finiteAxis(sourceValue(d, b.source[paddleIdx]), b.invert[paddleIdx]));
    }
    // A throttle or velocity axis must never influence its neighbour's
    // deadzone or square gate. Legacy joystick pairs keep their old law.
    if (b.mode[paddleIdx ^ 1] != Joystick) {
        return axisToPaddle01(independentAxis(
            finiteAxis(sourceValue(d, b.source[paddleIdx]), b.invert[paddleIdx]), b.deadzone));
    }
    const int firstAxis = paddleIdx & ~1;
    Binding pair = b;
    pair.invert[0] = b.invert[firstAxis];
    pair.invert[1] = b.invert[firstAxis + 1];
    // Each paddle of the pair reads its own source; the pair still goes
    // through the deadzone / square gate together, as one stick.
    uint8_t px = 128, py = 128;
    stickToPaddles(sourceValue(d, b.source[firstAxis]),
                   sourceValue(d, b.source[firstAxis + 1]), pair, px, py);
    return (paddleIdx & 1) == 0 ? px : py;
}

bool JoystickInput::buttonDown(int buttonIdx) const
{
    if (buttonIdx < 0 || buttonIdx >= kButtons) return false;
    if (active.hostIdx < 0 || active.hostIdx >= kHostCount) return false;
    const DeviceState& d = devices[active.hostIdx];
    if (!d.present) return false;
    return d.buttons[buttonIdx];
}

// Host policy: two players share the port's first two fire lines. No extra
// guest hardware is invented, and the second pad never types keyboard keys.
bool JoystickInput::gamePortButton(int buttonIdx) const
{
    if (twoPlayers()) {
        if (buttonIdx < 0 || buttonIdx > 1) return false;
        const int host = buttonIdx == 0 ? active.hostIdx : secondResolvedHost_;
        return host >= 0 && host < kHostCount && devices[host].present &&
               devices[host].playerFire;
    }
    if (play_.valid)
        return buttonIdx == 0 ? play_.button0 : buttonIdx == 1 && play_.button1;
    return buttonDown(buttonIdx);
}

uint8_t JoystickInput::joyportContacts(int player) const
{
    using S = pom2::SiriusJoyport;
    if (player < 0 || player > 1 || (player == 1 && !twoPlayers())) return 0;
    const int host = player == 0 ? active.hostIdx : secondResolvedHost_;
    if (host < 0 || host >= kHostCount || !devices[host].present) return 0;
    const auto& d = devices[host];
    float axes[2]{};
    for (int i = 0; i < 2; ++i) {
        const int src = player == 0 ? active.source[i] : active.secondSource[i];
        if (sourceAvailable(d, src))
            axes[i] = independentAxis(finiteAxis(sourceValue(d, src), active.invert[player * 2 + i]), active.deadzone);
    }
    // Host policy, not Joyport electronics: half deflection closes a switch.
    uint8_t result = d.playerFire ? S::Fire : 0;
    if (axes[0] < -0.5f || (d.snesButtons & (1u << 6))) result |= S::Leftward;
    if (axes[0] >  0.5f || (d.snesButtons & (1u << 7))) result |= S::Rightward;
    if (axes[1] < -0.5f || (d.snesButtons & (1u << 4))) result |= S::Up;
    if (axes[1] >  0.5f || (d.snesButtons & (1u << 5))) result |= S::Down;
    // Opposing host sources cancel; physical CX40 sticks cannot close both.
    if ((result & (S::Leftward | S::Rightward)) == (S::Leftward | S::Rightward))
        result &= ~(S::Leftward | S::Rightward);
    if ((result & (S::Up | S::Down)) == (S::Up | S::Down)) result &= ~(S::Up | S::Down);
    return result;
}

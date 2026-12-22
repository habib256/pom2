// POM2 — GPL-3.0-or-later
// Drive the real poll() with two simulated GLFW gamepads, without hardware.
#include "JoystickInput.h"
#include <GLFW/glfw3.h>
#include <array>
#include <cassert>
#include <cstdio>

namespace {
std::array<GLFWgamepadstate, 2> pads{};
std::array<bool, 2> connected{true, true};
bool present(int jid) { return jid >= 0 && jid < 2 && connected[jid]; }
}

extern "C" {
int glfwJoystickPresent(int jid) { return present(jid); }
const char* glfwGetJoystickName(int) { return "Simulated gamepad"; }
const float* glfwGetJoystickAxes(int, int* count) { *count = 0; return nullptr; }
const unsigned char* glfwGetJoystickButtons(int, int* count) { *count = 0; return nullptr; }
int glfwJoystickIsGamepad(int jid) { return present(jid); }
int glfwGetGamepadState(int jid, GLFWgamepadstate* state) {
    if (!present(jid)) return GLFW_FALSE;
    *state = pads[jid];
    return GLFW_TRUE;
}
}

int main()
{
    JoystickInput input;
    input.binding().hostIdx = 0;
    input.poll();                         // baseline on an idle pad
    input.poll();
    pads[1].buttons[GLFW_GAMEPAD_BUTTON_START] = GLFW_PRESS;
    input.binding().hostIdx = 1;
    input.poll();
    assert(!input.uiNav().menu && "rebinding fabricated a Start press");
    input.poll();
    assert(!input.uiNav().menu);          // still held, still no new press
    pads[1].buttons[GLFW_GAMEPAD_BUTTON_START] = GLFW_RELEASE;
    input.poll();
    pads[1].buttons[GLFW_GAMEPAD_BUTTON_START] = GLFW_PRESS;
    input.poll();
    assert(input.uiNav().menu);           // a real new press still works
    input.poll();
    assert(!input.uiNav().menu);

    pads[0].axes[GLFW_GAMEPAD_AXIS_LEFT_X] = 1.0f;
    input.binding().hostIdx = 0;
    input.poll();
    assert(!input.uiNav().right && input.uiNav().rightHeld);
    pads[0].axes[GLFW_GAMEPAD_AXIS_LEFT_X] = 0.0f;
    input.poll();
    pads[0].axes[GLFW_GAMEPAD_AXIS_LEFT_X] = 1.0f;
    input.poll();
    assert(input.uiNav().right);          // a new stick push still works

    connected[0] = false;
    input.poll();
    connected[0] = true;
    input.poll();
    assert(!input.uiNav().right && input.uiNav().rightHeld);

    // The in-game routing is ONE rule for both builds (playFromPad): Circle
    // (right, GLFW B / W3C 1) → PB0, Cross (bottom, GLFW A / W3C 0) → PB1.
    // The browser used to fire its raw buttons 0/1, Cross on PB0.
    pads[0] = GLFWgamepadstate{};
    input.poll();
    pads[0].buttons[GLFW_GAMEPAD_BUTTON_A] = GLFW_PRESS;
    input.poll();
    assert(input.play().valid && input.play().button1 && !input.play().button0);
    assert(input.gamePortButton(1) && !input.gamePortButton(0));
    pads[0].buttons[GLFW_GAMEPAD_BUTTON_A] = GLFW_RELEASE;
    pads[0].buttons[GLFW_GAMEPAD_BUTTON_B] = GLFW_PRESS;
    pads[0].buttons[GLFW_GAMEPAD_BUTTON_X] = GLFW_PRESS;
    input.poll();
    assert(input.gamePortButton(0) && !input.gamePortButton(1));
    assert(input.play().spaceEdge);                 // Square, a fresh press
    input.poll();
    assert(!input.play().spaceEdge);                // held: one key only
    {
        using Face = JoystickInput::PadFace;
        Face south{}; south.south = true;
        Face westUp{}; westUp.west = true; westUp.up = true;
        const auto a = JoystickInput::playFromPad(south, Face{}, true);
        assert(a.valid && a.button1 && !a.button0);
        const auto b = JoystickInput::playFromPad(westUp, Face{}, /*prevValid=*/false);
        assert(b.dpadUp && !b.spaceEdge);           // held across a rebind: no press
        const auto c = JoystickInput::playFromPad(westUp, Face{}, true);
        assert(c.spaceEdge && !c.enterEdge);
    }
    std::puts("joystick_navigation: OK");
}

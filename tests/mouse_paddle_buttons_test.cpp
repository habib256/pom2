// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// The host mouse buttons as the game port's PB0-PB2 (GitHub issue #26) —
// pins src/MousePaddleButtons.h, and how its output lands in PaddleInputs.
//
// What is pinned: when the buttons are paddle buttons (the setting, a pad
// plugged in, a captured pointer, a guest that switched the mouse on, the
// kiosk menu), where a press must BEGIN (on the screen, z-order-aware), that
// a press held off the screen stays down, that a dropped press does not come
// back, the remap (incl. the middle button's capture-toggle job), the
// settings spelling, and that the buttons reach a ][+ (no Apple keys there)
// and obey `game_port_connected`. Header-only, no windowing stack.

#include "MousePaddleButtons.h"
#include "PaddleInputs.h"

#include <cassert>
#include <cstdio>
#include <cstring>

using namespace pom2::mousepaddle;

namespace {

using Down = std::array<bool, kHostButtons>;
constexpr Down kUp{ false, false, false };
constexpr Down kL { true,  false, false };
constexpr Down kR { false, true,  false };
constexpr Down kM { false, false, true  };

Context onScreen()
{
    Context c;              // Auto, no pad, nothing captured
    c.screenHovered = true;
    return c;
}

void testSettingDecidesWhen()
{
    Context c = onScreen();
    assert(active(c));                         // Auto + no controller: the issue's case
    c.padPresent = true;
    assert(!active(c));                        // Auto steps aside for a real pad
    c.paddleMouse = true;
    assert(active(c));                         // …unless the mouse IS the paddle (INPUT-003)
    c.paddleMouse = false;
    c.mode = Mode::On;
    assert(active(c));                         // On: even with a pad
    c.mode = Mode::Off;
    c.padPresent = false;
    assert(!active(c));
    assert(std::strcmp(inactiveReason(c), "off") == 0);
    std::puts("  ok: off / auto (no pad, or paddle mouse) / on");
}

void testTheMouseOwnsItsClicks()
{
    Context c = onScreen();
    c.mode = Mode::On;
    c.grabbed = true;
    assert(!active(c));                        // captured: the Mouse Card's
    assert(inactiveReason(c) != nullptr);
    c.grabbed = false;
    c.guestMouseOn = true;
    assert(!active(c));                        // a mouse program: Open-Apple+click is a modifier
    c.guestMouseOn = false;
    c.mouseCardPlugged = true;
    assert(active(c));                         // a card merely in the slot is no reason
    c.gamePortBusy = true;
    assert(!active(c));                        // kiosk menu / SNES MAX
    c.gamePortBusy = false;
    assert(inactiveReason(c) == nullptr);
    std::puts("  ok: captured pointer / guest mouse on / busy port win");
}

void testPressMustBeginOnTheScreen()
{
    Tracker t;
    const Mapping m;                           // left PB0, right PB1, PB2 none
    Context c = onScreen();

    auto out = t.update(c, m, kL);
    assert(out[0] && !out[1] && !out[2]);      // left on the screen = PB0
    c.screenHovered = false;                   // pointer runs off the edge
    out = t.update(c, m, kL);
    assert(out[0]);                            // held press stays down
    out = t.update(c, m, kUp);
    assert(!out[0]);                           // released

    // Press on a panel (or a menu drawn over the screen), drag onto it.
    c.screenHovered = false;
    out = t.update(c, m, kL);
    assert(!out[0]);
    c.screenHovered = true;
    out = t.update(c, m, kL);
    assert(!out[0]);                           // never becomes fire mid-press
    out = t.update(c, m, kUp);
    out = t.update(c, m, kR);
    assert(!out[0] && out[1]);                 // a fresh press on the screen does
    std::puts("  ok: a press counts only if it begins on the screen, and holds off it");
}

void testDroppedPressStaysDropped()
{
    Tracker t;
    const Mapping m;
    Context c = onScreen();
    assert(t.update(c, m, kL)[0]);
    c.grabbed = true;                          // capture while held
    assert(!t.update(c, m, kL)[0]);
    c.grabbed = false;                         // released capture, button still down
    assert(!t.update(c, m, kL)[0]);            // no resurrection
    t.update(c, m, kUp);
    assert(t.update(c, m, kL)[0]);

    // A press made while inactive does not arm when the feature comes back.
    Tracker t2;
    c.mode = Mode::Off;
    assert(!t2.update(c, m, kL)[0]);
    c.mode = Mode::Auto;
    assert(!t2.update(c, m, kL)[0]);

    // reset() with the button down: a fresh press is needed.
    Tracker t3;
    t3.reset(kL);
    assert(!t3.update(c, m, kL)[0]);
    std::puts("  ok: a dropped press needs a new press");
}

void testRemapAndMiddle()
{
    Tracker t;
    Mapping m;
    m.pb = { kRight, kLeft, kMiddle };
    Context c = onScreen();
    auto out = t.update(c, m, kL);
    assert(!out[0] && out[1] && !out[2]);      // left → PB1
    t.update(c, m, kUp);
    out = t.update(c, m, kM);
    assert(out[2]);                            // middle → PB2 with no Mouse Card
    t.update(c, m, kUp);

    c.mouseCardPlugged = true;                 // middle is now the capture toggle
    assert(!usable(c, kMiddle) && usable(c, kLeft));
    out = t.update(c, m, kM);
    assert(!out[2]);
    t.update(c, m, kUp);
    c.mouseCardPlugged = false;
    c.voxelView = true;                        // …or the voxel camera's pan
    assert(!t.update(c, m, kM)[2]);
    t.update(c, m, kUp);
    c.voxelView = false;

    m.pb = { kLeft, kLeft, kNone };            // one button may feed two PBs
    out = t.update(c, m, kL);
    assert(out[0] && out[1] && !out[2]);
    std::puts("  ok: remap, middle inert while it toggles capture, one button to two PBs");
}

void testSettingsSpelling()
{
    static_assert(parseMode("off") == Mode::Off);
    static_assert(parseMode("on") == Mode::On);
    static_assert(parseMode("auto") == Mode::Auto);
    static_assert(parseMode("typo") == Mode::Auto);       // a typo keeps the default
    for (Mode md : { Mode::Off, Mode::Auto, Mode::On })
        assert(parseMode(modeKey(md)) == md);
    for (int b = kNone; b < kHostButtons; ++b)
        assert(parseButton(buttonKey(b), 99) == b);
    assert(parseButton("bogus", kRight) == kRight);
    const Mapping def;
    for (int pb = 0; pb < kPaddleButtons; ++pb) assert(def.pb[pb] == Mapping::defaultFor(pb));
    assert(def.pb[0] == kLeft && def.pb[1] == kRight && def.pb[2] == kNone);
    std::puts("  ok: settings round-trip, defaults left/right/none");
}

// The tracker's output is fed to the GAME-PORT side of PB0-PB2, not to the
// Apple-key latch: a ][+ has no Apple keys, and `game_port_connected` off
// means no controller to stand in for.
void testReachesTheGamePort()
{
    pom2::PaddleInputs p;
    p.setPaddleButton(0, true);
    assert(p.button0(/*iiPlus=*/true));        // a ][+ game sees it
    assert(p.button0(/*iiPlus=*/false));       // and a //e one
    p.setOpenAppleKey(true);
    p.setPaddleButton(0, false);
    assert(!p.button0(true));                  // the Apple-key path would NOT reach a ][+
    p.setOpenAppleKey(false);

    p.setConnected(false);
    p.setPaddleButton(0, true);
    assert(!p.button0(false));                 // //e, nothing plugged: released
    p.setConnected(true);

    p.setPaddleButton(2, true);                // PB2 grounds when pressed (PaddleInputs.h)
    assert(!p.button2(false));
    p.setPaddleButton(2, false);
    assert(p.button2(false));
    std::puts("  ok: game-port side — reaches a ][+, obeys game_port_connected");
}

}  // namespace

int main()
{
    std::puts("mouse_paddle_buttons:");
    testSettingDecidesWhen();
    testTheMouseOwnsItsClicks();
    testPressMustBeginOnTheScreen();
    testDroppedPressStaysDropped();
    testRemapAndMiddle();
    testSettingsSpelling();
    testReachesTheGamePort();
    std::puts("mouse_paddle_buttons: all passed");
    return 0;
}

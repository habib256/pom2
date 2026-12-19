// SPDX-License-Identifier: GPL-3.0-or-later
#include "MainWindow.h"
#include "EmulationController.h"
#include "JoystickInput.h"
#include "joystickpanel/JoystickPanel_ImGui.h"
#include "Settings.h"

#include <algorithm>
#include <utility>

void MainWindow::restoreJoystickSettings()
{
    // The whole Joystick panel binding, not just the square gate:
    // the pad the user chose, the deadzone they dialled and the two
    // invert flags all used to reset to defaults on every launch.
    auto& jb = joystick->binding();
    jb.keyboard = settings->getBool("joystick_keyboard", false);
    const int secondHost = settings->getInt("joystick_second_host", -1);
    jb.secondHost = JoystickInput::validSecondHost(secondHost) ? secondHost : -1;
    for (int i = 0; i < 2; ++i) {
        const int source = settings->getInt("joystick_second_source_" + std::to_string(i), jb.secondSource[i]);
        if (JoystickInput::validSource(source)) jb.secondSource[i] = source;
    }
    jb.squareGate = settings->getBool("joystick_square_gate", jb.squareGate);
    jb.deadzone   = std::clamp(
        settings->getFloat("joystick_deadzone", jb.deadzone), 0.0f, 0.9f);
    jb.invert[0]  = settings->getBool("joystick_invert_x", jb.invert[0]);
    jb.invert[1]  = settings->getBool("joystick_invert_y", jb.invert[1]);
    jb.invert[2]  = settings->getBool("joystick_invert_right_x", jb.invert[2]);
    jb.invert[3]  = settings->getBool("joystick_invert_right_y", jb.invert[3]);
    for (int i = 0; i < 4; ++i) {
        const int src = settings->getInt(
            "joystick_source_pdl" + std::to_string(i), jb.source[i]);
        if (JoystickInput::validSource(src)) jb.source[i] = src;
        const int paddleMode = settings->getInt("joystick_mode_pdl" + std::to_string(i), JoystickInput::Joystick);
        if (JoystickInput::validMode(paddleMode)) jb.mode[i] = paddleMode;
        jb.velocitySpeed[i] = JoystickInput::validVelocitySpeed(settings->getFloat(
            "joystick_speed_pdl" + std::to_string(i), 1.0f));
    }
    // -2 is "automatic" (also the absent-key default), and
    // a persisted -1 means the user chose "(none)" and the
    // auto-binder has to keep its hands off (markBindingExplicit).
    const int host = settings->getInt("joystick_host", JoystickInput::kAutomaticHost);
    if (host != JoystickInput::kAutomaticHost) {
        jb.hostIdx = (host >= 0 && host < JoystickInput::kHostCount)
                         ? host : -1;
        joystick->markBindingExplicit();
    }
}

void MainWindow::saveJoystickSettings(int joyportMode)
{
    if (!settings) return;
    const auto& bind = joystick->binding();
    settings->setInt("joystick_joyport", joyportMode);
    settings->setBool ("joystick_keyboard", bind.keyboard);
    settings->setInt("joystick_second_host", bind.secondHost);
    for (int i = 0; i < 2; ++i)
        settings->setInt("joystick_second_source_" + std::to_string(i), bind.secondSource[i]);
    settings->setBool ("joystick_square_gate", bind.squareGate);
    settings->setInt  ("joystick_host", joystick->hostPreference());
    settings->setFloat("joystick_deadzone",    bind.deadzone);
    settings->setBool ("joystick_invert_x",    bind.invert[0]);
    settings->setBool ("joystick_invert_y",    bind.invert[1]);
    settings->setBool ("joystick_invert_right_x", bind.invert[2]);
    settings->setBool ("joystick_invert_right_y", bind.invert[3]);
    for (int i = 0; i < 4; ++i) {
        settings->setInt("joystick_source_pdl" + std::to_string(i),
                         bind.source[i]);
        settings->setInt("joystick_mode_pdl" + std::to_string(i), bind.mode[i]);
        settings->setFloat("joystick_speed_pdl" + std::to_string(i), bind.velocitySpeed[i]);
    }
}

void MainWindow::renderJoystickPanelWindow()
{
    if (!show(pom2::PanelId::Joystick)) return;

    pom2::JoystickPanel_ImGui::Snapshot snap;
    {
        auto st = controller->lockState();
        snap.joyportMode = st.memory().joyportMode();
        snap.joyportAvailable = !st.memory().isIIcClass();
        snap.gamePortConnected = st.memory().gamePortConnected();
    }
    for (int h = 0; h < JoystickInput::kHostCount; ++h) {
        const auto& d = joystick->deviceState(h);
        if (!d.present) continue;
        pom2::JoystickPanel_ImGui::HostDevice hd;
        hd.index   = h;
        hd.name    = d.name;
        hd.axis    = d.axis;
        hd.trigger = d.trigger;
        hd.raw     = d.raw;
        hd.rawCount = d.rawCount;
        hd.buttons = d.buttons;
        snap.hosts.push_back(std::move(hd));
    }
    const auto& cf = joystick->binding();
    snap.mode = cf.mode;
    snap.velocitySpeed = cf.velocitySpeed;
    snap.automaticHost = joystick->hostPreference() == JoystickInput::kAutomaticHost;
    snap.keyboard = cf.keyboard;
    snap.secondHost = cf.secondHost;
    snap.secondResolvedHost = joystick->secondHostIndex();
    snap.secondSource = cf.secondSource;
    snap.hostIdx    = cf.hostIdx;
    snap.deadzone   = cf.deadzone;
    snap.invert     = cf.invert;
    snap.squareGate = cf.squareGate;
    snap.source     = cf.source;
    for (int i = 0; i < 4; ++i) snap.appleIIPaddle[i] = joystick->paddleValue(i);
    for (int i = 0; i < 3; ++i) snap.appleIIButton[i] = joystick->gamePortButton(i);
    if (keyboardJoystick_.active()) {
        for (int i = 0; i < 2; ++i) {
            snap.appleIIPaddle[i] = keyboardJoystick_.paddle(i);
            snap.appleIIButton[i] |= keyboardJoystick_.button(i);
        }
    }
    // Issue #26: the mouse buttons as PB0-PB2, with the verdict the last
    // game-port poll reached (MousePaddleButtons.h).
    {
        const auto map = mousePaddleButtonsMapping();
        snap.mouseButtonsMode = static_cast<int>(mousePaddleButtonsMode());
        snap.mouseButtonsMap  = map.pb;
        const char* why = pom2::mousepaddle::inactiveReason(mousePaddleLastCtx_);
        snap.mouseButtonsStatus = why ? why : "";
        snap.mouseMiddleInert = !pom2::mousepaddle::usable(mousePaddleLastCtx_,
                                                           pom2::mousepaddle::kMiddle);
        for (int i = 0; i < 3; ++i)
            snap.appleIIButton[i] |= mousePaddleTracker_.held(map.pb[i]);
    }

    auto result = joystickPanel->render("Joystick", show(pom2::PanelId::Joystick), snap);
    if (result.mouseButtonsChanged) {
        setMousePaddleButtonsMode(static_cast<pom2::mousepaddle::Mode>(
            std::clamp(result.mouseButtonsMode, 0, 2)));
        for (int i = 0; i < 3; ++i) setMousePaddleButtonMapping(i, result.mouseButtonsMap[i]);
    }
    if (result.centreMask) joystick->centrePaddles(result.centreMask);
    if (result.changed) {
        {
            auto st = controller->lockState();
            if (static_cast<int>(st.memory().joyportMode()) != result.joyportMode)
                controller->noteWiringChangedLocked();   // a recording cannot keep it
            st.memory().setJoyportMode(result.joyportMode);
        }
        auto& bind = joystick->binding();
        if (bind.keyboard != result.keyboard) keyboardJoystick_.setActive(false);
        bind.keyboard = result.keyboard;
        bind.secondHost = result.secondHost;
        bind.secondSource = result.secondSource;
        if (result.hostPicked) {
            if (result.automaticHost) joystick->useAutomaticBinding();
            else {
                bind.hostIdx = result.hostIdx;
                joystick->markBindingExplicit();
            }
        }
        bind.deadzone   = result.deadzone;
        bind.invert     = result.invert;
        bind.squareGate = result.squareGate;
        bind.source     = result.source;
        bind.mode = result.mode;
        bind.velocitySpeed = result.velocitySpeed;
        saveJoystickSettings(result.joyportMode);
    }
}

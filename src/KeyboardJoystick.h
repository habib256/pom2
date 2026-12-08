// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace pom2 {

// Host input policy, independent of GLFW and the emulated hardware.
// Remember physical tokens so a release still works after a layout/modifier
// change. Suspend drops held keys; auto-repeat must not rearm them.
class KeyboardJoystick {
public:
    enum Control { None = -1, Left, Right, Up, Down, Fire0, Fire1 };

    static constexpr Control control(int key, char layoutLetter) {
        switch (key) {
        case 263: return Left;
        case 262: return Right;
        case 265: return Up;
        case 264: return Down;
        default: return layoutLetter == 'X' ? Fire0 :
                        layoutLetter == 'Z' ? Fire1 : None;
        }
    }

    void setActive(bool active) {
        active_ = active;
        if (!active) { held_.clear(); suppressCharacter_ = false; }
    }
    bool active() const { return active_; }

    // down=false is release; repeat never starts a new hold. Chords with
    // Ctrl/Alt/Super keep their normal meaning; Shift/caps lock are allowed.
    bool key(int token, Control control, bool down, bool repeat, bool chord) {
        suppressCharacter_ = false;
        const auto key = std::find_if(held_.begin(), held_.end(),
                                      [token](const Held& h) { return h.token == token; });
        const bool owned = key != held_.end();
        if (!down || chord) {
            if (owned) held_.erase(key);
            return !down && owned;
        }
        if (!active_ || token < 0) return false;
        if (owned) return suppressCharacter_ = true;
        if (control == None) return false;
        if (!repeat) held_.push_back({token, control});
        return suppressCharacter_ = true;
    }

    bool suppressCharacter() const { return suppressCharacter_; }
    std::uint8_t paddle(int axis) const {
        const bool negative = held(axis == 0 ? Left : Up);
        const bool positive = held(axis == 0 ? Right : Down);
        return negative == positive ? 128 : negative ? 0 : 255;
    }
    bool button(int index) const { return held(index == 0 ? Fire0 : Fire1); }

private:
    struct Held { int token; Control control; };

    bool held(Control control) const {
        return std::any_of(held_.begin(), held_.end(),
                           [control](const Held& h) { return h.control == control; });
    }

    bool active_ = false;
    bool suppressCharacter_ = false;
    std::vector<Held> held_;
};
} // namespace pom2

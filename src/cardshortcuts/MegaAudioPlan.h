// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "CardShortcutMenu.h"
#include <algorithm>

namespace pom2 {

// [B] a2heaven MEGA Audio User's Guide (2017-11-26), pp. 4, 13.
// Each device decodes a logical slot. The four DACs share one S.A.M. slot.
// Only additions go to the host: a temporary live card must reserve its
// slot without silently becoming part of the user's saved configuration.
struct MegaAudioPlan {
    std::array<std::string, 8> add{};
    std::string summary;
    bool available = false;
};

inline MegaAudioPlan planMegaAudio(const CardShortcutMachine& m, bool full)
{
    if (!m.cfg) return {{}, "No machine", false};
    if (m.stagedSlotChanges)
        return {{}, "Apply or discard pending slot edits first.", false};
    MegaAudioPlan result;
    auto slots = m.plan;
    auto ensure = [&](const char* key, int count, int home, const char* label) {
        if (std::count(slots.begin() + 1, slots.end(), key) >= count) return true;
        CardShortcut choice;
        choice.cardKey = key;
        choice.homeSlot = home;
        for (int s : cardShortcutSlots(choice, m)) {
            if (!slots[s].empty()) continue;
            result.add[s] = slots[s] = key;
            if (!result.summary.empty()) result.summary += ", ";
            result.summary += std::string(label) + " in slot " + std::to_string(s);
            return true;
        }
        return false;
    };
    if (!ensure("megaaudio", 1, 4, "Mockingboard") ||
        !ensure("megaaudio", 2, 5, "Mockingboard") ||
        (full && (!ensure("alf", 1, 2, "ALF") || !ensure("megaaudio_sam", 1, 1, "SAM"))))
        return {{}, "Not enough free expansion slots. Check Slot Configuration.", false};
    result.available = !result.summary.empty();
    if (!result.available) result.summary = "Already installed";
    return result;
}

} // namespace pom2

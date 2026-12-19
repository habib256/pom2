// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CardShortcutMenu.h"
#include <optional>

namespace pom2::cardshortcuts {
using Selection = std::optional<CardShortcutAction>;
Selection drawGraphics(const CardShortcutMachine&);
Selection drawMegaAudio(const CardShortcutMachine&);
Selection drawZ80(const CardShortcutMachine&, bool premium);

enum class Answer { Pending, Cancelled, Stale, Accepted };
struct Decision {
    Answer answer;
    int slot = -1;
};
Decision drawConfirm(const CardShortcutConfirm&, const CardShortcutMachine&);
} // namespace pom2::cardshortcuts

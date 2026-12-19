// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CassetteDeck_ImGui.h"

class EmulationController;

namespace pom2 {
CassetteDeck_ImGui::DeckSnapshot captureCassetteDeck(EmulationController& ctrl);
void applyCassetteCommands(EmulationController& ctrl,
                           const std::vector<CassetteDeck_ImGui::Command>& commands);
}

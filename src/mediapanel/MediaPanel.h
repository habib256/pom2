// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "MountableMediaCard.h"
#include <string>
#include <utility>
#include <vector>

class EmulationController;
namespace pom2 {
class SlotConfigurationCoordinator;
enum class SystemProfile;

namespace mediapanel {
struct Bay {
    MediaBayInfo info;
    std::vector<std::pair<std::string, std::string>> types;

    bool unassigned() const {
        return !info.loaded && info.supportsTypeSelect && info.typeKey.empty() &&
               info.lastError.empty() && info.persistenceError.empty();
    }
    bool canEject() const { return info.loaded && info.path != "(session disk)"; }
};

enum class Kind { DiskII, Liron, Hdv, Other };
struct Card {
    int slot = 0;
    Kind kind = Kind::Other;
    std::string heading;
    std::vector<int> counts;
    std::vector<Bay> bays;
    std::string unreachable;
    bool warnRom255 = false;

    // Liron assigns unit 1 to the first populated bay. Other firmware
    // starts at drive 1 / unit 0 even when later drives are loaded.
    int bootBay() const {
        for (int i = 0; i < static_cast<int>(bays.size()); ++i) {
            if (bays[i].info.loaded) return i;
            if (kind != Kind::Liron) break;
        }
        return -1;
    }
};

std::vector<Card> capture(EmulationController&, const SlotConfigurationCoordinator&, SystemProfile);
} // namespace mediapanel
} // namespace pom2

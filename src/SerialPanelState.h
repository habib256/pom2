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

#pragma once

#include "SuperSerialCard.h"

#include <chrono>
#include <cstdint>
#include <map>

namespace pom2 {

// Each window owns its tab drafts and frozen samples. A rebuild may replace
// a card without changing its slot, so discard the entire previous generation.
class SerialPanelState {
public:
    struct TrafficView {
        bool frozen = false;
        int direction = 0;
        int encoding = 0;
        SuperSerialCard::SerialDiagnostics held;
        std::chrono::steady_clock::time_point heldAt{};
    };

    struct Tab {
        explicit Tab(int port) : portDraft(port ? port : SuperSerialCard::kDefaultPort) {}
        int portDraft;
        char host[254] = "127.0.0.1";
        TrafficView traffic;
    };

    Tab& tab(std::uint32_t generation, int slot, int port)
    {
        if (generation_ != generation) {
            tabs_.clear();
            generation_ = generation;
        }
        return tabs_.try_emplace(slot, port).first->second;
    }

private:
    std::uint32_t generation_ = 0;
    std::map<int, Tab> tabs_;
};

} // namespace pom2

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

#include <cstdint>
#include <vector>

class EmulationController;

namespace pom2 {

// One pair of reusable buffers per window. Refresh before each visible editor:
// an earlier editor in the same frame may have written to either page.
class EditorMemorySnapshot {
public:
    using Bank = std::vector<std::uint8_t>;
    void capture(EmulationController& controller);
    const Bank& main() const { return main_; }
    const Bank* aux() const { return hasAux_ ? &aux_ : nullptr; }

private:
    Bank main_, aux_;
    bool hasAux_ = false;
};

} // namespace pom2

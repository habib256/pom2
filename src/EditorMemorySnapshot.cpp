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

#include "EditorMemorySnapshot.h"
#include "EmulationController.h"
#include "Memory.h"

#include <algorithm>

namespace pom2 {

void EditorMemorySnapshot::capture(EmulationController& controller)
{
    // Allocate before taking the machine lock. Both planes must describe
    // the same instant, including when RamWorks maps a different CPU bank.
    constexpr std::size_t bytes = 0x10000;
    main_.resize(bytes);
    aux_.resize(bytes);
    auto state = controller.lockState();
    const Memory& memory = state.memory();
    std::copy_n(memory.data(), bytes, main_.data());
    hasAux_ = memory.isIIE();
    if (hasAux_) std::copy_n(memory.videoAuxData(), bytes, aux_.data());
}

} // namespace pom2

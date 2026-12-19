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

#include <cassert>

int main()
{
    EmulationController controller;
    pom2::EditorMemorySnapshot snapshot;
    {
        auto state = controller.lockState();
        auto& memory = state.memory();
        memory.setIIEMode(true);
        memory.setRamWorksBanks(8);
        memory.mainRamData()[0x2000] = 0x81;
        memory.videoAuxDataMutable()[0x4000] = 0x42;
        memory.memWrite(0xC073, 3);
        assert(memory.ramWorksBank() == 3);
        memory.auxDataMutable()[0x4000] = 0x33;
    }
    snapshot.capture(controller);
    assert(snapshot.main().size() == 65536 && snapshot.main()[0x2000] == 0x81);
    assert(snapshot.aux() && snapshot.aux()->size() == 65536);
    assert((*snapshot.aux())[0x4000] == 0x42);
    {
        auto state = controller.lockState();
        state.memory().videoAuxDataMutable()[0x4000] = 0x7f;
    }
    // A snapshot is stable until the next editor explicitly refreshes it.
    assert((*snapshot.aux())[0x4000] == 0x42);
    snapshot.capture(controller);
    assert((*snapshot.aux())[0x4000] == 0x7f);
    {
        auto state = controller.lockState();
        state.memory().setIIEMode(false);
    }
    snapshot.capture(controller);
    assert(!snapshot.aux());
}

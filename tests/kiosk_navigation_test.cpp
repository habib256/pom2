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

#include "kiosk/KioskNavigation.h"
#include <cassert>

using namespace pom2::kiosk;

int main()
{
    static_assert(keyCount == 43 && rowCount == 5);
    static_assert(keys[36].ascii == ' ' && keys[37].ascii == 13 && keys[38].ascii == 27);
    static_assert(keys[39].ascii == 8 && keys[40].ascii == 11);
    static_assert(keys[41].ascii == 10 && keys[42].ascii == 21);
    static_assert(moveKey(0, -1, 0) == 36 && moveKey(42, 1, 0) == 6);
    static_assert(moveKey(19, 1, 0) == 28 && moveKey(28, 1, -1) == 34);
    static_assert(moveKey(10, 0, -1) == 10 && moveKey(9, 0, 1) == 9);
    static_assert(moveSelection(0, 0, 1) == 0 && moveSelection(0, 1, -1) == 0);
    static_assert(moveSelection(0, 5, -1) == 4 && moveSelection(4, 5, 1) == 0);
    static_assert(moveSelection(2, 5, -10) == 0 && moveSelection(2, 5, 10) == 4);
    for (int i = 0; i < keyCount; ++i) {
        assert(moveKey(i, 0, 0) == i);
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                const int next = moveKey(i, y, x);
                assert(next >= 0 && next < keyCount);
            }
    }
}

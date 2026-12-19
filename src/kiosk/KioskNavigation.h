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

#include <algorithm>
#include <cstdint>
#include <iterator>

namespace pom2::kiosk {

// The keyboard latch receives a single Apple II character per press.
struct Key { const char* label; std::uint8_t ascii; };
inline constexpr Key keys[] = {
    {"1",'1'},{"2",'2'},{"3",'3'},{"4",'4'},{"5",'5'},
    {"6",'6'},{"7",'7'},{"8",'8'},{"9",'9'},{"0",'0'},          // row 0 (10)
    {"Q",'Q'},{"W",'W'},{"E",'E'},{"R",'R'},{"T",'T'},
    {"Y",'Y'},{"U",'U'},{"I",'I'},{"O",'O'},{"P",'P'},          // row 1 (10)
    {"A",'A'},{"S",'S'},{"D",'D'},{"F",'F'},{"G",'G'},
    {"H",'H'},{"J",'J'},{"K",'K'},{"L",'L'},                    // row 2 (9)
    {"Z",'Z'},{"X",'X'},{"C",'C'},{"V",'V'},{"B",'B'},
    {"N",'N'},{"M",'M'},                                        // row 3 (7)
    {"SPACE",' '},{"RET",0x0D},{"ESC",0x1B},
    {"\xe2\x86\x90",0x08},{"\xe2\x86\x91",0x0B},
    {"\xe2\x86\x93",0x0A},{"\xe2\x86\x92",0x15},                // row 4 (7)
};
inline constexpr int keyCount = static_cast<int>(std::size(keys));
inline constexpr int rowStart[] = {0, 10, 20, 29, 36, keyCount};
inline constexpr int rowCount = static_cast<int>(std::size(rowStart)) - 1;

// Single steps wrap. Page jumps in the games list stop at either end.
constexpr int moveSelection(int index, int count, int delta)
{
    if (count <= 0) return 0;
    if (delta == 1 || delta == -1) return (index + delta + count) % count;
    return std::clamp(index + delta, 0, count - 1);
}

// Vertical movement wraps and preserves the column where possible.
// On a diagonal, enter the new row before applying the horizontal step.
constexpr int moveKey(int index, int vertical, int horizontal)
{
    if (index < 0 || index >= keyCount) return 0;
    int row = 0;
    while (index >= rowStart[row + 1]) ++row;
    const int column = index - rowStart[row];
    row = moveSelection(row, rowCount, vertical);
    const int first = rowStart[row];
    const int last = rowStart[row + 1] - 1;
    return std::clamp(std::min(first + column, last) + horizontal, first, last);
}

} // namespace pom2::kiosk

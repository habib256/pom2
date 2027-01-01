// SPDX-License-Identifier: GPL-3.0-or-later
#include "cheats.hpp"
#include <cstdio>

int main()
{
    using pom2::libretro::parseCheat;
    int failures = 0;
    for (auto code : {"000400C1", "$000400C1", "0x000400C1", "0X000400C1", "$400:C1"}) {
        const auto writes = parseCheat(code);
        if (!writes || writes->size() != 1 || writes->front().address != 0x400 ||
            writes->front().value != 0xC1) {
            std::printf("wrong write for %s\n", code);
            ++failures;
        }
    }
    for (auto bad : {"040?01FF", "000400$A", "0400:12+040?01FF", "02000000"}) {
        if (parseCheat(bad)) { std::printf("accepted %s\n", bad); ++failures; }
    }
    const auto pair = parseCheat("0400?C5:C1+10400=AA");
    return failures || !pair || pair->size() != 2 || pair->front().compare != 0xc5;
}

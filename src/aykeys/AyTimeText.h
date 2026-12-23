// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A tune's position as the AY Keyboard shows it: minutes:seconds.tenths.
// Rounded to tenths BEFORE the minutes are split off: rounding the seconds
// alone showed 59.96 s as "0:60.0".
#ifndef POM2_AYKEYS_AY_TIME_TEXT_H
#define POM2_AYKEYS_AY_TIME_TEXT_H

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace aykeys {

inline std::string timeText(double seconds)
{
    const long tenths = std::lround(std::max(0.0, seconds) * 10.0);
    char b[48];
    std::snprintf(b, sizeof b, "%ld:%02ld.%ld", tenths / 600, tenths / 10 % 60, tenths % 10);
    return b;
}

}  // namespace aykeys

#endif  // POM2_AYKEYS_AY_TIME_TEXT_H

// SPDX-License-Identifier: GPL-3.0-or-later
#include "toolbar/ToolbarClock.h"
#include <cstdio>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

int main()
{
    using Profile = pom2::SystemProfile;
    pom2::ToolbarClock clock;
    constexpr double stock = 1023000;
    constexpr double fast = 4000000;
    constexpr auto iie = Profile::AppleIIe;
    CHECK(!clock.sample(iie, false, stock, stock, 0).visible);
    CHECK(clock.sample(iie, true, fast, stock, 1).visible);
    CHECK(clock.sample(iie, true, stock, stock, 1.052).hz == fast);
    const auto slow = clock.sample(iie, true, stock, stock, 2);
    CHECK(slow.hz == stock && slow.visible);
    CHECK(clock.sample(iie, true, fast, stock, 3).visible);
    const auto unplugged = clock.sample(iie, false, stock, stock, 3.1);
    CHECK(unplugged.hz == stock && !unplugged.visible);
    CHECK(clock.sample(Profile::AppleIIcPlus, true, stock, stock, 4).visible);
    CHECK(clock.sample(Profile::AppleIIcPlus, true, fast, stock, 5).hz == fast);
    const auto switched = clock.sample(iie, true, stock, stock, 5.1);
    CHECK(switched.hz == stock && !switched.visible);
}

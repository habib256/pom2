// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <vector>

namespace pom2::thumbnail {
struct Picture {
    std::string path;
    int w = 0, h = 0;
    std::vector<unsigned char> rgba;
};
}

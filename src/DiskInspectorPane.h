// POM2 — GPL-3.0-or-later
#pragma once

#include <string>
#include <vector>

namespace pom2 {
struct DiskInspectorPane {
    int drive = -1;
    std::string path;
    unsigned int texture = 0;
    bool colorTexture = true;
    int trackStep = 4;
    std::vector<unsigned> counts;
};
} // namespace pom2

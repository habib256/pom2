// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <string>

namespace pom2 {

// A mount elsewhere updates an untouched field, but must not overwrite
// a path the user is still editing. Rebuilt cards start with fresh fields.
class MediaPathDraft {
public:
    std::string& sync(const std::string& live)
    {
        if (text_ == previous_) text_ = live;
        previous_ = live;
        return text_;
    }

private:
    std::string text_;
    std::string previous_;
};

struct MediaPanelPaths {
    static constexpr int maxBays = 14;  // Liron chain
    std::array<std::array<MediaPathDraft, maxBays>, 8> bays;
    std::array<std::array<MediaPathDraft, 2>, 8> drives;

    void syncTopology(uint32_t generation)
    {
        if (generation == generation_) return;
        for (auto& row : bays) row.fill({});
        for (auto& row : drives) row.fill({});
        generation_ = generation;
    }

private:
    uint32_t generation_ = 0;
};

} // namespace pom2

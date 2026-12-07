// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace hgrpaint {

// HGR Paint marks raw 8 KiB pages in the final eight screen-hole bytes.
constexpr char kHgrPageTag[] = "POM1HGR";
constexpr int kHgrPageTagOffset = 0x1FF8;

inline bool isTaggedHgrPage(const std::vector<uint8_t>& bytes)
{
    return bytes.size() == kHgrPageTagOffset + sizeof(kHgrPageTag) &&
           std::memcmp(bytes.data() + kHgrPageTagOffset, kHgrPageTag, sizeof(kHgrPageTag)) == 0;
}

} // namespace hgrpaint

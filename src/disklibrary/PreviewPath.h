// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Utf8Path.h"
#include <cstdint>
#include <filesystem>
#include <string>

namespace pom2::thumbnail {
// A disk stays recognisable after a write. Keep unrelated copies with the
// same basename separate, even when the library finds them via relative paths.
inline std::filesystem::path previewPath(const std::filesystem::path& root,
                                         const std::string& disk)
{
    std::error_code ec;
    auto absolute = std::filesystem::absolute(fsPath(disk), ec);
    const auto key = ec ? disk : utf8(absolute.lexically_normal());
    // Stable FNV-1a, independent of the platform's std::hash implementation.
    std::uint64_t id = 14695981039346656037ULL;
    for (unsigned char c : key) id = (id ^ c) * 1099511628211ULL;
    return root / "Captures" / (std::to_string(id) + ".png");
}
}

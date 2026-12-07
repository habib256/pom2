// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

struct DiskFilePreview {
    std::string format;
    std::string text;
    std::string message;
    std::vector<uint32_t> rgba;
    int width = 0;
    int height = 0;
};

DiskFilePreview previewDiskFile(bool prodos, uint8_t type, uint16_t aux,
                                const std::vector<uint8_t>& bytes);

}

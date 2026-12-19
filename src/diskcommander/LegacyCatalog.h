// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

// Pascal and RDOS store contiguous runs. Gutenberg chains and the Infocom
// story are gathered into data, so offset/length is a run in every case.
struct LegacyCatalog {
    struct Entry {
        std::string name;
        uint32_t offset, length;
        uint8_t type;
        uint16_t aux;
        bool readable = true;
    };
    std::string format, volume;
    std::vector<uint8_t> data;
    std::vector<Entry> entries;

    bool gutenberg(const std::vector<uint8_t>& image);
    bool infocom(const std::vector<uint8_t>& image);
    // Not pascal(): windows.h defines that word as a macro.
    bool smallDos(const std::vector<uint8_t>& dosOrder);
    bool appendPascal(std::string name, const std::vector<uint8_t>& bytes, std::string& error);
    bool pascalVolume(const std::vector<uint8_t>& blocks);
    // Sector images in DOS order (13-sector images in address-field order).
    // For WOZ, present marks only sectors whose address and data verified.
    bool rdos(const std::vector<uint8_t>& image, const std::vector<bool>& present);
};

}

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
    // Pascal edits work on a copy and read it back: refused, nothing changes.
    // The first gap that holds the whole file is used; `date` is Pascal's.
    static constexpr uint8_t kPascalCode = 2, kPascalText = 3, kPascalData = 5;
    bool writePascal(std::string name, uint8_t kind, const std::vector<uint8_t>& bytes, bool replace,
                     uint16_t date, std::string& error);
    bool removePascal(const std::string& name, std::string& error);
    bool renamePascal(const std::string& name, std::string newName, std::string& error);
    /// A name the Pascal Filer can type back: 1-15 characters, upper case.
    static bool pascalName(std::string& name);
    struct PascalRoom { unsigned blocks = 0, largest = 0, entries = 0; };
    PascalRoom pascalRoom() const;
    /// A new data file (writePascal, never replacing, undated).
    bool appendPascal(std::string name, const std::vector<uint8_t>& bytes, std::string& error);
    bool pascalVolume(const std::vector<uint8_t>& blocks);
    // Sector images in DOS order (13-sector images in address-field order).
    // For WOZ, present marks only sectors whose address and data verified.
    bool rdos(const std::vector<uint8_t>& image, const std::vector<bool>& present);
};

}

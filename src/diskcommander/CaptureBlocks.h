// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

/// A WOZ whose INFO says 3.5", or a MOOF.
bool isCapture35(const std::vector<uint8_t>& bytes);

/// The blocks of a 3.5" capture (400K or 800K GCR, 1.44M MFM) as the drive's
/// own decoder reads them (Disk35Image.h), in ProDOS block order. `present`
/// says which had a sector whose checksum or CRC holds; the others are zeros.
bool captureBlocks35(std::vector<uint8_t> capture, std::vector<uint8_t>& blocks,
                     std::vector<bool>& present, std::string& error);

}

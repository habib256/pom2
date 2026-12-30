// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
//
// The rules of a copy between two volumes (CommanderTransfer.cpp) that need no
// panel, so that tests can hold them.

#ifndef POM2_DISKCOMMANDER_COPY_RULES_H
#define POM2_DISKCOMMANDER_COPY_RULES_H

#include "DiskCatalog.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace pom2::copyrules {

/// The blocks a ProDOS file of `size` bytes takes with every block written.
inline uint32_t denseBlocks(uint32_t size)
{
    const uint32_t data = std::max<uint32_t>(1, size / 512 + (size % 512 != 0));
    return data + (data > 256 ? 1 + (data + 255) / 256 : uint32_t(data > 1));
}

/// The ProDOS file has holes, which its copy keeps. [B] ProDOS 8 Technical Note
/// #30: a copier that writes them out fills the target.
inline bool isSparse(const DiskCatalog::File& row)
{
    return row.storage >= 2 && row.storage <= 3 && row.blocks != 0 && row.blocks < denseBlocks(row.size);
}

/// What DOS 3.3 gives back is what was written. It keeps no length for the types
/// it stores by whole sectors, and ends a text at its last character ([B] Beneath
/// Apple DOS ch. 4): the longer one may only add zeros.
inline bool sameOnDos33(const std::vector<uint8_t>& stored, const std::vector<uint8_t>& source)
{
    const auto& longer = stored.size() > source.size() ? stored : source;
    const std::size_t common = std::min(stored.size(), source.size());
    return std::equal(stored.begin(), stored.begin() + static_cast<std::ptrdiff_t>(common), source.begin()) &&
           std::all_of(longer.begin() + static_cast<std::ptrdiff_t>(common), longer.end(),
                       [](uint8_t b) { return b == 0; });
}

} // namespace pom2::copyrules

#endif // POM2_DISKCOMMANDER_COPY_RULES_H

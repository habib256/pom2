// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

// PngFile — a PNG on the disk, whole or not at all.
//
// stbi_write_png() checks neither its fwrite nor its fclose and answers 1: on
// a full disk a truncated picture was synced, renamed over the previous good
// one and reported as saved (bug hunt 2026-12-12). So the picture is encoded
// in memory and written through AtomicFileReplace.h, which checks both.
//
// Include "stb_image_write.h" BEFORE this header, as the file that uses it
// wants it (its own copy, or the program's). Internal linkage for that reason.

#ifndef POM2_PNG_FILE_H
#define POM2_PNG_FILE_H

#include "AtomicFileReplace.h"

#include <cstdint>
#include <filesystem>
#include <system_error>
#include <vector>

namespace pom2 {

/// `rgba`: w × h × 4 bytes, rows packed. An existing file keeps its
/// permissions. False with `ec` when nothing was written. `replaceExisting`
/// false: an existing file is refused (`file_exists`) by the publish itself,
/// with no window between a check and the write.
static inline bool writeRgbaPng(const std::filesystem::path& path, const void* rgba,
                                int w, int h, std::error_code& ec, bool replaceExisting = true)
{
    std::vector<uint8_t> png;
    const auto append = [](void* context, void* data, int size) {
        auto& out = *static_cast<std::vector<uint8_t>*>(context);
        const auto* bytes = static_cast<const uint8_t*>(data);
        out.insert(out.end(), bytes, bytes + size);
    };
    if (w <= 0 || h <= 0 || !stbi_write_png_to_func(append, &png, w, h, 4, rgba, w * 4) || png.empty()) {
        ec = std::make_error_code(std::errc::not_enough_memory);
        return false;
    }
    std::error_code permEc;
    const auto perms = std::filesystem::status(path, permEc).permissions();
    if (!writeFileAtomic(path, png.data(), png.size(), ec, replaceExisting)) return false;
    std::error_code ignored;
    if (!permEc) std::filesystem::permissions(path, perms, ignored);
    return true;
}

} // namespace pom2

#endif // POM2_PNG_FILE_H

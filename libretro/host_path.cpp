// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
#include "host_path.hpp"

#include "Utf8Path.h"

namespace pom2::libretro {

std::string sdkPath(const std::filesystem::path& path)
{
    // The SDK holds every path as UTF-8 and converts it at the OS boundary
    // (Utf8Path.h), so a path outside RetroArch's ANSI code page — the
    // process is RetroArch's, its code page is not ours to choose — opens as
    // it is. Until 2026-11-29 the SDK opened narrow names and this function
    // fell back to the ANSI page or the 8.3 short name, and gave up when
    // neither existed.
    return pom2::utf8(path);
}

} // namespace pom2::libretro

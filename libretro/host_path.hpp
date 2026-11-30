// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
// A host path as the POM2 SDK takes it: UTF-8 text, which the SDK converts
// to the OS's own form at the boundary (src/Utf8Path.h). The core is a DLL in
// RetroArch's process, whose ANSI code page is not POM2's to set; the SDK no
// longer depends on it (2026-11-29).
#pragma once

#include <filesystem>
#include <string>

namespace pom2::libretro {

/// The path as UTF-8 text, for the SDK. Identity on POSIX.
std::string sdkPath(const std::filesystem::path& path);

} // namespace pom2::libretro

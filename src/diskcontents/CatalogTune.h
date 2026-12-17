// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

/// An AY tune on a disk (PT3, VGM, YM — whatever its name or file type: the
/// AY Keyboard's loader goes by content, aykeys/AyTuneLoader.h): true, with
/// what it says about itself, when the AY Keyboard can play it.
bool describeCatalogTune(const std::vector<uint8_t>& bytes, std::string& summary);

} // namespace pom2

// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

/// The name a file goes by in the AY Keyboard: its own, with `.ED` added when
/// its catalog says Electric Duet, a format its bytes do not name
/// (aykeys/ElectricDuet.h). `type` and `aux` are ProDOS's: $D5/$D0E7, or a
/// BIN called `M.` something, as Electric Duet's own disk names its songs.
std::string catalogTuneName(const std::string& leaf, uint8_t type, uint16_t aux);

/// An AY tune on a disk (PT3, VGM, YM, MB1 — whatever its name or file type:
/// the AY Keyboard's loader goes by content, aykeys/AyTuneLoader.h; Electric
/// Duet by its name): true, with what it says about itself, when the AY
/// Keyboard can play it. `name` as `catalogTuneName` gives it.
bool describeCatalogTune(const std::vector<uint8_t>& bytes, std::string& summary, const std::string& name = {});

} // namespace pom2

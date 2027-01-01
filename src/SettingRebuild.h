// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// SettingRebuild — the one rule a setting the MACHINE has to take must
// follow: write it, ask for the rebuild, and on a refusal leave nothing
// behind.
//
// Why: `restartEmulationFromSettings()` can refuse (a dirty medium that cannot
// be flushed). The live machine then keeps the old setting, and a key left
// behind would apply the refused change silently on the next launch.
//
// Outside the ImGui callbacks so that a test can reach it, as `MouseGrab.h` /
// `KeyChord.h`.

#ifndef POM2_SETTING_REBUILD_H
#define POM2_SETTING_REBUILD_H

#include "Settings.h"

#include <functional>
#include <string>
#include <utility>

namespace pom2 {

/// Stage `value` under `key`, hand the machine to `rebuild`, and on a refusal
/// put the key back EXACTLY as it was — an absent key stays absent, which is
/// a different statement from an empty one (`Settings::restore`). Returns what
/// `rebuild` returned; a null `rebuild` counts as a refusal, so a caller that
/// forgot to wire it does not persist a change nothing applied.
///
/// Deliberately does NOT save: the caller saves, and only once the machine
/// took the key, or a refused value sits in state.cfg for the next launch.
inline bool applySettingWithRebuild(Settings& settings, const std::string& key,
                                    std::string value,
                                    const std::function<bool()>& rebuild)
{
    const Settings::Saved saved = settings.capture(key);
    settings.setString(key, std::move(value));
    if (rebuild && rebuild()) return true;
    settings.restore(key, saved);
    return false;
}

}  // namespace pom2

#endif  // POM2_SETTING_REBUILD_H

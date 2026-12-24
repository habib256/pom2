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

// ConfigProfileStore — the files of a desktop configuration profile
// (Machine ▸ Save / Open configuration profile, `--config-profile NAME`):
// how a saved profile reaches its directory, and the built-in profile POM2
// ships. The ImGui dialogs (MainWindow_ConfigProfiles.cpp) and main() only
// call these; the policy is here so a test reaches it without a window
// (`config_profile_store`).
//
// A profile is a directory under <config root>/profiles/ holding three files
// POM2 writes — state.cfg, imgui.ini, name.txt — and, while it is the
// running configuration, whatever else lives beside state.cfg (personal
// layouts in layouts/, for one). Replacing a profile therefore swaps THOSE
// THREE FILES and nothing else.

#ifndef POM2_CONFIG_PROFILE_STORE_H
#define POM2_CONFIG_PROFILE_STORE_H

#include <filesystem>
#include <string>
#include <vector>

namespace pom2 {

/// The files a saved profile consists of, in the order they are swapped.
inline constexpr const char* kConfigProfileFiles[] = {"state.cfg", "imgui.ini", "name.txt"};

/// Move a COMPLETE staged profile (every kConfigProfileFiles entry in
/// `stage`, already written and flushed) to `destination`.
///   * No profile there yet: the stage directory is renamed into place.
///   * A profile there (Save over an existing name, once the user agreed):
///     each file is moved aside, then the staged one renamed in; any failure
///     puts every file back, so the old profile is left whole. Other files
///     in the directory (layouts/ of a running profile) are not touched.
/// The stage is gone on success, left for the caller to remove on failure.
bool commitConfigProfileStage(const std::filesystem::path& stage,
                              const std::filesystem::path& destination,
                              std::string& error);

// ── The built-in profile "Basic" ────────────────────────────────────────
//
// For beginners (owner, 2026-12-16): the fresh-install machine with its
// default cards (no profile or slot key: SlotConfigurationCoordinator's
// map and the ROM fallbacks decide), the composite display, normal speed,
// sound on, media as usual, and a dock layout of its own — the Apple II
// screen large with no monitor frame, the drives over the Disk Library
// beside it, no developer tool open.
//
// It lives in <root>/profiles/builtin-basic, created the first time it is
// opened, so a user's own profile called "Basic" (profiles/profile-basic)
// is never touched. Once open it is a profile like any other: changes
// persist in it. Deleting it (to deleted-profiles, like any profile) gives
// back the original at the next opening. ROMs, disks and saves are found
// exactly as in the normal configuration: none of their search paths
// depends on the configuration directory.

/// The name shown, and the key the picker and a restart use for it — a key
/// no user profile can have (`namedConfigDir` refuses ':').
inline constexpr char kBuiltinBasicName[] = "Basic";
inline constexpr char kBuiltinBasicKey[]  = "builtin:basic";

/// `name` designates the built-in: its key, or "Basic" in any case.
bool namesBuiltinConfig(const std::string& name);
/// <root>/profiles/builtin-basic; empty when there is no config root.
std::filesystem::path builtinConfigDir();
/// The built-in has been opened (its directory exists, complete).
bool builtinConfigCreated();

struct ConfigProfileEntry {
    std::string key;     ///< what openConfigProfile / deleteConfigProfile take
    std::string label;   ///< what the picker shows
    bool builtIn = false;
};
/// The picker's list: the built-in first, then the user's profiles.
std::vector<ConfigProfileEntry> configProfileEntries();
/// The directory a picker key designates (may not exist yet: the built-in).
std::filesystem::path configProfileDir(const std::string& key);

/// Select a profile before settings and ImGui load (`--config-profile`, a
/// restart from the picker). A user profile of that name first — theirs,
/// "Basic" included — else the built-in, created on its first opening.
/// False, with nothing selected and nothing left behind, when the profile
/// does not exist or the built-in cannot be created (a read-only
/// configuration directory).
bool openConfigProfile(const std::string& name, std::string& error);

/// Delete (move to deleted-profiles) a profile by picker key. For the
/// built-in this discards the user's changes: the original comes back the
/// next time it is opened. Never the profile in use.
bool deleteConfigProfile(const std::string& key, std::string& error);

} // namespace pom2

#endif // POM2_CONFIG_PROFILE_STORE_H

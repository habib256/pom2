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

// ── The built-in profiles ───────────────────────────────────────────────
//
// Two machines ready to use, for beginners (owner, 2026-12-24; one profile
// with the fresh-install machine from 2026-12-16 to then):
//   * "Basic //e": //e Enhanced, 128 KB, NTSC, composite; Mockingboard,
//     3.5" drives in slot 5, 5.25" in slot 6, hard disk in slot 7.
//   * "Basic //c": //c PAL with the Mockingboard 4c, a hard disk and a 3.5"
//     drive on its SmartPort; its built-in Chat Mauve gives the RGB picture.
// Both: normal speed, sound on, media as usual, and a dock layout of their
// own — the Apple II screen large with no monitor frame, the drives over the
// Disk Library beside it, no developer tool open.
//
// Each lives in its folder of <root>/profiles/, created the first time it is
// opened, so a user's own profile of the same name (profiles/profile-…) is
// never touched. Once open it is a profile like any other: changes persist
// in it. Deleting it (to deleted-profiles, like any profile) gives back the
// original at the next opening. ROMs, disks and saves are found exactly as
// in the normal configuration: none of their search paths depends on the
// configuration directory.
//
// The former "Basic" (profiles/builtin-basic) is not created any more. One
// that a user opened, and may have changed, stays in the list until deleted.

struct BuiltinConfig {
    const char* key;      ///< what the picker and a restart use: no user profile can have ':'
    const char* name;     ///< shown, and taken by --config-profile in any case
    const char* folder;   ///< under <root>/profiles/
    const char* summary;  ///< one or two lines for the Open dialog
};
/// The two above, in the picker's order.
const std::vector<BuiltinConfig>& builtinConfigs();
/// The built-in `name` designates, by key or name in any case; null: none.
/// Plain "Basic" (the name documented until 1.3.3) is the //e one.
const BuiltinConfig* findBuiltinConfig(const std::string& name);
std::filesystem::path builtinConfigDir(const BuiltinConfig& config);
/// It has been opened (its directory exists, complete).
bool builtinConfigCreated(const BuiltinConfig& config);
/// The running configuration is one of them, the former one included.
bool usingBuiltinConfig();

struct ConfigProfileEntry {
    std::string key;     ///< what openConfigProfile / deleteConfigProfile take
    std::string label;   ///< what the picker shows
    bool builtIn = false;   ///< one of builtinConfigs(): its original can be restored
};
/// The picker's list: the built-ins first, the former Basic where a user
/// has one, then the user's profiles.
std::vector<ConfigProfileEntry> configProfileEntries();
/// The directory a picker key designates (may not exist yet: a built-in).
std::filesystem::path configProfileDir(const std::string& key);

/// Select a profile before settings and ImGui load (`--config-profile`, a
/// restart from the picker). A user profile of that name first — theirs,
/// "Basic" included — else the built-in, created on its first opening. Plain
/// "Basic" opens the former built-in where there is one.
/// False, with nothing selected and nothing left behind, when the profile
/// does not exist or a built-in cannot be created (a read-only
/// configuration directory).
bool openConfigProfile(const std::string& name, std::string& error);

/// Delete (move to deleted-profiles) a profile by picker key. For a
/// built-in this discards the user's changes: the original comes back the
/// next time it is opened. Never the profile in use.
bool deleteConfigProfile(const std::string& key, std::string& error);

} // namespace pom2

#endif // POM2_CONFIG_PROFILE_STORE_H

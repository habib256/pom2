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

#include "ConfigProfileStore.h"

#include "AtomicFileReplace.h"
#include "PanelCatalog.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "Utf8Path.h"

#include <algorithm>
#include <system_error>

namespace fs = std::filesystem;

namespace pom2 {

namespace {

std::string lowered(std::string s)
{
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool isFile(const fs::path& p)
{
    std::error_code ec;
    return fs::is_regular_file(fs::symlink_status(p, ec));
}

bool complete(const fs::path& dir)
{
    for (const char* f : kConfigProfileFiles)
        if (!isFile(dir / f)) return false;
    return true;
}

void removeStage(const fs::path& stage)
{
    std::error_code ignored;
    for (const char* f : kConfigProfileFiles) fs::remove(stage / f, ignored);
    fs::remove(stage, ignored);
}

} // namespace

bool commitConfigProfileStage(const fs::path& stage, const fs::path& destination,
                              std::string& error)
{
    if (!complete(stage)) {
        error = "The new profile was not written completely.";
        return false;
    }
    std::error_code ec;
    const auto status = fs::symlink_status(destination, ec);
    if (!fs::exists(status)) {
        fs::rename(stage, destination, ec);
        if (ec) error = ec.message();
        return !ec;
    }
    if (!fs::is_directory(status)) {
        error = "The profile's place is taken by a file.";
        return false;
    }
    // An existing profile: swap its three files one by one, keeping the old
    // ones aside until every new one is in, so a failure can put them back.
    const fs::path aside = tempSiblingPath(destination.parent_path() / "profile-replaced");
    if (!fs::create_directory(aside, ec)) {
        error = ec ? ec.message() : "Could not prepare the replacement.";
        return false;
    }
    std::vector<std::string> movedAside, placed;
    for (const char* f : kConfigProfileFiles) {
        if (isFile(destination / f)) {
            fs::rename(destination / f, aside / f, ec);
            if (ec) break;
            movedAside.emplace_back(f);
        }
        fs::rename(stage / f, destination / f, ec);
        if (ec) break;
        placed.emplace_back(f);
    }
    if (ec) {
        error = ec.message();
        std::error_code ignored;
        for (const auto& f : placed) fs::rename(destination / f, stage / f, ignored);
        for (const auto& f : movedAside) fs::rename(aside / f, destination / f, ignored);
        fs::remove(aside, ignored);
        return false;
    }
    std::error_code ignored;
    fs::remove_all(aside, ignored);
    fs::remove(stage, ignored);
    return true;
}

bool namesBuiltinConfig(const std::string& name)
{
    const std::string n = lowered(name);
    return n == kBuiltinBasicKey || n == lowered(kBuiltinBasicName);
}

fs::path builtinConfigDir()
{
    const fs::path root = configRootDir();
    return root.empty() ? fs::path{} : root / "profiles" / "builtin-basic";
}

bool builtinConfigCreated()
{
    const fs::path dir = builtinConfigDir();
    return !dir.empty() && isFile(dir / "state.cfg") && isFile(dir / "imgui.ini");
}

std::vector<ConfigProfileEntry> configProfileEntries()
{
    std::vector<ConfigProfileEntry> out;
    out.push_back({kBuiltinBasicKey, std::string(kBuiltinBasicName) + "  (built in)", true});
    for (const auto& name : namedConfigs()) out.push_back({name, name, false});
    return out;
}

fs::path configProfileDir(const std::string& key)
{
    return lowered(key) == kBuiltinBasicKey ? builtinConfigDir() : namedConfigDir(key);
}

namespace {

// Write the built-in's first files in a stage, then rename it into place:
// a failure leaves no half profile behind.
bool createBuiltin(std::string& error)
{
    const fs::path dir = builtinConfigDir();
    if (dir.empty()) {
        error = "POM2 has no configuration directory to keep the Basic profile in.";
        return false;
    }
    std::error_code ec;
    if (fs::exists(fs::symlink_status(dir, ec))) {
        // Left incomplete by something outside POM2: never written over.
        error = "The Basic profile's folder is incomplete: " + utf8(dir);
        return false;
    }
    fs::create_directories(dir.parent_path(), ec);
    const fs::path stage = tempSiblingPath(dir.parent_path() / "builtin-stage");
    if (ec || !fs::create_directory(stage, ec)) {
        error = "Cannot create the Basic profile: " +
                (ec ? ec.message() : std::string("the configuration directory is not writable"));
        return false;
    }
    // Its only keys; everything else absent, so the defaults decide.
    Settings settings;
    // The composite monitor, said outright (it is also the default).
    settings.setString("hi_res_mode", "ColorCompositeOE");
    // The dock layout its first launch seeds: the screen, Drives over the
    // Disk Library (MainWindow_Docking.cpp).
    settings.setString("ui_first_dock_layout", "basic");
    // No monitor frame: it takes a quarter of the picture, and it is on by
    // default.
    settings.setBool("monitor_artwork", false);
    // Two panels open by default on a fresh install: the on-screen keyboard
    // floats over the Apple's screen, and a beginner has no card to move.
    settings.setBool(panelInfo(PanelId::Keyboard).settingsKey, false);
    settings.setBool(panelInfo(PanelId::SlotConfig).settingsKey, false);
    const std::string name = kBuiltinBasicName;
    bool ok = settings.saveCopyTo(stage / "state.cfg") &&
              writeFileAtomic(stage / "imgui.ini", "", 0, ec) &&
              writeFileAtomic(stage / "name.txt", name.data(), name.size(), ec);
    if (ok) {
        fs::rename(stage, dir, ec);
        ok = !ec;
    }
    if (!ok) {
        removeStage(stage);
        error = "Cannot create the Basic profile: " +
                (ec ? ec.message() : std::string("its settings could not be written"));
    }
    return ok;
}

} // namespace

bool openConfigProfile(const std::string& name, std::string& error)
{
    if (lowered(name) != kBuiltinBasicKey && useNamedConfig(name)) return true;
    if (!namesBuiltinConfig(name)) {
        error = "No configuration profile is called \"" + name + "\".";
        return false;
    }
    if (!builtinConfigCreated() && !createBuiltin(error)) return false;
    if (!useConfigDir(builtinConfigDir())) {
        error = "The Basic profile could not be opened.";
        return false;
    }
    return true;
}

bool deleteConfigProfile(const std::string& key, std::string& error)
{
    if (lowered(key) != kBuiltinBasicKey) return deleteNamedConfig(key, error);
    if (!builtinConfigCreated()) {
        error = "The Basic profile is already the original.";
        return false;
    }
    if (builtinConfigDir() == userConfigDir()) {
        error = "Open another configuration before deleting the current profile.";
        return false;
    }
    return retireConfigDir(builtinConfigDir(), error);
}

} // namespace pom2

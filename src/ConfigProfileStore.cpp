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
#include "SystemProfile.h"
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

namespace {

// The one built-in of v1.3.3 and before: opened and deleted, never created.
constexpr char kFormerBasicKey[] = "builtin:basic";

fs::path profilesFolder(const char* folder)
{
    const fs::path root = configRootDir();
    return root.empty() ? fs::path{} : root / "profiles" / folder;
}

fs::path formerBasicDir() { return profilesFolder("builtin-basic"); }

bool created(const fs::path& dir)
{
    return !dir.empty() && isFile(dir / "state.cfg") && isFile(dir / "imgui.ini");
}

} // namespace

const std::vector<BuiltinConfig>& builtinConfigs()
{
    static const std::vector<BuiltinConfig> all{
        {"builtin:basic-iie", "Basic //e", "builtin-basic-iie",
         "Apple //e Enhanced, 128 KB, NTSC, composite colour.\n"
         "Mockingboard, hard disk, 3.5\" and 5.25\" drives."},
        {"builtin:basic-iic", "Basic //c", "builtin-basic-iic",
         "Apple //c PAL (50 Hz), RGB colour.\n"
         "Mockingboard 4c, hard disk, 3.5\" and 5.25\" drives."},
    };
    return all;
}

const BuiltinConfig* findBuiltinConfig(const std::string& name)
{
    const std::string n = lowered(name);
    for (const auto& b : builtinConfigs())
        if (n == b.key || n == lowered(b.name)) return &b;
    return n == "basic" || n == kFormerBasicKey ? &builtinConfigs().front() : nullptr;
}

fs::path builtinConfigDir(const BuiltinConfig& config) { return profilesFolder(config.folder); }
bool builtinConfigCreated(const BuiltinConfig& config) { return created(builtinConfigDir(config)); }

bool usingBuiltinConfig()
{
    const fs::path dir = userConfigDir();
    if (dir.empty()) return false;
    for (const auto& b : builtinConfigs())
        if (dir == builtinConfigDir(b)) return true;
    return dir == formerBasicDir();
}

std::vector<ConfigProfileEntry> configProfileEntries()
{
    std::vector<ConfigProfileEntry> out;
    for (const auto& b : builtinConfigs())
        out.push_back({b.key, std::string(b.name) + "  (built in)", true});
    if (created(formerBasicDir())) out.push_back({kFormerBasicKey, "Basic  (from POM2 1.3.3)", false});
    for (const auto& name : namedConfigs()) out.push_back({name, name, false});
    return out;
}

fs::path configProfileDir(const std::string& key)
{
    const std::string k = lowered(key);
    if (k == kFormerBasicKey) return formerBasicDir();
    for (const auto& b : builtinConfigs())
        if (k == b.key) return builtinConfigDir(b);
    return namedConfigDir(key);
}

namespace {

// The machine of each built-in. Said outright, the default slot cards
// included, so that a new default does not change a machine a user knows.
void writeMachine(const BuiltinConfig& config, Settings& settings)
{
    // Bays of the SmartPort card in slot 5, which a fresh install leaves
    // without a drive.
    const auto units = [&settings](const char* first, const char* second) {
        const std::string slot = "smartport_slot" + std::to_string(5);
        settings.setInt(slot + "_units", 2);
        settings.setString(slot + "_unit" + std::to_string(0) + "_type", first);
        settings.setString(slot + "_unit" + std::to_string(1) + "_type", second);
    };
    if (std::string(config.key) == "builtin:basic-iic") {
        settings.setString("system_profile", "iic-pal");
        settings.setString(slotCardSettingKey(profileConfig(SystemProfile::AppleIIcPAL), 3),
                           "mockingboard");   // the Mockingboard 4c
        units("35", "hdv");   // starting a 3.5" disk takes the first bay: it must be its own
        return;
    }
    settings.setString("system_profile", "iie");
    settings.setInt("ramworks_banks", 1);   // the 64 KB extended 80-column card: 128 KB
    constexpr const char* kCards[] = {"grappler", "mockingboard", "", "mouseaw",
                                      "smartport35", "diskii", "hdv"};   // slots 1-7
    int number = 1;
    for (const char* card : kCards)
        settings.setString(slotCardSettingKey(profileConfig(SystemProfile::AppleIIe), number++), card);
    units("35", "35");
}

// Write a built-in's first files in a stage, then rename it into place:
// a failure leaves no half profile behind.
bool createBuiltin(const BuiltinConfig& config, std::string& error)
{
    const std::string label = config.name;
    const fs::path dir = builtinConfigDir(config);
    if (dir.empty()) {
        error = "POM2 has no configuration directory to keep the " + label + " profile in.";
        return false;
    }
    std::error_code ec;
    if (fs::exists(fs::symlink_status(dir, ec))) {
        // Left incomplete by something outside POM2: never written over.
        error = "The " + label + " profile's folder is incomplete: " + utf8(dir);
        return false;
    }
    fs::create_directories(dir.parent_path(), ec);
    const fs::path stage = tempSiblingPath(dir.parent_path() / "builtin-stage");
    if (ec || !fs::create_directory(stage, ec)) {
        error = "Cannot create the " + label + " profile: " +
                (ec ? ec.message() : std::string("the configuration directory is not writable"));
        return false;
    }
    // Its only keys; everything else absent, so the defaults decide.
    Settings settings;
    writeMachine(config, settings);
    // The composite monitor; the //c PAL's built-in Chat Mauve puts its own
    // RGB picture in front of it (MainWindow_Slots.cpp).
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
    bool ok = settings.saveCopyTo(stage / "state.cfg") &&
              writeFileAtomic(stage / "imgui.ini", "", 0, ec) &&
              writeFileAtomic(stage / "name.txt", label.data(), label.size(), ec);
    if (ok) {
        fs::rename(stage, dir, ec);
        ok = !ec;
    }
    if (!ok) {
        removeStage(stage);
        error = "Cannot create the " + label + " profile: " +
                (ec ? ec.message() : std::string("its settings could not be written"));
    }
    return ok;
}

} // namespace

bool openConfigProfile(const std::string& name, std::string& error)
{
    const std::string n = lowered(name);
    if (n.rfind("builtin:", 0) != 0 && useNamedConfig(name)) return true;
    if ((n == "basic" || n == kFormerBasicKey) && created(formerBasicDir()))
        return useConfigDir(formerBasicDir());
    const BuiltinConfig* config = findBuiltinConfig(name);
    if (!config) {
        error = "No configuration profile is called \"" + name + "\".";
        return false;
    }
    if (!builtinConfigCreated(*config) && !createBuiltin(*config, error)) return false;
    if (!useConfigDir(builtinConfigDir(*config))) {
        error = "The " + std::string(config->name) + " profile could not be opened.";
        return false;
    }
    return true;
}

bool deleteConfigProfile(const std::string& key, std::string& error)
{
    const std::string k = lowered(key);
    if (k.rfind("builtin:", 0) != 0) return deleteNamedConfig(key, error);
    const fs::path dir = configProfileDir(k);
    if (!created(dir)) {
        error = "This built-in profile is already the original.";
        return false;
    }
    if (dir == userConfigDir()) {
        error = "Open another configuration before deleting the current profile.";
        return false;
    }
    return retireConfigDir(dir, error);
}

} // namespace pom2

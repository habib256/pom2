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

// ConfigProfileStore — the configuration profiles' files, without a window
// (2026-12-16).
//
//   1. Save over an existing profile (once the dialog has asked): the staged
//      files replace the old ones, the rest of the directory (a running
//      profile's layouts/) stays, and a failure half-way leaves the old
//      profile whole.
//   2. The two built-ins, "Basic //e" and "Basic //c": offered first on a
//      fresh install, created on their first opening with the machine each
//      promises, a user's own "Basic" never touched and still the one
//      `--config-profile Basic` opens, a changed built-in deleted and given
//      back as the original, a read-only configuration directory refused
//      cleanly; the one "Basic" of 1.3.3 kept where a user has it.

#include "ConfigProfileStore.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "TestTempPath.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#ifndef _WIN32
#  include <sys/stat.h>
#endif

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
void fail(const std::string& what) { std::printf("FAIL: %s\n", what.c_str()); ++g_failures; }

void setConfigRoot(const fs::path& root)
{
#ifdef _WIN32
    _putenv_s("POM2_CONFIG_DIR", root.string().c_str());
#else
    ::setenv("POM2_CONFIG_DIR", root.string().c_str(), 1);
#endif
}

void write(const fs::path& p, const std::string& text)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

std::string read(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

void makeProfile(const fs::path& dir, const std::string& tag)
{
    write(dir / "state.cfg", "tag=" + tag + "\n");
    write(dir / "imgui.ini", "[ini " + tag + "]\n");
    write(dir / "name.txt", tag);
}

bool leftovers(const fs::path& dir, const std::string& prefix)
{
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; it != end && !ec; it.increment(ec))
        if (it->path().filename().string().rfind(prefix, 0) == 0) return true;
    return false;
}

// ── 1. Replace a saved profile ──────────────────────────────────────────
void testReplace(const fs::path& base)
{
    const fs::path profiles = base / "replace";
    const fs::path dest = profiles / "profile-mine";
    makeProfile(dest, "old");
    write(dest / "layouts" / "Mine.pom2layout", "kept");
    const fs::path stage = profiles / "stage";
    makeProfile(stage, "new");
    std::string error;
    if (!pom2::commitConfigProfileStage(stage, dest, error)) {
        fail("an existing profile could not be replaced: " + error);
        return;
    }
    if (read(dest / "state.cfg") != "tag=new\n" || read(dest / "imgui.ini") != "[ini new]\n" ||
        read(dest / "name.txt") != "new")
        fail("the replaced profile does not hold the new files");
    if (read(dest / "layouts" / "Mine.pom2layout") != "kept")
        fail("replacing a profile dropped the files beside it (layouts/)");
    if (fs::exists(stage) || leftovers(profiles, "profile-replaced"))
        fail("replacing a profile left its stage or the old files behind");

    // A failure half-way: name.txt cannot be replaced (a non-empty folder
    // sits in its place) after state.cfg and imgui.ini were swapped.
    const fs::path stuck = profiles / "profile-stuck";
    makeProfile(stuck, "old");
    fs::remove(stuck / "name.txt");
    write(stuck / "name.txt" / "blocker", "x");
    const fs::path stage2 = profiles / "stage2";
    makeProfile(stage2, "new");
    error.clear();
    if (pom2::commitConfigProfileStage(stage2, stuck, error))
        fail("a replacement that could not place name.txt reported success");
    else if (read(stuck / "state.cfg") != "tag=old\n" || read(stuck / "imgui.ini") != "[ini old]\n")
        fail("a failed replacement did not leave the old profile whole");
    if (leftovers(profiles, "profile-replaced")) fail("a failed replacement left its aside folder");

    // An incomplete stage is refused before anything is touched.
    const fs::path stage3 = profiles / "stage3";
    write(stage3 / "state.cfg", "tag=half\n");
    if (pom2::commitConfigProfileStage(stage3, dest, error) || read(dest / "state.cfg") != "tag=new\n")
        fail("an incomplete stage replaced a profile");

    // A new name still lands by renaming the stage.
    const fs::path fresh = profiles / "profile-fresh";
    const fs::path stage4 = profiles / "stage4";
    makeProfile(stage4, "fresh");
    if (!pom2::commitConfigProfileStage(stage4, fresh, error) || read(fresh / "name.txt") != "fresh")
        fail("a new profile was not saved");
}

// ── 2. The built-in Basic ───────────────────────────────────────────────
void testBuiltin(const fs::path& base)
{
    // A read-only configuration directory: refused, nothing selected,
    // nothing left behind. (Before anything is selected: the selection is
    // process-wide.)
#ifndef _WIN32
    {
        const fs::path root = base / "readonly";
        fs::create_directories(root / "profiles");
        ::chmod((root / "profiles").string().c_str(), 0555);
        const bool enforced = !std::ofstream(root / "profiles" / "probe");
        if (enforced) {
            setConfigRoot(root);
            std::string error;
            if (pom2::openConfigProfile("Basic", error))
                fail("the built-in opened in a read-only configuration directory");
            else if (error.empty())
                fail("a refused opening says nothing");
            if (pom2::usingNamedConfig() || pom2::userConfigDir() != root)
                fail("a refused opening selected a configuration");
        } else {
            std::printf("  (permissions not enforced here: read-only case skipped)\n");
        }
        ::chmod((root / "profiles").string().c_str(), 0755);
        if (enforced && !fs::is_empty(root / "profiles"))
            fail("a refused opening left a Basic folder");
    }
#endif

    const pom2::BuiltinConfig& iie = pom2::builtinConfigs()[0];
    const pom2::BuiltinConfig& iic = pom2::builtinConfigs()[1];

    // A fresh install: offered first, nothing created until it is opened.
    const fs::path root = base / "root";
    fs::create_directories(root);
    setConfigRoot(root);
    {
        const auto entries = pom2::configProfileEntries();
        if (entries.size() != 2 || !entries[0].builtIn || !entries[1].builtIn ||
            entries[0].label.find("Basic //e") == std::string::npos ||
            entries[1].label.find("Basic //c") == std::string::npos)
            fail("the two built-ins are not the picker's list on a fresh install");
        if (pom2::builtinConfigCreated(iie) || pom2::builtinConfigCreated(iic) || fs::exists(root / "profiles"))
            fail("listing the profiles created the built-in");
        std::string error;
        if (pom2::openConfigProfile("Nonesuch", error)) fail("an unknown profile opened");
    }

    // The user's own "Basic" from before, and another profile.
    makeProfile(root / "profiles" / "profile-basic", "user basic");
    write(root / "profiles" / "profile-basic" / "name.txt", "Basic");
    makeProfile(root / "profiles" / "profile-other", "other");
    write(root / "profiles" / "profile-other" / "name.txt", "Other");
    const std::string userBasic = read(root / "profiles" / "profile-basic" / "state.cfg");
    {
        const auto entries = pom2::configProfileEntries();
        int builtins = 0, users = 0;
        for (const auto& e : entries) (e.builtIn ? builtins : users) += e.key == "Basic" || e.builtIn;
        if (entries.empty() || !entries[0].builtIn || !entries[1].builtIn || builtins != 2 || users != 1)
            fail("the built-ins and the user's own Basic are not all offered, built-ins first");
    }

    // `--config-profile BASIC`: theirs.
    std::string error;
    if (!pom2::openConfigProfile("BASIC", error) ||
        pom2::userConfigDir() != root / "profiles" / "profile-basic")
        fail("--config-profile Basic did not open the user's own Basic: " + error);
    if (pom2::builtinConfigCreated(iie)) fail("opening the user's Basic created the built-in");

    // The picker's key: the built-in, created now with only its own keys.
    if (!pom2::openConfigProfile(iie.key, error) ||
        pom2::userConfigDir() != pom2::builtinConfigDir(iie) || !pom2::usingBuiltinConfig())
        fail("the picker's key did not open the built-in: " + error);
    {
        pom2::Settings s;
        s.load();
        if (s.getString("hi_res_mode") != "ColorCompositeOE" ||
            s.getString("ui_first_dock_layout") != "basic" ||
            s.getBool("monitor_artwork", true) ||
            s.getBool("show_keyboard", true) || s.getBool("show_slot_config", true))
            fail("the built-in does not start composite, unframed, with its own layout");
        if (s.getString("system_profile") != "iie" || s.getInt("ramworks_banks", 0) != 1 ||
            s.getString("slot_2_card") != "mockingboard" || s.getString("slot_5_card") != "smartport35" ||
            s.getString("slot_6_card") != "diskii" || s.getString("slot_7_card") != "hdv" ||
            s.getString("smartport_slot5_unit0_type") != "35")
            fail("Basic //e is not the NTSC 128 KB //e with its sound card, hard disk and 3.5\" drives");
        for (const char* absent : {"profile_cycles_per_frame", "ui_dock_seeded"})
            if (s.has(absent)) fail(std::string("the built-in sets ") + absent);
    }
    // The second one, by its name in any case.
    if (!pom2::openConfigProfile("basic //C", error) || pom2::userConfigDir() != pom2::builtinConfigDir(iic))
        fail("--config-profile \"Basic //c\" did not open the //c built-in: " + error);
    {
        pom2::Settings s;
        s.load();
        const std::string a = s.getString("smartport_slot5_unit0_type"), b = s.getString("smartport_slot5_unit1_type");
        if (s.getString("system_profile") != "iic-pal" || s.getString("iic_expansion_card") != "mockingboard" ||
            !((a == "hdv" && b == "35") || (a == "35" && b == "hdv")) || s.has("slot_7_card"))
            fail("Basic //c is not the PAL //c with the Mockingboard 4c, a hard disk and a 3.5\" drive");
    }
    if (!pom2::openConfigProfile(iie.key, error)) fail("cannot go back to Basic //e: " + error);
    if (read(root / "profiles" / "profile-basic" / "state.cfg") != userBasic)
        fail("the built-in touched the user's own Basic");

    // Changed by its user, then deleted: the original comes back.
    write(pom2::builtinConfigDir(iie) / "state.cfg", "changed=1\n");
    if (pom2::deleteConfigProfile(iie.key, error))
        fail("the built-in in use was deleted");
    if (!pom2::openConfigProfile("Other", error)) fail("cannot switch to another profile: " + error);
    if (!pom2::deleteConfigProfile(iie.key, error))
        fail("the changed built-in could not be deleted: " + error);
    if (pom2::builtinConfigCreated(iie)) fail("the deleted built-in is still there");
    if (!fs::exists(root / "deleted-profiles" / "builtin-basic-iie"))
        fail("the deleted built-in did not go to deleted-profiles");
    if (pom2::deleteConfigProfile(iie.key, error))
        fail("an original built-in could be deleted");
    if (!pom2::openConfigProfile(iie.key, error))
        fail("the built-in did not come back: " + error);
    if (read(pom2::builtinConfigDir(iie) / "state.cfg").find("changed") != std::string::npos)
        fail("the built-in came back with the deleted changes");
    if (read(root / "profiles" / "profile-basic" / "state.cfg") != userBasic)
        fail("deleting the built-in touched the user's own Basic");

    // Without a user Basic, `--config-profile basic` (any case) is the built-in.
    const fs::path root2 = base / "root2";
    fs::create_directories(root2);
    setConfigRoot(root2);
    if (!pom2::openConfigProfile("basic", error) || pom2::userConfigDir() != pom2::builtinConfigDir(iie) ||
        pom2::builtinConfigDir(iie).parent_path().parent_path() != root2)
        fail("--config-profile basic did not open the built-in on a fresh install: " + error);
    // The one Basic of v1.3.3, with its user's changes: still listed, still
    // what "Basic" opens, and gone for good once deleted.
    const fs::path former = root2 / "profiles" / "builtin-basic";
    makeProfile(former, "former");
    const std::string formerCfg = read(former / "state.cfg");
    const auto listed = pom2::configProfileEntries();
    if (listed.size() != 3 || listed[2].builtIn || pom2::configProfileDir(listed[2].key) != former)
        fail("the former Basic is not in the list");
    if (!pom2::openConfigProfile("Basic", error) || pom2::userConfigDir() != former || !pom2::usingBuiltinConfig())
        fail("--config-profile Basic left the former Basic aside: " + error);
    if (read(former / "state.cfg") != formerCfg) fail("opening the former Basic changed it");
    if (!pom2::openConfigProfile("Basic //e", error)) fail("cannot leave the former Basic: " + error);
    if (!pom2::deleteConfigProfile("builtin:basic", error) || fs::exists(former) ||
        pom2::configProfileEntries().size() != 2)
        fail("the former Basic could not be deleted: " + error);
    if (leftovers(root2 / "profiles", "builtin-stage")) fail("creating the built-in left its stage");
}

} // namespace

int main()
{
    std::error_code ec;
    const fs::path base = pom2test::tempPath("pom2_config_profile_store");
    fs::remove_all(base, ec);
    fs::create_directories(base);
    testReplace(base);
    testBuiltin(base);
    fs::remove_all(base, ec);
    if (g_failures) {
        std::printf("config_profile_store: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("config_profile_store: OK\n");
    return 0;
}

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

// CLI kiosk / positional-disk smoke test. Pins the two pure pieces the
// `--kiosk` + bare `POM2 <disk>` launcher relies on:
//
//   1. parseCli()          — positional disk capture + --kiosk flag, and
//                            that they compose with existing flags.
//   2. classifyDiskForSlot — extension/size → slot class (5.25 / 3.5 / HDV),
//                            the routing the insert+boot path keys off.
//
// Both are dependency-free of the live emulator (parseCli's Phase-C runner
// lives in CliRunner.cpp), so this links just CliDispatcher.cpp + DiskImage.cpp.

#include "TestTempPath.h"
#include "CliDispatcher.h"
#include "DiskImage.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

// Build a mutable argv from string args (parseCli takes char*[]).
std::optional<pom2::CliPlan> parse(const std::vector<std::string>& args,
                                   bool& help)
{
    std::vector<std::vector<char>> store;
    std::vector<char*> argv;
    for (const auto& a : args) {
        store.emplace_back(a.begin(), a.end());
        store.back().push_back('\0');
        argv.push_back(store.back().data());
    }
    return pom2::parseCli(static_cast<int>(argv.size()), argv.data(), help);
}

// `--fujinet-slot` is what separates "the user chose slot N" from "POM2
// prefers 7". Without the distinction, a bare `--fujinet` was refused on a
// stock configuration, because slot 7's own first-run default is the Le Chat
// Mauve — so the documented headline invocation never worked, and the fallback
// docs/fujinet_plan.md specifies had nothing to key off.
// `--blank-disk [<drive>:]<path>` — an UNFORMATTED diskette, which is not
// the same as an empty image (every loader nibblizes a file of zeros into a
// perfectly formatted disk). The drive prefix borrows the `--load addr:file`
// idiom, and the one thing it must not eat is a Windows drive letter.
void testBlankDisk()
{
    bool help = false;

    // Bare path: drive 2, because drive 1 holds what you booted and the disk
    // you format is the other one.
    auto bare = parse({"POM2", "--blank-disk", "new.dsk"}, help);
    assert(bare.has_value());
    assert(bare->blankDiskPath == "new.dsk");
    assert(bare->blankDiskDrive == 1);

    auto d1 = parse({"POM2", "--blank-disk", "1:new.dsk"}, help);
    assert(d1.has_value());
    assert(d1->blankDiskPath == "new.dsk" && d1->blankDiskDrive == 0);

    auto d2 = parse({"POM2", "--blank-disk", "2:new.dsk"}, help);
    assert(d2.has_value());
    assert(d2->blankDiskPath == "new.dsk" && d2->blankDiskDrive == 1);

    // A Windows path is a PATH. "C:" is not a drive prefix, and neither is a
    // digit that isn't 1 or 2 — eating either would send the disk to a drive
    // the user never named, or lose the front of the filename.
    auto win = parse({"POM2", "--blank-disk", "C:\\disks\\new.dsk"}, help);
    assert(win.has_value());
    assert(win->blankDiskPath == "C:\\disks\\new.dsk");
    assert(win->blankDiskDrive == 1);

    auto d9 = parse({"POM2", "--blank-disk", "9:new.dsk"}, help);
    assert(d9.has_value());
    assert(d9->blankDiskPath == "9:new.dsk" && d9->blankDiskDrive == 1);

    // A prefix with nothing after it is a user error, not a mount of "".
    auto empty = parse({"POM2", "--blank-disk", "2:"}, help);
    assert(!empty.has_value());

    // Not given at all: nothing happens (the frame loop keys off the path).
    auto none = parse({"POM2"}, help);
    assert(none.has_value() && none->blankDiskPath.empty());
}

// ARCH-010 step 1: every POM2_* variable a source reads with getenv is named
// in printUsage's Environment section. A variable nobody can discover is a
// setting that does not exist for the user; this makes adding one without
// documenting it a test failure.
void checkEnvironmentDocumented()
{
    // From the source tree the build names (POM2_TEST_SOURCE_DIR), whatever
    // directory ctest runs in: a check that "skips" outside the tree is what
    // check_ctest_skips rightly calls a hole.
    std::ifstream u(std::string(POM2_TEST_SOURCE_DIR) + "/src/CliDispatcher.cpp");
    assert(u && "POM2_TEST_SOURCE_DIR/src/CliDispatcher.cpp opens");
    const std::string usage((std::istreambuf_iterator<char>(u)), std::istreambuf_iterator<char>());
    const auto from = usage.find("void printUsage()");
    const auto env = usage.find("Environment (", from);
    assert(from != std::string::npos && env != std::string::npos);
    const std::string section = usage.substr(env, usage.find("\n}", env) - env);
    // getenv, or Utf8Path.h's envPath / envUtf8 for a variable naming a file.
    const std::regex getenvCall(R"((?:getenv|envPath|envUtf8)\s*\(\s*"(POM2_[A-Z0-9_]+)\")");
    std::set<std::string> read;
    const fs::path srcDir = fs::path(POM2_TEST_SOURCE_DIR) / "src";
    assert(fs::is_directory(srcDir) && "POM2_TEST_SOURCE_DIR/src exists");
    for (const auto& entry : fs::recursive_directory_iterator(srcDir)) {
        const auto ext = entry.path().extension().string();
        if (ext != ".cpp" && ext != ".h" && ext != ".mm") continue;
        std::ifstream f(entry.path());
        const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        for (std::sregex_iterator it(text.begin(), text.end(), getenvCall), end; it != end; ++it)
            read.insert((*it)[1].str());
    }
    assert(read.size() >= 20 && "the scan found the variables");
    for (const std::string& v : read) {
        if (section.find(v) == std::string::npos)
            std::fprintf(stderr, "  %s is read by the sources but not in --help's Environment\n", v.c_str());
        assert(section.find(v) != std::string::npos);
    }
    std::printf("  %zu POM2_* variables, all in --help\n", read.size());
}

// `--mount sNdM:<path>` (WASM-004): the browser's per-drive link parameters
// reach the machine through this flag, in Apple2TS's drive naming.
void testMountFlag()
{
    bool help = false;
    auto p = parse({"POM2", "boot.dsk", "--mount", "s6d2:side2.dsk",
                    "--mount", "S5D1:/abs/game.po", "--mount", "s5d14:u14.po"}, help);
    assert(p.has_value() && !help);
    assert(p->bootDiskPath == "boot.dsk");
    assert(p->mounts.size() == 3);
    assert(p->mounts[0].slot == 6 && p->mounts[0].drive == 2 && p->mounts[0].path == "side2.dsk");
    assert(p->mounts[1].slot == 5 && p->mounts[1].drive == 1 && p->mounts[1].path == "/abs/game.po");
    assert(p->mounts[2].drive == 14);
    // A path may hold a colon of its own: only the first one separates.
    auto win = parse({"POM2", "--mount", "s6d1:C:\\disks\\a.dsk"}, help);
    assert(win.has_value() && win->mounts[0].path == "C:\\disks\\a.dsk");
    for (const char* bad : { "s6d2", "s6d2:", "s8d1:a.dsk", "s0d1:a.dsk", "s6d0:a.dsk",
                             "s6d+1:a.dsk", "s6d 1:a.dsk", "s6d01:a.dsk",
                             "s6d15:a.dsk", "x6d1:a.dsk", "s6x1:a.dsk", "s6d1x:a.dsk", "a.dsk" }) {
        auto r = parse({"POM2", "--mount", bad}, help);
        assert(!r.has_value() && "a malformed --mount is refused, not guessed");
    }
    auto none = parse({"POM2"}, help);
    assert(none.has_value() && none->mounts.empty());
}

void testFujiNetSlotExplicitness()
{
    bool help = false;

    auto bare = parse({"POM2", "--fujinet"}, help);
    assert(bare.has_value());
    assert(bare->fujiNet == pom2::CliPlan::FujiNetTransport::Tcp);
    assert(bare->fujiNetSlot == 7);          // still the preference…
    assert(!bare->fujiNetSlotExplicit);      // …but only a preference
    assert(bare->fujiNetPort == 1985);

    auto chosen = parse({"POM2", "--fujinet=1990", "--fujinet-slot", "3"}, help);
    assert(chosen.has_value());
    assert(chosen->fujiNetSlot == 3);
    assert(chosen->fujiNetSlotExplicit);     // an occupied 3 must stay an error
    assert(chosen->fujiNetPort == 1990);

    // CLI-5 (bug hunt 2026-11-01 round 3): alone it was validated, recorded
    // and ignored — the one accepted-but-inert input. It is refused now.
    assert(!parse({"POM2", "--fujinet-slot", "3"}, help).has_value());
    assert(parse({"POM2", "--fujinet-serial=/dev/ttyACM0", "--fujinet-slot", "4"},
                 help).has_value());

    auto serial = parse({"POM2", "--fujinet-serial=/dev/ttyACM0"}, help);
    assert(serial.has_value());
    assert(serial->fujiNet == pom2::CliPlan::FujiNetTransport::Serial);
    assert(serial->fujiNetSerialPath == "/dev/ttyACM0");
    assert(!serial->fujiNetSlotExplicit);

    // Out-of-range slots are still rejected outright.
    assert(!parse({"POM2", "--fujinet", "--fujinet-slot", "8"}, help).has_value());
    // The same rule as every other numeric flag: trailing garbage is a
    // typo, not a slot. `atoi` used to read "3junk" as a perfectly good 3.
    assert(!parse({"POM2", "--fujinet", "--fujinet-slot", "3junk"}, help).has_value());
    assert(!parse({"POM2", "--fujinet", "--fujinet-slot", ""}, help).has_value());
    assert(!parse({"POM2", "--fujinet", "--fujinet-slot", "0"}, help).has_value());
}

// Bug hunt #10: `--ai-control=` and `--fujinet=` parsed their port with
// atoi, so `8080junk` armed 8080 and `4294967376` wrapped to a perfectly
// valid 80 — the control server bound to a port the user never typed.
void testPortValueRejectsGarbageAndOverflow()
{
    bool help = false;
    for (const char* bad : { "--ai-control=8080junk", "--ai-control=4294967376",
                             "--ai-control=99999", "--fujinet=1985x",
                             "--fujinet=4294968021" }) {
        assert(!parse({ "POM2", bad }, help).has_value() &&
               "a port that is not a port was accepted");
    }
    auto ok = parse({ "POM2", "--ai-control=6503", "--fujinet=1985" }, help);
    assert(ok && ok->aiControlPort == 6503 && ok->fujiNetPort == 1985);
    std::printf("  ok: --ai-control= / --fujinet= refuse garbage and overflow\n");
}

void testPositionalDisk()
{
    bool help = false;
    auto p = parse({"POM2", "game.dsk"}, help);
    assert(p.has_value());
    assert(!help);
    assert(p->bootDiskPath == "game.dsk");
    assert(!p->kiosk);
}

void testKioskFlagWithDisk()
{
    bool help = false;
    auto p = parse({"POM2", "--kiosk", "game.dsk"}, help);
    assert(p.has_value());
    assert(p->kiosk);
    assert(p->bootDiskPath == "game.dsk");
}

void testKioskFlagOnly()
{
    bool help = false;
    auto p = parse({"POM2", "--kiosk"}, help);
    assert(p.has_value());
    assert(p->kiosk);
    assert(p->bootDiskPath.empty());
}

void testPositionalComposesWithFlags()
{
    bool help = false;
    auto p = parse({"POM2", "--preset", "iie", "game.po"}, help);
    assert(p.has_value());
    assert(p->preset == pom2::CliPreset::AppleIIe);
    assert(p->bootDiskPath == "game.po");
}

void testTwoPositionalsRejected()
{
    bool help = false;
    auto p = parse({"POM2", "a.dsk", "b.dsk"}, help);
    assert(!p.has_value());     // only one disk image allowed
}

void testUnknownFlagStillRejected()
{
    bool help = false;
    auto p = parse({"POM2", "--bogus"}, help);
    assert(!p.has_value());
}

void testNoArgsCleanPlan()
{
    bool help = false;
    auto p = parse({"POM2"}, help);
    assert(p.has_value());
    assert(!p->kiosk);
    assert(p->bootDiskPath.empty());
}

void testAddrParsingHex()
{
    // Bare addresses are HEX (Apple II convention): "2000" → $2000,
    // "0300" → $0300. "$"/"0x" prefixes also hex. (R3-#1)
    bool help = false;
    auto p = parse({"POM2", "--load", "2000:dummy.bin", "--run", "0300"}, help);
    assert(p.has_value());
    assert(p->deferredActions.size() == 2);
    assert(p->deferredActions[0].kind == pom2::CliAction::Kind::Load);
    assert(p->deferredActions[0].addressI == 0x2000);
    assert(p->deferredActions[0].pathS == "dummy.bin");
    assert(p->deferredActions[1].kind == pom2::CliAction::Kind::Run);
    assert(p->deferredActions[1].addressI == 0x0300);

    assert(parse({"POM2", "--run", "768"},   help)->deferredActions[0].addressI == 0x768);
    assert(parse({"POM2", "--run", "$4000"}, help)->deferredActions[0].addressI == 0x4000);
    assert(parse({"POM2", "--run", "0xC0"},  help)->deferredActions[0].addressI == 0x00C0);
    assert(parse({"POM2", "--run", "FFFF"},  help)->deferredActions[0].addressI == 0xFFFF);
}

void testAddrParsingRejectsGarbage()
{
    // Trailing garbage and out-of-range must be rejected (not silently
    // truncated to a partial parse). (R3-#2)
    bool help = false;
    assert(!parse({"POM2", "--run",  "12ZZ"}, help).has_value());
    assert(!parse({"POM2", "--run",  "3G"},   help).has_value());
    assert(!parse({"POM2", "--run",  "10000"},help).has_value());  // > $FFFF
    assert(!parse({"POM2", "--load", "ZZ:dummy.bin"}, help).has_value());
}

// The cross-development line (2026-11-29): `--load PATH` with the address in
// the file name's #06AAAA tag, a Windows drive path that is not an address,
// and the debugger's three flags. The tag itself is read when the action
// runs (cli_runner pins that half).
void testLoadWithoutAddressAndDebuggerFlags()
{
    using K = pom2::CliAction::Kind;
    bool help = false;
    auto p = parse({"POM2", "--session-load", "part4.pom2session",
                    "--load", "PART5#066000", "--break", "6000", "--run", "6000",
                    "--symbols", "part5.lbl", "--source-map", "part5.rep"}, help);
    assert(p && !help);
    assert(p->deferredActions.size() == 4);
    assert(p->deferredActions[0].kind == K::SessionLoad);
    assert(p->deferredActions[1].kind == K::Load);
    assert(p->deferredActions[1].addressI == -1 && "no address: the name's tag gives it");
    assert(p->deferredActions[1].pathS == "PART5#066000");
    assert(p->deferredActions[2].kind == K::Break && p->deferredActions[2].addressI == 0x6000);
    assert(p->deferredActions[3].kind == K::Run && p->deferredActions[3].addressI == 0x6000);
    assert(p->symbolsPath == "part5.lbl" && p->sourceMapPath == "part5.rep");

    // A drive letter is a path, not $000C; ADDR: before it still splits.
    auto win = parse({"POM2", "--load", "C:\\demo\\PART5#066000"}, help);
    assert(win && win->deferredActions[0].addressI == -1);
    assert(win->deferredActions[0].pathS == "C:\\demo\\PART5#066000");
    auto both = parse({"POM2", "--load", "6000:C:/demo/part5.bin"}, help);
    assert(both && both->deferredActions[0].addressI == 0x6000);
    assert(both->deferredActions[0].pathS == "C:/demo/part5.bin");

    // --mount BEFORE any --session-load stays a startup mount; AFTER one it
    // is an ordered action — the disk swapped into the restored drive.
    auto swap = parse({"POM2", "--mount", "s6d2:other.dsk", "--session-load", "part4.pom2session",
                       "--mount", "s6d1:megademo.dsk", "--load", "PART5#066000", "--run", "6000"}, help);
    assert(swap && swap->mounts.size() == 1 && swap->mounts[0].drive == 2 &&
           "a --mount before the session load keeps today's behaviour");
    assert(swap->deferredActions.size() == 4);
    assert(swap->deferredActions[0].kind == K::SessionLoad);
    assert(swap->deferredActions[1].kind == K::Mount);
    assert(swap->deferredActions[1].slotI == 6 && swap->deferredActions[1].driveI == 1);
    assert(swap->deferredActions[1].pathS == "megademo.dsk");
    assert(swap->deferredActions[2].kind == K::Load && swap->deferredActions[3].kind == K::Run);
    assert(!parse({"POM2", "--session-load", "s.pom2session", "--mount", "s6d0:x.dsk"}, help) &&
           "the same shape rules after a session load");

    // --session-reopen-disks modifies the --session-load before it; the
    // //c+ drives after a session load are ordered swaps (slot 0); a save
    // records paths unless --session-save-no-paths.
    auto reopen = parse({"POM2", "--35-disk1", "boot.po", "--session-load", "part4.pom2session",
                         "--session-reopen-disks", "--35-disk2", "data.po",
                         "--session-save", "a.pom2session", "--session-save-no-paths", "b.pom2session"}, help);
    assert(reopen && reopen->disk35Internal == "boot.po" && "before the load: a startup mount");
    assert(reopen->deferredActions.size() == 4);
    assert(reopen->deferredActions[0].kind == K::SessionLoad && reopen->deferredActions[0].reopenDisks);
    assert(reopen->deferredActions[1].kind == K::Mount && reopen->deferredActions[1].slotI == 0 &&
           reopen->deferredActions[1].driveI == 2 && reopen->deferredActions[1].pathS == "data.po");
    assert(reopen->deferredActions[2].kind == K::SessionSave && reopen->deferredActions[2].recordPaths);
    assert(reopen->deferredActions[3].kind == K::SessionSave && !reopen->deferredActions[3].recordPaths);
    assert(reopen->disk35External.empty());
    assert(!parse({"POM2", "--session-reopen-disks", "--session-load", "s.pom2session"}, help) &&
           "it needs a --session-load before it");
    assert(!parse({"POM2", "--session-save-no-paths"}, help));
    // What sets up the start-up machine cannot follow the session.
    for (const char* flag : {"--tape", "--slot", "--prodos-folder", "--blank-disk", "--fujinet-slot"})
        assert(!parse({"POM2", "--session-load", "s.pom2session", flag, "4=empty"}, help));
    assert(!parse({"POM2", "--session-load", "s.pom2session", "--fujinet"}, help));
    assert(!parse({"POM2", "--session-load", "s.pom2session", "--ezcolor=4"}, help));
    assert(parse({"POM2", "--slot", "4=empty", "--session-load", "s.pom2session"}, help));
    // The session rebuilds its own machine: a profile after it was accepted,
    // then lost (bug hunt 2026-12-17).
    assert(!parse({"POM2", "--session-load", "s.pom2session", "--preset", "iic"}, help));
    assert(!parse({"POM2", "--session-load", "s.pom2session", "-p", "iic"}, help));
    assert(!parse({"POM2", "--session-load", "s.pom2session", "--ii-plus"}, help));
    assert(parse({"POM2", "--preset", "iic", "--session-load", "s.pom2session"}, help));
    auto plain = parse({"POM2", "--session-load", "s.pom2session"}, help);
    assert(plain && !plain->deferredActions[0].reopenDisks && "off by default");
    // The debugger's state in the session: auto unless told (SessionDebugger.h).
    assert(plain->deferredActions[0].debuggerMode == 0 && "auto: an empty debugger takes it");
    auto keep = parse({"POM2", "--session-load", "a.pom2session", "--session-load", "b.pom2session",
                       "--session-keep-debugger"}, help);
    assert(keep && keep->deferredActions[0].debuggerMode == 0 &&
           keep->deferredActions[1].debuggerMode == 1 && "the latest --session-load");
    auto replace = parse({"POM2", "--session-load", "a.pom2session", "--session-replace-debugger"}, help);
    assert(replace && replace->deferredActions[0].debuggerMode == 2);
    assert(!parse({"POM2", "--session-keep-debugger", "--session-load", "s.pom2session"}, help) &&
           "it needs a --session-load before it");
    assert(!parse({"POM2", "--session-load", "s.pom2session", "--session-keep-debugger",
                   "--session-replace-debugger"}, help) && "one or the other");

    // --stop (2026-11-30): the sequence ENDS stopped, wherever it is written
    // — one action, read by the runner before the loop (cli_runner pins
    // that half). Grouik's line, with Windows paths, and the flag twice.
    auto stop = parse({"POM2", "--session-load", "C:\\demos\\part4.pom2session",
                       "--session-reopen-disks", "--load", "C:\\build\\PART5#066000",
                       "--stop", "--stop"}, help);
    assert(stop && !help);
    assert(stop->deferredActions.size() == 3 && "--stop twice is one action");
    assert(stop->deferredActions[0].kind == K::SessionLoad && stop->deferredActions[0].reopenDisks);
    assert(stop->deferredActions[0].pathS == "C:\\demos\\part4.pom2session");
    assert(stop->deferredActions[1].kind == K::Load && stop->deferredActions[1].addressI == -1);
    assert(stop->deferredActions[1].pathS == "C:\\build\\PART5#066000");
    assert(stop->deferredActions[2].kind == K::Stop);
    auto first = parse({"POM2", "--stop", "--run", "6000"}, help);
    assert(first && first->deferredActions.size() == 2 && first->deferredActions[0].kind == K::Stop &&
           first->deferredActions[1].kind == K::Run && "written first, it still parses");

    assert(!parse({"POM2", "--load", "6000:"}, help) && "an address with no path");
    assert(!parse({"POM2", "--run", "$0x4000"}, help));
    assert(!parse({"POM2", "--break", "0x0xC0"}, help));
    assert(!parse({"POM2", "--break", "12ZZ"}, help));
    assert(!parse({"POM2", "--break"}, help));
    assert(!parse({"POM2", "--symbols"}, help));
    assert(!parse({"POM2", "--source-map"}, help));
}

void testPresetIieUnenhanced()
{
    // The documented Unenhanced-//e preset family must be CLI-reachable. (R3-#3)
    bool help = false;
    assert(parse({"POM2","--preset","iie-u"},        help)->preset
               == pom2::CliPreset::AppleIIeUnenhanced);
    assert(parse({"POM2","--preset","iieunenhanced"},help)->preset
               == pom2::CliPreset::AppleIIeUnenhanced);
    assert(parse({"POM2","--preset","apple2e-1983"}, help)->preset
               == pom2::CliPreset::AppleIIeUnenhanced);
    assert(parse({"POM2","--preset","//e-u"},        help)->preset
               == pom2::CliPreset::AppleIIeUnenhanced);
    // Plain "iie" still resolves to the Enhanced profile (not the new one).
    assert(parse({"POM2","--preset","iie"}, help)->preset
               == pom2::CliPreset::AppleIIe);

    // The PAL Unenhanced machine (the French Touch 6502-only corpus:
    // OLDSKOOL FORT ET VERT needs NMOS + 50 Hz).
    assert(parse({"POM2","--preset","iie-u-pal"},   help)->preset
               == pom2::CliPreset::AppleIIeUnenhancedPAL);
    assert(parse({"POM2","--preset","frenchtouch"}, help)->preset
               == pom2::CliPreset::AppleIIeUnenhancedPAL);
    // …and "iie-pal" still means the Enhanced PAL machine.
    assert(parse({"POM2","--preset","iie-pal"}, help)->preset
               == pom2::CliPreset::AppleIIePAL);
}

// ── classifyDiskForSlot ──────────────────────────────────────────────────

// Create a temp file of exactly `size` bytes with the given name.
std::string makeFile(const fs::path& dir, const std::string& name, uint64_t size)
{
    const fs::path p = dir / name;
    std::ofstream f(p, std::ios::binary);
    if (size) { f.seekp(static_cast<std::streamoff>(size) - 1); f.put('\0'); }
    f.close();
    return p.string();
}

// Write a REAL 2IMG envelope: a header (64 bytes, or the 52 some tools
// write) declaring `payload` bytes of data right after it, then the
// payload, then `trailer` bytes of comment.
// `makeFile` above produces all-zero files, so a `.2mg` built by it carries
// no magic and exercises the size-heuristic fallback instead — both paths
// matter, hence the two helpers.
std::string make2mg(const fs::path& dir, const std::string& name,
                    uint64_t payload, uint64_t trailer = 0,
                    uint64_t declaredLenOverride = 0, unsigned headerLen = 64)
{
    const fs::path p = dir / name;
    std::ofstream f(p, std::ios::binary);
    unsigned char hdr[64] = {0};
    std::memcpy(hdr, "2IMG", 4);
    std::memcpy(hdr + 4, "POM2", 4);
    hdr[8] = static_cast<unsigned char>(headerLen);
    const auto put32 = [&hdr](int o, uint64_t v) {
        hdr[o]     = static_cast<unsigned char>( v        & 0xFF);
        hdr[o + 1] = static_cast<unsigned char>((v >>  8) & 0xFF);
        hdr[o + 2] = static_cast<unsigned char>((v >> 16) & 0xFF);
        hdr[o + 3] = static_cast<unsigned char>((v >> 24) & 0xFF);
    };
    put32(24, headerLen);                           // data offset
    put32(28, declaredLenOverride ? declaredLenOverride : payload);
    f.write(reinterpret_cast<const char*>(hdr), headerLen);
    const std::vector<char> body(static_cast<size_t>(payload), '\0');
    f.write(body.data(), static_cast<std::streamsize>(body.size()));
    const std::vector<char> tail(static_cast<size_t>(trailer), 'C');
    if (trailer) f.write(tail.data(), static_cast<std::streamsize>(tail.size()));
    f.close();
    return p.string();
}

// The 2IMG envelope is classified by PARSING its header, not by guessing
// from the file size: the format allows an arbitrary data offset plus a
// comment/creator trailer, so size arithmetic mis-buckets ordinary
// CiderPress output. Pins the three payload sizes that pick a slot class,
// each with a trailer that used to push the file into no bucket at all.
void test2mgHeaderClassification()
{
    fs::path dir = pom2test::tempDir() / "pom2_cli_kiosk_2mg";
    fs::create_directories(dir);

    // 800K payload + a comment block → still a 3.5" disk. Before the header
    // parse, `sz = 64 + 819200 + 900` fell past the `< 819200 + 4096` window
    // only for large comments, and any comment ≥ 4 KB was refused outright.
    assert(classifyDiskForSlot(make2mg(dir, "c35.2mg", 819200, 5000))
           == DiskSlotClass::Sony35);
    assert(classifyDiskForSlot(make2mg(dir, "c400.2mg", 409600, 5000))
           == DiskSlotClass::Sony35);
    assert(classifyDiskForSlot(make2mg(dir, "c1440.2mg", 1474560, 5000))
           == DiskSlotClass::Sony35);
    // Hard-disk payload + comment: `sz % 512` and `(sz - 64) % 512` both
    // non-zero → the old rules returned Unknown and the drop was refused.
    assert(classifyDiskForSlot(make2mg(dir, "chd.2mg", 4u * 1024 * 1024, 100))
           == DiskSlotClass::Hdv);
    // A 52-byte header, which every loader takes: neither `sz % 512` nor
    // `(sz - 64) % 512` is zero, so a hard disk was refused (2026-12-23).
    assert(classifyDiskForSlot(make2mg(dir, "short.2mg", 4u * 1024 * 1024, 0, 0, 52))
           == DiskSlotClass::Hdv);
    // 5.25" ProDOS payload.
    assert(classifyDiskForSlot(make2mg(dir, "c525.2mg", 143360, 100))
           == DiskSlotClass::Floppy525);
    // A ProDOS volume between 143 KB and 800 KB belongs on the HDV card —
    // the 5.25" loader rejects it by size, so routing it there dead-ended.
    assert(classifyDiskForSlot(make2mg(dir, "mid.2mg", 400 * 512))
           == DiskSlotClass::Hdv);
    // A payload window running past EOF is a malformed envelope: fall back
    // to the size heuristics rather than trusting the header.
    assert(classifyDiskForSlot(
               make2mg(dir, "bad.2mg", 819200, 0, /*declaredLen=*/99u << 20))
           == DiskSlotClass::Sony35);

    struct Example {
        const char* name;
        uint32_t payload;
        char format;
        DiskSlotClass slot;
    };
    const Example aliases[] = {
        {"dos.2img", 143360, 0, DiskSlotClass::Floppy525},
        {"prodos.2IMG", 143360, 1, DiskSlotClass::Floppy525},
        {"full-nib.2img", 232960, 2, DiskSlotClass::Floppy525},
        {"short-nib.2img", 223440, 2, DiskSlotClass::Floppy525},
        {"single.2img", 409600, 1, DiskSlotClass::Sony35},
        {"double.2img", 819200, 1, DiskSlotClass::Sony35},
        {"superdrive.2img", 1474560, 1, DiskSlotClass::Sony35},
        {"small-volume.2img", 204800, 1, DiskSlotClass::Hdv},
        {"large-volume.2img", 4194304, 1, DiskSlotClass::Hdv},
    };
    bool matched = true;
    for (const auto& example : aliases) {
        const auto path = make2mg(dir, example.name, example.payload, 5000);
        std::fstream header(path, std::ios::in | std::ios::out | std::ios::binary);
        header.seekp(12);
        header.put(example.format);
        header.close();
        if (classifyDiskForSlot(path) != example.slot) {
            std::fprintf(stderr, "Incorrect drive for %s\n", example.name);
            matched = false;
        }
    }
    assert(matched);

    fs::remove_all(dir);
}

void testClassifier()
{
    fs::path dir = pom2test::tempDir() / "pom2_cli_kiosk_test";
    fs::create_directories(dir);

    // 5.25" Disk II by extension (size-agnostic for these).
    assert(classifyDiskForSlot(makeFile(dir, "a.dsk", 143360)) == DiskSlotClass::Floppy525);
    assert(classifyDiskForSlot(makeFile(dir, "a.do",  143360)) == DiskSlotClass::Floppy525);
    assert(classifyDiskForSlot(makeFile(dir, "a.nib", 232960)) == DiskSlotClass::Floppy525);
    // The 6384-per-track nibble dump has an extension of its own. The loader
    // always knew the format by its size; the pickers and this classifier
    // only knew `.nib`, so a `.nb2` could not be chosen at all.
    assert(classifyDiskForSlot(makeFile(dir, "a.nb2", 223440)) == DiskSlotClass::Floppy525);
    assert(classifyDiskForSlot(makeFile(dir, "A.NB2", 223440)) == DiskSlotClass::Floppy525);
    assert(classifyDiskForSlot(makeFile(dir, "a.woz", 200000)) == DiskSlotClass::Floppy525);
    assert(classifyDiskForSlot(makeFile(dir, "a.moof", 200000)) == DiskSlotClass::Sony35);
    assert(classifyDiskForSlot(makeFile(dir, "a.d13", 116480)) == DiskSlotClass::Floppy525);
    // .po @ 143360 = 5.25" ProDOS; @ 800K = 3.5".
    assert(classifyDiskForSlot(makeFile(dir, "p525.po", 143360)) == DiskSlotClass::Floppy525);
    assert(classifyDiskForSlot(makeFile(dir, "p35.po",  819200)) == DiskSlotClass::Sony35);
    assert(classifyDiskForSlot(makeFile(dir, "p400.po", 409600)) == DiskSlotClass::Sony35);
    assert(classifyDiskForSlot(makeFile(dir, "p1440.po", 1474560)) == DiskSlotClass::Sony35);
    assert(classifyDiskForSlot(makeFile(dir, "m35.2mg", 819200)) == DiskSlotClass::Sony35);
    // HDV: 512-aligned. A `.hdv` is a hard disk at ANY size — including
    // EXACTLY 800K (1600 blocks). Regression: the old `> 819200` bound dropped
    // exactly-800K .hdv images (AppleWorks_AW.hdv) into Unknown.
    assert(classifyDiskForSlot(makeFile(dir, "aw.hdv", 819200)) == DiskSlotClass::Hdv);
    assert(classifyDiskForSlot(makeFile(dir, "small.hdv", 143360)) == DiskSlotClass::Hdv);
    assert(classifyDiskForSlot(makeFile(dir, "h.hdv", 1024 * 1024)) == DiskSlotClass::Hdv);
    assert(classifyDiskForSlot(makeFile(dir, "h.2mg", 4 * 1024 * 1024)) == DiskSlotClass::Hdv);
    // A `.2mg` stays ambiguous: exactly 800K is a 3.5" disk (asserted above),
    // not an HDV — only LARGER .2mg reach the HDV bucket.
    // An 800K `.dsk` / `.image` is a Sony 3.5" payload, NOT a 5.25" one:
    // Disk35Image takes a bare 819200-byte image under either name. Routing
    // them to the 5.25" loader made a droppable disk fail with a message
    // that listed only 5.25" sizes.
    assert(classifyDiskForSlot(makeFile(dir, "big.dsk",   819200)) == DiskSlotClass::Sony35);
    assert(classifyDiskForSlot(makeFile(dir, "single.dsk", 409600)) == DiskSlotClass::Sony35);
    assert(classifyDiskForSlot(makeFile(dir, "s.image",   819200)) == DiskSlotClass::Sony35);
    assert(classifyDiskForSlot(makeFile(dir, "small.dsk", 143360)) == DiskSlotClass::Floppy525);
    // A raw block image past the 3.5" sizes is a hard disk under .po and
    // .image too (`pom2_disk new X.po --prodos --blocks N`): it was refused as "not a
    // disk image" until 2026-12-23. Never above ProDOS's 65536 blocks.
    assert(classifyDiskForSlot(makeFile(dir, "vol.po", 2 * 1024 * 1024)) == DiskSlotClass::Hdv);
    assert(classifyDiskForSlot(makeFile(dir, "vol.image", 2 * 1024 * 1024)) == DiskSlotClass::Hdv);
    assert(classifyDiskForSlot(makeFile(dir, "max.po", 65536 * 512)) == DiskSlotClass::Hdv);
    assert(classifyDiskForSlot(makeFile(dir, "over.po", 65537 * 512)) == DiskSlotClass::Unknown);
    assert(classifyDiskForSlot(makeFile(dir, "ragged.po", 2 * 1024 * 1024 + 1)) == DiskSlotClass::Unknown);
    assert(classifyDiskForSlot(makeFile(dir, "s1440.image", 1474560)) == DiskSlotClass::Sony35);
    // Unknown: wrong extension, wrong size, or missing file.
    assert(classifyDiskForSlot(makeFile(dir, "x.txt", 143360)) == DiskSlotClass::Unknown);
    assert(classifyDiskForSlot(makeFile(dir, "odd.po", 999))   == DiskSlotClass::Unknown);
    assert(classifyDiskForSlot((dir / "does_not_exist.dsk").string()) == DiskSlotClass::Unknown);

    fs::remove_all(dir);
}

void testIntArgOverflowRejected()
{
    bool help = false;
    // Values > INT_MAX must be REJECTED, not truncated by long->int to a
    // bogus-but-positive cycles/frame or step count (the n<=0 guard alone
    // missed wrap-to-positive). 9999999999 and 0x1_0000_220D both overflow.
    assert(!parse({"POM2", "--speed", "9999999999"}, help).has_value());
    assert(!parse({"POM2", "--step",  "4294984461"}, help).has_value());
    // Sane in-range values still parse.
    assert(parse({"POM2", "--speed", "1000000"}, help).has_value());
    assert(parse({"POM2", "--step",  "100"}, help).has_value());
}

void testSpeedClampedToAiServerCeiling()
{
    bool help = false;
    // --speed is the worker's per-frame cycle budget; values past the AI
    // server's 2M ceiling (AiControlServer kMaxCpf) produced multi-second
    // uninterruptible frames. They are CLAMPED (with a warning), not
    // rejected, so scripted launches keep working.
    auto p = parse({"POM2", "--speed", "2000000000"}, help);
    assert(p.has_value());
    assert(p->executionSpeed.has_value());
    assert(*p->executionSpeed == 2'000'000);
    // The boundary and in-range values pass through unchanged.
    p = parse({"POM2", "--speed", "2000000"}, help);
    assert(p.has_value() && *p->executionSpeed == 2'000'000);
    p = parse({"POM2", "--speed", "17045"}, help);
    assert(p.has_value() && *p->executionSpeed == 17045);
}

// ── "--flag VALUE" for a flag whose value only attaches with "=" ────────
// Hunt #4 item #17. `--ai-control`, `--fujinet`, `--fujinet-serial` and
// `--rgb-card-invert-bit7` take their value after an `=`. Written with a
// space, the value fell straight through to the positional-disk branch:
// `POM2 --ai-control 6503` armed the server on the DEFAULT port and then
// reported "unrecognised disk image: 6503" — two wrong outcomes from one
// plausible command line, neither of them an error.
void testSpaceSeparatedValueRejected()
{
    bool help = false;

    assert(!parse({"POM2", "--ai-control", "6503"}, help).has_value());
    assert(!parse({"POM2", "--fujinet", "1985"}, help).has_value());
    assert(!parse({"POM2", "--rgb-card-invert-bit7", "on"}, help).has_value());
    assert(!parse({"POM2", "--rgb-card-invert-bit7", "OFF"}, help).has_value());
    assert(!parse({"POM2", "--fujinet-serial", "/dev/ttyUSB0"}, help).has_value());
    assert(!parse({"POM2", "--fujinet-serial", "COM3"}, help).has_value());

    // The `=` form is the one that works, and still does.
    auto ok = parse({"POM2", "--ai-control=6503"}, help);
    assert(ok.has_value() && ok->aiControl && ok->aiControlPort == 6503);
    auto fj = parse({"POM2", "--fujinet=1985"}, help);
    assert(fj.has_value() && fj->fujiNetPort == 1985);

    // And the check must stay NARROW: a bare flag followed by a positional
    // disk image is a legitimate invocation and must not be collateral.
    auto disk = parse({"POM2", "--ai-control", "game.dsk"}, help);
    assert(disk.has_value());
    assert(disk->aiControl && disk->bootDiskPath == "game.dsk");
    auto disk2 = parse({"POM2", "--rgb-card-invert-bit7", "extasie.woz"}, help);
    assert(disk2.has_value());
    assert(disk2->rgbCardInvertBit7.has_value() && *disk2->rgbCardInvertBit7);
    assert(disk2->bootDiskPath == "extasie.woz");
    // A bare flag as the LAST argument is fine too.
    auto last = parse({"POM2", "--fujinet"}, help);
    assert(last.has_value() &&
           last->fujiNet == pom2::CliPlan::FujiNetTransport::Tcp);
}

// `POM2 --version` used to be rejected as an unknown flag while
// `pom2_headless --version` worked — the one thing a user reaching for it
// (attaching a version to a bug report) cannot work around. It takes the
// --help exit path: nullopt, with helpRequested set so the caller exits 0.
void testVersionFlag()
{
    bool help = false;
    assert(!parse({"POM2", "--version"}, help).has_value());
    assert(help);
    help = false;
    assert(!parse({"POM2", "-v"}, help).has_value());
    assert(help);
}

}  // namespace

// ── The usage text and the parser name the same flags ────────────────────
// TODO G5-5: `--prodos-folder` once parsed and was absent from printUsage(),
// the text CLAUDE.md calls the source of truth. Both CLIs are checked —
// pom2_headless has its own parser and its own usage(), and it is the one CI
// runs. Scraped from the sources: every `-x` / `--xx` token in the usage
// function, against every quoted `"-x` / `"--xx` literal after it, comments
// stripped. Falsifiable: add a flag to either side only and this fails.
std::string slurpSource(const char* rel)
{
    std::ifstream f(std::string(POM2_TEST_SOURCE_DIR) + "/" + rel);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::string stripLineComments(const std::string& text)
{
    std::string out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        bool quoted = false;
        std::size_t cut = line.size();
        for (std::size_t i = 0; i + 1 < line.size(); ++i) {
            if (line[i] == '"' && (i == 0 || line[i - 1] != '\\')) quoted = !quoted;
            if (!quoted && line[i] == '/' && line[i + 1] == '/') { cut = i; break; }
        }
        out += line.substr(0, cut);
        out += '\n';
    }
    return out;
}

void checkUsageParserSymmetry(const char* rel, const char* usageStart)
{
    const std::string src = slurpSource(rel);
    const std::size_t u0 = src.find(usageStart);
    assert(u0 != std::string::npos && "usage function not found");
    const std::size_t u1 = src.find("\n}\n", u0);
    assert(u1 != std::string::npos);
    const std::string usage  = src.substr(u0, u1 - u0);
    const std::string parser = stripLineComments(src.substr(u1));

    std::set<std::string> inUsage, inParser;
    const std::regex usageFlag(R"((^|[^A-Za-z0-9-])(--?[A-Za-z0-9+][A-Za-z0-9+-]*))");
    for (std::sregex_iterator it(usage.begin(), usage.end(), usageFlag), end; it != end; ++it)
        inUsage.insert((*it)[2]);
    const std::regex parserFlag(R"_("(--?[A-Za-z0-9+][A-Za-z0-9+-]*))_");
    for (std::sregex_iterator it(parser.begin(), parser.end(), parserFlag), end; it != end; ++it)
        inParser.insert((*it)[1]);

    bool ok = inUsage.size() > 10;
    for (const auto& f : inParser)
        if (!inUsage.count(f)) { std::printf("  %s: %s parses but is not in the usage text\n", rel, f.c_str()); ok = false; }
    for (const auto& f : inUsage)
        if (!inParser.count(f)) { std::printf("  %s: %s is documented but never parsed\n", rel, f.c_str()); ok = false; }
    if (!ok) std::printf("FAIL: usage/parser symmetry in %s (%zu vs %zu flags)\n",
                         rel, inUsage.size(), inParser.size());
    assert(ok);
}

// ── Every flag no other case pinned, table-driven (TODO G5-5) ─────────────
// What a flag PUTS in the plan, including the deferred actions' order —
// runDeferredActions replays them in CLI order.
void testRemainingFlagsTable()
{
    using K = pom2::CliAction::Kind;
    bool help = false;

    auto p = parse({"POM2",
                    "--paste", "keys.txt",
                    "--tape", "game.wav",
                    "--save-tape", "out", "--save-tape-format", "WAV",
                    "--35-disk1", "a.po", "--35-disk2", "b.2mg",
                    "--display", "amber",
                    "--cpu-max", "--ii-plus",
                    "--prodos-folder", "hostdir",
                    "--play", "--rec", "--rewind", "--trace-brk", "--beam-view",
                    "--snapshot-save", "s1.snap", "--snapshot-load", "s0.snap",
                    "--session-save", "game.pom2session", "--session-load", "other.pom2session",
                    "--rgb-card-invert-bit7=off"}, help);
    assert(p.has_value() && !help);
    assert(p->initialTapePath == "game.wav" && p->initialTapeAutoPlay);
    assert(p->saveTapePath == "out");
    assert(p->saveTapeFormat == pom2::CliSaveTapeFormat::Wav);
    assert(pom2::resolveSaveTapePath(p->saveTapePath, p->saveTapeFormat) == "out.wav");
    assert(pom2::resolveSaveTapePath("x.ACI", pom2::CliSaveTapeFormat::Wav) == "x.ACI");
    assert(pom2::resolveSaveTapePath("x", pom2::CliSaveTapeFormat::NoHint) == "x.aci");
    assert(p->disk35Internal == "a.po" && p->disk35External == "b.2mg");
    assert(p->displayMode == pom2::CliDisplayMode::MonoAmber);
    assert(p->cpuMax && p->forceIIPlus && !p->watchDisks);
    assert(parse({"POM2", "--watch-disks", "a.dsk"}, help)->watchDisks);
    assert(p->prodosFolderPath == "hostdir");
    assert(p->rgbCardInvertBit7.has_value() && !*p->rgbCardInvertBit7);

    const std::vector<K> want = { K::Paste, K::PlayTape, K::RecTape, K::RewindTape,
                                  K::TraceBrk, K::BeamView, K::SnapshotSave, K::SnapshotLoad,
                                  K::SessionSave, K::SessionLoad };
    assert(p->deferredActions.size() == want.size());
    for (std::size_t i = 0; i < want.size(); ++i)
        assert(p->deferredActions[i].kind == want[i] && "deferred actions keep CLI order");
    assert(p->deferredActions[0].pathS == "keys.txt");
    assert(p->deferredActions[6].pathS == "s1.snap");
    assert(p->deferredActions[7].pathS == "s0.snap");
    assert(p->deferredActions[8].pathS == "game.pom2session");
    assert(p->deferredActions[9].pathS == "other.pom2session");
    assert(!parse({"POM2", "--session-save"}, help));
    assert(!parse({"POM2", "--session-load"}, help));

    // Every display spelling the usage text and the parser accept.
    const std::vector<std::pair<const char*, pom2::CliDisplayMode>> modes = {
        {"ntsc", pom2::CliDisplayMode::ColorNTSC},   {"chatmauve", pom2::CliDisplayMode::ChatMauveRGB},
        {"mono-white", pom2::CliDisplayMode::MonoWhite}, {"mono-green", pom2::CliDisplayMode::MonoGreen},
        {"mono-amber", pom2::CliDisplayMode::MonoAmber}, {"p31", pom2::CliDisplayMode::MonoGreen},
    };
    for (const auto& [name, mode] : modes) {
        auto d = parse({"POM2", "--display", name}, help);
        assert(d.has_value() && d->displayMode == mode);
    }

    // Refusals: a value flag with no value, a bad enum, a bad on/off.
    for (const auto& bad : std::vector<std::vector<std::string>>{
             {"POM2", "--paste"}, {"POM2", "--tape"}, {"POM2", "--35-disk1"},
             {"POM2", "--snapshot-load"}, {"POM2", "--prodos-folder"},
             {"POM2", "--display", "sepia"}, {"POM2", "--save-tape-format", "mp3"},
             {"POM2", "--rgb-card-invert-bit7=maybe"}}) {
        help = false;
        assert(!parse(bad, help).has_value());
    }

    // -h / --help: the plan is returned and the caller told to exit.
    for (const char* h : {"-h", "--help"}) {
        help = false;
        (void)parse({"POM2", h}, help);
        assert(help);
    }
}

// Relative CLI paths are anchored to the launch directory before glfwInit,
// which chdirs into Contents/Resources inside a macOS .app; and the
// LaunchServices `-psn_` argument is ignored instead of quitting.
void testRelativePathsAnchoredAndPsnIgnored()
{
    const fs::path dir = pom2test::tempDir() / "pom2_cli_anchor";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path before = fs::current_path();
    fs::current_path(dir);
    { std::ofstream(dir / "game.dsk") << 'x'; }
    bool help = false;
    auto plan = parse({"POM2", "-psn_0_12345", "--snapshot-save", "out.snap",
                       "--tape", "missing.wav", "game.dsk"}, help);
    assert(plan && !help && "-psn_ must not reject the command line");
    pom2::absolutizeCliPaths(*plan);
    const fs::path here = fs::current_path();
    assert(fs::path(plan->bootDiskPath) == here / "game.dsk");
    assert(plan->deferredActions.size() == 1);
    assert(fs::path(plan->deferredActions[0].pathS) == here / "out.snap" &&
           "an output path is anchored even before it exists");
    assert(plan->initialTapePath == "missing.wav" &&
           "an input that is not here is left for the resource search");
    auto url = parse({"POM2", "tnfs://host/x.po"}, help);
    assert(url);
    pom2::absolutizeCliPaths(*url);
    assert(url->bootDiskPath == "tnfs://host/x.po");
    assert(!url->tnfsOpenLegacy);
    auto recovery = parse({"POM2", "--tnfs-open-legacy", "tnfs://host/x.po"}, help);
    assert(recovery && recovery->tnfsOpenLegacy && recovery->bootDiskPath == url->bootDiskPath);
    fs::current_path(before);
    fs::remove_all(dir);
}

int main()
{
    bool profileHelp = false;
    const auto profile = parse({"POM2", "--config-profile", "French Touch PAL"}, profileHelp);
    assert(profile && profile->configProfile == "French Touch PAL");
    assert(!parse({"POM2", "--config-profile", "--kiosk"}, profileHelp));
    testRelativePathsAnchoredAndPsnIgnored();
    std::printf("parseCli -psn_ ignored, relative paths anchored: OK\n");
    testRemainingFlagsTable();
    std::printf("parseCli: every remaining flag lands in the plan: OK\n");
    checkUsageParserSymmetry("src/CliDispatcher.cpp", "void printUsage()");
    checkUsageParserSymmetry("src/pom2_headless.cpp", "void usage(");
    // pom2_bench too (CLI-2): --dump-text parsed, used by PERFORMANCE.md,
    // absent from its usage text.
    checkUsageParserSymmetry("src/pom2_bench.cpp", "void usage(");
    std::printf("usage text and parser agree (POM2 and pom2_headless): OK\n");
    testPositionalDisk();
    std::printf("parseCli positional disk: OK\n");
    checkEnvironmentDocumented();
    std::printf("environment variables documented: OK\n");
        testMountFlag();
    std::printf("parseCli --mount sNdM:path: OK\n");
    testKioskFlagWithDisk();
    std::printf("parseCli --kiosk + disk: OK\n");
    testKioskFlagOnly();
    std::printf("parseCli --kiosk only: OK\n");
    testPositionalComposesWithFlags();
    std::printf("parseCli positional + --preset: OK\n");
    testTwoPositionalsRejected();
    std::printf("parseCli rejects two positionals: OK\n");
    testUnknownFlagStillRejected();
    testPortValueRejectsGarbageAndOverflow();
    std::printf("parseCli rejects unknown flag: OK\n");
    testNoArgsCleanPlan();
    std::printf("parseCli no-args clean plan: OK\n");
    testAddrParsingHex();
    std::printf("parseCli --load/--run hex addresses: OK\n");
    testAddrParsingRejectsGarbage();
    std::printf("parseCli rejects garbage/out-of-range addresses: OK\n");
    testLoadWithoutAddressAndDebuggerFlags();
    std::printf("parseCli --load PATH#06AAAA, --break, --symbols, --source-map: OK\n");
    testPresetIieUnenhanced();
    std::printf("parseCli --preset iie-u family: OK\n");
    testIntArgOverflowRejected();
    std::printf("parseCli rejects --speed/--step int overflow: OK\n");
    testSpeedClampedToAiServerCeiling();
    std::printf("parseCli clamps --speed to the 2M cycles/frame ceiling: OK\n");
    testClassifier();
    std::printf("classifyDiskForSlot 5.25/3.5/HDV/unknown: OK\n");
    test2mgHeaderClassification();
    std::printf("classifyDiskForSlot 2IMG header (trailer/offset): OK\n");
    testFujiNetSlotExplicitness();
    std::printf("parseCli --fujinet slot preference vs explicit: OK\n");
    {
        // --ezcolor[=N]: shorthand for --slot N=ezcolor, slot 4 when bare.
        bool help = false;
        using Card = std::pair<int, std::string>;
        auto four = parse({"POM2", "--ezcolor=4"}, help);
        assert(four && four->slotCards == std::vector<Card>{Card(4, "ezcolor")});
        auto seven = parse({"POM2", "--ezcolor=7"}, help);
        assert(seven && seven->slotCards == std::vector<Card>{Card(7, "ezcolor")});
        auto bare = parse({"POM2", "--ezcolor", "game.dsk"}, help);
        assert(bare && bare->slotCards == std::vector<Card>{Card(4, "ezcolor")});
        assert(bare->bootDiskPath == "game.dsk");
        assert(!parse({"POM2", "--ezcolor=0"}, help));
        assert(!parse({"POM2", "--ezcolor=8"}, help));
        assert(!parse({"POM2", "--ezcolor=4x"}, help));
        assert(!parse({"POM2", "--ezcolor="}, help));
        assert(!parse({"POM2", "--ezcolor", "4"}, help) && "written with a space");
    }
    {
        // --slot N= with no key is refused; `empty` empties (bug hunt
        // 2026-11-17: `--slot 3=$CARD` with CARD unset unplugged slot 3).
        bool help = false;
        using Card = std::pair<int, std::string>;
        assert(!parse({"POM2", "--slot", "3="}, help));
        auto emptied = parse({"POM2", "--slot", "3=empty"}, help);
        assert(emptied && emptied->slotCards == std::vector<Card>{Card(3, "")});
    }
    std::printf("parseCli --ezcolor[=N]: OK\n");
    {
        // --printer-port after a --session-load is an ordered action on the
        // RESTORED card; before it, it stays a pre-boot spec (bug hunt
        // 2026-12-09: the load rebuilt the card and the spec was lost).
        bool help = false;
        auto before = parse({"POM2", "--printer-port", "2:tap=on"}, help);
        assert(before && before->printerPortSpecs.size() == 1 && before->deferredActions.empty());
        auto after = parse({"POM2", "--session-load", "s.pom2session",
                            "--printer-port", "2:tap=on"}, help);
        assert(after && after->printerPortSpecs.empty() &&
               after->deferredActions.size() == 2 &&
               after->deferredActions[1].kind == pom2::CliAction::Kind::PrinterPort &&
               after->deferredActions[1].pathS == "2:tap=on");
    }
    std::printf("parseCli --printer-port after --session-load: OK\n");
    testSpaceSeparatedValueRejected();
    std::printf("parseCli rejects \"--flag VALUE\" for =VALUE flags: OK\n");
    testVersionFlag();
    std::printf("parseCli --version / -v: OK\n");
    testBlankDisk();
    std::printf("parseCli --blank-disk drive prefix / defaults: OK\n");

    std::printf("cli_kiosk OK\n");
    return 0;
}

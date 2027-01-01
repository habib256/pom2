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

// utf8_paths — a UTF-8 path opens, is created, replaced, listed, renamed
// and removed by every path helper POM2 has, in a folder whose name no
// single ANSI code page holds (é ü ø Ж 日本). src/Utf8Path.h is the rule.
//
// Where it proves something: the Windows CI job (Pom2PortableTests.cmake).
// A test binary carries no manifest, so its ANSI code page is the runner's
// own — Windows 1252 on the en-US windows-latest image. Ж and 日本 are not in
// 1252: a narrow `fs::path(std::string)`, `fopen(const char*)`,
// `std::ifstream(std::string)` or `path::string()` left anywhere on these
// paths opens `?`-mangled names or throws (MSVC), and the test fails. The
// code page is printed so a run on a UTF-8 runner, where it proves less,
// says so. A process cannot change its own ANSI code page (GetACP is fixed at
// start-up), which is why the condition is the binary's, not set here.
// On POSIX the same steps pass trivially — so a regression of the helpers
// themselves shows on every platform.
//
// Long paths: not part of the policy. Beyond MAX_PATH Windows needs the
// longPathAware manifest AND the system switch; POM2.exe carries the first,
// test binaries and RetroArch neither.

#include "TestTempPath.h"
#include "AcmeReport.h"
#include "AiControlServer.h"
#include "AtomicFileReplace.h"
#include "Cc65DebugInfo.h"
#include "DebuggerSourceMap.h"
#include "DiskImage.h"
#include "disk_playlist.hpp"
#include "EmulationController.h"
#include "NativeFileDialog.h"
#include "PrinterRender.h"
#include "ProgramLoad.h"
#include "QuickSlots.h"
#include "ResourcePaths.h"
#include "SessionFiles.h"
#include "SessionMedia.h"
#include "SnapshotIO.h"
#include "SystemProfile.h"
#include "Utf8Args.h"
#include "Utf8Path.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#  include <windows.h>   // GetACP (WIN32_LEAN_AND_MEAN / NOMINMAX from Utf8Args.h)
#  include <process.h>
#  define POM2_GETPID _getpid
#else
#  include <unistd.h>
#  define POM2_GETPID getpid
#endif

namespace fs = std::filesystem;

namespace {

// UTF-8 spelled with escapes: test sources are not compiled with /utf-8.
const std::string kE   = "\xC3\xA9";          // é
const std::string kU   = "\xC3\xBC";          // ü
const std::string kO   = "\xC3\xB8";          // ø
const std::string kZhe = "\xD0\x96";          // Ж (Cyrillic)
const std::string kJa  = "\xE6\x97\xA5\xE6\x9C\xAC";   // 日本

std::string readAll(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void codePage()
{
#ifdef _WIN32
    const unsigned acp = GetACP();
    std::printf("process ANSI code page: %u%s\n", acp,
                acp == CP_UTF8 ? " (UTF-8: this run proves less than on a legacy page)" : "");
#else
    std::puts("POSIX: paths are bytes; the helpers are the identity");
#endif
}

// fsPath / utf8 round trip, directory creation, atomic write, read back,
// listing, rename, fopenUtf8, remove.
void helpers(const fs::path& dir)
{
    std::puts("the helpers in a folder no ANSI page holds");
    const std::string nameA = "PART5 " + kE + kU + kO + " #066000";
    const std::string nameB = kZhe + kJa + ".bin";
    const fs::path a = dir / pom2::fsPath(nameA);
    // The round trip is exact, separators included.
    assert(pom2::utf8(pom2::fsPath(pom2::utf8(a))) == pom2::utf8(a));
    assert(pom2::utf8(a.filename()) == nameA && "the name comes back as UTF-8");

    std::error_code ec;
    const char bytes[] = "\x60\x01\x02\r\n";              // CR LF kept as bytes
    assert(pom2::writeFileAtomic(a, bytes, sizeof bytes - 1, ec) && !ec);
    assert(readAll(a) == std::string(bytes, sizeof bytes - 1) && "binary, no CRLF translation");
    const char again[] = "\x60\x02";
    assert(pom2::writeFileAtomic(a, again, sizeof again - 1, ec) && readAll(a) == "\x60\x02");

    // A UTF-8 string handed to the program loader opens (u8path inside).
    pom2::ProgramImage image;
    std::string error;
    assert(pom2::readProgramImage(pom2::utf8(a), -1, image, error) && image.address == 0x6000);

    // fopenUtf8: write, then read.
    const fs::path b = dir / pom2::fsPath(nameB);
    if (std::FILE* f = pom2::fopenUtf8(pom2::utf8(b), "wb")) {
        std::fputs("JA", f);
        std::fclose(f);
    } else {
        assert(false && "fopenUtf8 creates a file whose name is not in the code page");
    }
    if (std::FILE* f = pom2::fopenUtf8(pom2::utf8(b), "rb")) {
        char got[3] = {};
        assert(std::fread(got, 1, 2, f) == 2 && std::string(got) == "JA");
        std::fclose(f);
    } else {
        assert(false && "fopenUtf8 reads it back");
    }

    // Listing gives back the exact UTF-8 names.
    std::set<std::string> listed;
    for (const auto& entry : fs::directory_iterator(dir)) listed.insert(pom2::utf8(entry.path().filename()));
    assert(listed.count(nameA) == 1 && listed.count(nameB) == 1);

    // Rename and remove.
    const fs::path c = dir / pom2::fsPath(kJa + "-" + kE + ".bin");
    fs::rename(b, c, ec);
    assert(!ec && fs::exists(c) && !fs::exists(b));
    assert(fs::remove(c, ec) && !ec && !fs::exists(c));
}

// Bytes that are not UTF-8, where a file name comes from another program's
// file: cc65 and ACME copy a name as the C runtime handed it to them, the
// ANSI code page on Windows ("D\xE9mo.s"). u8path throws on it there: from the
// Debugger's Source pane, on the UI thread, that ends the process. fsPath and utf8 throw on nothing; the
// three readers make such a name UTF-8 where it enters (Windows-1252), so the
// row opens "Démo.s" on every system.
void foreignBytes(const fs::path& dir)
{
    std::puts("names that are not UTF-8");
    const std::string latin = "D\xE9mo.s";                // é in Windows-1252
    const std::string named = "D" + kE + "mo.s";           // the same, UTF-8
    const auto wellFormed = [](const std::string& t) {
        for (std::size_t i = 0; i < t.size();) {
            char32_t cp = 0;
            const std::size_t n = pom2::utf8detail::sequenceAt(t, i, cp);
            if (!n) return false;
            i += n;
        }
        return true;
    };
    assert(pom2::utf8OrWindows1252(latin) == named);
    assert(pom2::utf8OrWindows1252(named) == named && "UTF-8 is left alone");
    assert(pom2::utf8OrWindows1252("\x80\x9F") == "\xE2\x82\xAC\xC5\xB8" && "the euro sign, Y with diaeresis");
    for (const std::string& hostile : {std::string("\xFF"), std::string("\xE6\x97"), std::string("\xC0\xAF"),
                                      std::string("\xED\xA0\x80"), std::string("a\xF5z"), latin}) {
        assert(wellFormed(pom2::utf8OrWindows1252(hostile)));
        const fs::path p = pom2::fsPath(hostile);           // never throws
        (void)pom2::utf8(p);
#ifndef _WIN32
        assert(pom2::utf8(p) == hostile && "POSIX: the bytes reach the system as they are");
#endif
    }
#ifdef _WIN32
    assert(pom2::fsPath(latin) == pom2::fsPath(named) && "read as Windows-1252");
    // A lone surrogate (NTFS holds one) comes back from utf8 as three bytes
    // that fsPath reads back to the same name.
    const fs::path lone(std::wstring(L"x") + wchar_t(0xD800) + L"y");
    assert(pom2::fsPath(pom2::utf8(lone)).native() == lone.native());
#endif
    // The three readers, the file on disk under its UTF-8 name.
    { std::ofstream(dir / pom2::fsPath(named)) << "; demo\n"; }
    const auto row = [&](const std::string& map) {
        pom2::DebuggerSourceMap sources;
        std::string error;
        assert(sources.load(map, error));
        pom2::DebugAddress at;
        at.addr = 0x0800;
        const auto* entry = sources.lookup(at);
        assert(entry && entry->file == named && fs::exists(dir / pom2::fsPath(entry->file)));
    };
    row("$0800-$0801 \"" + latin + "\" 7\n");
    pom2::cc65dbg::Conversion cc65;
    std::string error;
    assert(pom2::cc65dbg::toSourceMap(
        "version\tmajor=2,minor=0\n"
        "file\tid=0,name=\"" + latin + "\",size=1,mtime=0x0,mod=0\n"
        "seg\tid=0,name=\"CODE\",start=0x000800,size=0x0002,addrsize=absolute,type=ro\n"
        "span\tid=0,seg=0,start=0,size=2\n"
        "line\tid=0,file=0,line=7,span=0\n", cc65, error));
    row(cc65.text);
    pom2::acme::Conversion acme;
    assert(pom2::acme::toSourceMap("\n; ******** Source: " + latin + "\n"
                                   "     7  0800 a900               \tlda #$00\n", acme, error));
    row(acme.text);
    assert(acme.sourceText.count(named) == 1 && "the listed text is filed under the name the row gives");
    fs::remove(dir / pom2::fsPath(named));

    // The libretro core's .m3u (libretro/disk_playlist.cpp), saved by a
    // Windows editor in the ANSI code page. On Windows fsPath reads "\xED\xA0
    // \x80" as a lone surrogate (utf8()'s spelling of one), and a u8string()
    // of that path would throw out of retro_load_game: the line must fail
    // with a message, like any missing disk.
    const std::string demo = "D" + kE + "mo.dsk";
    {
        std::vector<char> zeros(143360, 0);
        std::error_code ec;
        assert(pom2::writeFileAtomic(dir / pom2::fsPath(demo), zeros.data(), zeros.size(), ec));
    }
    const auto playlist = [&](const std::string& line) {
        const fs::path list = dir / pom2::fsPath("ansi.m3u");
        { std::ofstream(list, std::ios::binary) << line << "\r\n"; }
        std::string why;
        auto disks = pom2::libretro::loadDiskList(list, why);
        fs::remove(list);
        return std::make_pair(std::move(disks), why);
    };
    const auto mixed = playlist("#EXTINF:0,Caf\xE9\r" + demo + "\r\n" + demo + "|Caf\xC3\xA9");
    assert(mixed.first.size() == 2 && mixed.second.empty());
    assert(mixed.first[0].label == "Caf\xC3\xA9" && mixed.first[1].label == mixed.first[0].label);
    const auto emptyPath = dir / "empty.dsk";
    { std::ofstream empty(emptyPath, std::ios::binary); }
    const auto emptySide = playlist(demo + "\nempty.dsk");
    assert(emptySide.first.empty() && emptySide.second.find(":2: empty disk image") != std::string::npos);
    fs::remove(emptyPath);
    const auto surrogate = playlist("\xED\xA0\x80.dsk");
    assert(surrogate.first.empty() && !surrogate.second.empty());
    const auto ansi = playlist("D\xE9mo.dsk");
#ifdef _WIN32
    assert(ansi.first.size() == 1 && fs::equivalent(ansi.first[0].path, dir / pom2::fsPath(demo)) &&
           "the Windows-1252 line opens the disk it names");
#else
    assert(ansi.first.empty() && !ansi.second.empty() && "POSIX: the bytes name another file, absent");
#endif
    fs::remove(dir / pom2::fsPath(demo));
}

// Callers handed a hand-edited setting or a name another program wrote. On
// Windows std::filesystem::u8path THROWS on text that is not UTF-8, with
// nothing to catch it on the UI thread (std::terminate); they go through
// fsPath, which reads such a byte as Windows-1252 and never throws. The guard
// tools/check_utf8_paths.sh refuses a new u8path / u8string in src/.
void latinCallers(const fs::path& dir)
{
    std::puts("callers given a name that is not UTF-8");
    const std::string latin = "D\xE9mo";                   // é in Windows-1252
    // NativeFileDialog.cpp: the extension a save panel did not add.
    assert(pom2::withDefaultExtension(latin, "dsk") == latin + ".dsk");
    assert(pom2::withDefaultExtension(latin + ".po", "dsk") == latin + ".po");
    // ProgramLoad.cpp: the file opened, and its `#06AAAA` tag read off the name.
    const std::string tagged = latin + "#060800";
    const std::string asText = pom2::utf8(dir) + "/" + tagged;
    pom2::ProgramImage image;
    std::string error;
#ifdef _WIN32
    {
        const unsigned char code[2] = {0xEA, 0x60};
        std::error_code ec;
        assert(pom2::writeFileAtomic(dir / pom2::fsPath("D" + kE + "mo#060800"), code, sizeof code, ec));
    }
    assert(pom2::readProgramImage(asText, -1, image, error) && "the Windows-1252 name opens the file it names");
    assert(image.address == 0x0800 && image.addressFromName && image.bytes.size() == 2);
    fs::remove(dir / pom2::fsPath("D" + kE + "mo#060800"));
#else
    assert(!pom2::readProgramImage(asText, -1, image, error) && !error.empty() &&
           "POSIX: the bytes name another file, absent");
#endif
    // QuickSlots.cpp: the slots beside a session named in Windows-1252.
    pom2::QuickSlots::anchorOn(pom2::utf8(dir) + "/" + latin + ".pom2session");
    pom2::QuickSlots slots;
    assert(fs::equivalent(slots.directory(), dir));
#ifdef _WIN32
    assert(slots.slotPath(1).filename() == pom2::fsPath("D" + kE + "mo-slot1.pom2session"));
#else
    assert(pom2::utf8(slots.slotPath(1).filename()) == latin + "-slot1.pom2session");
#endif
}

// The environment: a path variable read through the wide environment.
void environment(const fs::path& dir)
{
    std::puts("a path in the environment");
#ifdef _WIN32
    assert(_wputenv_s(L"POM2_UTF8_PATH_TEST", dir.c_str()) == 0);
#else
    assert(setenv("POM2_UTF8_PATH_TEST", dir.c_str(), 1) == 0);
#endif
    assert(pom2::envPath("POM2_UTF8_PATH_TEST") == dir);
    assert(pom2::envUtf8("POM2_UTF8_PATH_TEST") == pom2::utf8(dir));
    assert(pom2::envPath("POM2_UTF8_PATH_TEST_UNSET_42").empty());
}

// A disk image mounts from the folder (DiskImage opens through fsPath).
void diskImage(const fs::path& dir)
{
    std::puts("a disk image mounts from it");
    const fs::path dsk = dir / pom2::fsPath("megademo " + kZhe + ".dsk");
    std::vector<char> zeros(143360, 0);
    std::error_code ec;
    assert(pom2::writeFileAtomic(dsk, zeros.data(), zeros.size(), ec));
    auto disk = std::make_unique<DiskImage>();
    assert(disk->loadFile(pom2::utf8(dsk)) && "a 140 KB image under a non-ANSI name loads");
}

// A session is saved there and loaded back.
void session(const fs::path& dir)
{
    std::puts("a session saved and loaded there");
    const fs::path file = dir / pom2::fsPath("part4 " + kJa + ".pom2session");
    auto ctrl = std::make_unique<EmulationController>();
    ctrl->setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIPlus));
    { auto state = ctrl->lockState(); state.cpu().setProgramCounter(0x1234); }
    std::string error;
    if (!pom2::saveSessionFile(*ctrl, pom2::utf8(file), error)) {
        std::fprintf(stderr, "save: %s\n", error.c_str());
        assert(false);
    }
    assert(fs::is_regular_file(file));
    { auto state = ctrl->lockState(); state.cpu().setProgramCounter(0x4321); }
    if (!pom2::loadSessionFile(*ctrl, pom2::utf8(file), error)) {
        std::fprintf(stderr, "load: %s\n", error.c_str());
        assert(false);
    }
    auto state = ctrl->lockState();
    assert(state.cpu().getProgramCounter() == 0x1234);
}

// A PNG written there (stb_image_write, STBIW_WINDOWS_UTF8).
void png(const fs::path& dir)
{
    std::puts("a PNG written there");
    const std::string prefix = pom2::utf8(dir / pom2::fsPath("page " + kO));
    std::string error;
    const std::vector<uint8_t> text{'P', 'O', 'M', '2', '\r', '\n', '\f'};
    const int pages = pom2::renderPrinterBytesToPng(text, pom2::IwModel::ImageWriterII, prefix, error);
    if (pages < 1) std::fprintf(stderr, "render: %s\n", error.c_str());
    assert(pages >= 1);
    const fs::path first = pom2::fsPath(prefix + "-1.png");
    assert(fs::is_regular_file(first) && fs::file_size(first) > 8);
    const std::string head = readAll(first).substr(0, 4);
    assert(head == "\x89PNG");
}

// The HTTP path fence over a non-ASCII working directory: a file in it is
// inside; `..` out of it is refused however it is spelt.
void fence(const fs::path& dir)
{
    std::puts("the AI-control path fence over the folder");
    const fs::path project = dir / pom2::fsPath("projet " + kE + kZhe);
    fs::create_directories(project / "sub");
    std::error_code ec;
    const char one[] = "1";
    assert(pom2::writeFileAtomic(project / pom2::fsPath("PART5" + kJa + ".bin"), one, 1, ec));
    assert(pom2::writeFileAtomic(dir / "outside.bin", one, 1, ec));
    const fs::path previous = fs::current_path();
    fs::current_path(project);
    const fs::path root = fs::weakly_canonical(project);
    const auto inside = [&](const std::optional<std::string>& got) {
        if (!got) return true;
        const fs::path p = pom2::fsPath(*got);
        auto r = root.begin(), q = p.begin();
        for (; r != root.end(); ++r, ++q) if (q == p.end() || *r != *q) return false;
        return true;
    };
    const auto ok = pom2::AiControlServer::fencedPath("PART5" + kJa + ".bin", true);
    assert(ok && "a non-ASCII file in the working directory is inside");
    assert(fs::is_regular_file(pom2::fsPath(*ok)) && "and the path it returns opens");
    assert(pom2::AiControlServer::fencedPath("sub/new " + kE + ".pom2session", false) && "a new file inside");
    for (const std::string& spelt : {std::string("../outside.bin"), std::string("..\\outside.bin"),
                                    std::string("sub/..\\..\\outside.bin"), "sub/../../" + kZhe,
                                    pom2::utf8(dir / "outside.bin")}) {
        if (!inside(pom2::AiControlServer::fencedPath(spelt, true)) ||
            !inside(pom2::AiControlServer::fencedPath(spelt, false))) {
            std::fprintf(stderr, "the fence let %s out\n", spelt.c_str());
            assert(false);
        }
    }
    assert(!pom2::AiControlServer::fencedPath(pom2::utf8(dir / "outside.bin"), true));
#ifdef _WIN32
    // Case folds and separators mix on Windows; the canonical form decides.
    std::string upper = pom2::utf8(project / pom2::fsPath("PART5" + kJa + ".bin"));
    for (auto& ch : upper) if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    assert(pom2::AiControlServer::fencedPath(upper, true) && "C:\\DEV and c:\\dev are one folder");
    assert(pom2::AiControlServer::fencedPath("sub\\..\\PART5" + kJa + ".bin", true));
#endif
    fs::current_path(previous);
}

// The /net fence's edges (SessionMedia.h), where they meet the system.
// Linux decides by the mount a lookup is made in, as /proc/self/mountinfo
// names it, not by the folder's name: the -hosts map, a program map (named
// by path or by bare name) or a FUSE automounter, mounted anywhere, refuses;
// a map of home folders, a direct trigger and an offset mount (below a host
// already chosen) do not. No autofs mount is made here: the lines are the
// kernel's format, fed to the parser the walk uses (the Linux CI job also
// runs the walk against real maps: session_machine, realAutomounter).
void fenceEdges(const fs::path& dir)
{
    std::puts("the /net fence's edges");
#ifndef _WIN32
    {
        // A link's target is read into a fixed buffer, whatever size the
        // file system reports for it; a long one still resolves.
        std::error_code ec;
        const fs::path link = dir / "long-link";
        fs::remove(link, ec);
        std::string target = pom2::utf8(dir);
        while (target.size() < 900) target += "/.";
        fs::create_directory_symlink(pom2::fsPath(target), link, ec);
        assert(!ec);
        assert(!pom2::physicallyReachesAutomount(pom2::utf8(link / "x.dsk")) && "followed, and local");
        fs::remove(link, ec);
    }
#endif
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    unsigned long devMajor = 0, devMinor = 0;
    pom2::LinuxMountKind kind = pom2::LinuxMountKind::Other;
    const auto parse = [&](const std::string& line) {
        devMajor = devMinor = 9999;
        kind = pom2::LinuxMountKind::Other;
        return pom2::readMountinfoLine(line, devMajor, devMinor, kind);
    };
    assert(parse("37 25 0:32 / /net rw,relatime shared:20 - autofs -hosts "
                "rw,fd=7,pgrp=1234,timeout=300,minproto=5,maxproto=5,indirect,pipe_ino=4567"));
    assert(devMajor == 0 && devMinor == 32 && kind == pom2::LinuxMountKind::AnyHost);
    assert(parse("90 1 0:91 / /srv/nfs rw - autofs -hosts rw,indirect") &&
           devMinor == 91 && kind == pom2::LinuxMountKind::AnyHost && "another name, no optional field");
    assert(parse("38 37 0:33 / /net/h/export rw,relatime shared:21 - autofs -hosts "
                "rw,fd=7,pgrp=1234,timeout=300,minproto=5,maxproto=5,offset,pipe_ino=4567") &&
           kind == pom2::LinuxMountKind::Other && "an offset mount: the host is chosen");
    assert(parse("33 25 0:31 / /proc/sys/fs/binfmt_misc rw,relatime shared:12 - autofs systemd-1 "
                "rw,fd=29,pgrp=1,timeout=0,minproto=5,maxproto=5,direct,pipe_ino=1234") &&
           kind == pom2::LinuxMountKind::Other && "a direct trigger");
    assert(parse("22 27 0:20 / /proc rw,nosuid,nodev,noexec,relatime shared:13 - proc proc rw") &&
           devMinor == 20 && kind == pom2::LinuxMountKind::Proc);
    assert(parse("29 1 8:1 / / rw,relatime shared:1 - ext4 /dev/sda1 rw") &&
           devMajor == 8 && devMinor == 1 && kind == pom2::LinuxMountKind::Other);
    assert(parse("40 1 0:40 / /x rw - autofs -hosts rw,indirectly") && kind == pom2::LinuxMountKind::Other &&
           "an option is a whole word");
    for (const char* broken : {"", "garbage", "1 2 0:3 / /x rw autofs -hosts rw,indirect",
                               "1 2 x:3 / /x rw - autofs -hosts rw,indirect",
                               "1 2 0:3 / /x rw - autofs -hosts"})
        assert(!parse(broken));
    // A program map is an executable map file (the key is its argument):
    // any host it computes. The same file not executable is a file map.
    // The source is escaped as the kernel writes it ("\040" a space).
    const fs::path maps = dir / "pom2 automaps";
    std::error_code ec;
    fs::remove_all(maps, ec);
    fs::create_directories(maps, ec);
    assert(!ec);
    const fs::path program = maps / "auto.net";
    std::ofstream(program) << "#!/bin/sh\n";
    std::string escaped;
    for (const char c : pom2::utf8(program)) escaped += c == ' ' ? std::string("\\040") : std::string(1, c);
    const std::string line = "50 25 0:50 / /hosts rw - autofs " + escaped + " rw,fd=7,indirect";
    fs::permissions(program, fs::perms::owner_read | fs::perms::owner_write | fs::perms::owner_exec,
                    fs::perm_options::replace, ec);
    assert(!ec);
    assert(parse(line) && kind == pom2::LinuxMountKind::AnyHost);
    fs::permissions(program, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    assert(!ec);
    assert(parse(line) && kind == pom2::LinuxMountKind::Other && "a file map of named entries");
    fs::remove_all(maps, ec);
    // Live, on this machine's own table: a procfs link whose target is
    // absolute ("/proc/self/root", "cwd") is magic — the kernel follows
    // the object it names, in whatever mount namespace, never its text —
    // and is not followed; procfs's plain links ("self", "mounts") are.
    if (fs::exists("/proc/self/mountinfo")) {
        const std::string viaRoot = "/proc/self/root" + pom2::utf8(fs::temp_directory_path());
        assert(pom2::physicallyReachesAutomount(viaRoot + "/x.dsk"));
        assert(pom2::unfollowedHostPathReason(viaRoot + "/x.dsk") == "is missing");
        assert(pom2::physicallyReachesAutomount("/proc/self/cwd/x.dsk"));
        assert(!pom2::physicallyReachesAutomount("/proc/mounts"));
        assert(!pom2::physicallyReachesAutomount("/proc/self/status"));
        assert(!pom2::physicallyReachesAutomount(pom2::utf8(pom2test::tempDir() / "x.dsk")));
    }
    // Which maps answer any name. Bare names are looked up in /etc and are
    // proven against the CI job's real maps (realAutomounter).
    assert(pom2::automountMapTakesAnyName("-hosts"));
    assert(pom2::automountMapTakesAnyName(pom2::utf8(dir / "no-such-map")) && "a map this process cannot read");
    assert(!pom2::automountMapTakesAnyName("ou=auto.home,dc=example,dc=com") && "an LDAP map: entries");
    assert(!pom2::automountMapTakesAnyName("//ldap.example/auto.home"));
    assert(pom2::automountMapTakesAnyName("maps/auto.x") && "a spelling the automounter does not read");
    // FUSE automounters: smbnetfs and afuse mount whatever name is looked up.
    for (const char* type : {"fuse.smbnetfs", "fuse.afuse"})
        assert(parse(std::string("60 1 0:60 / /smb rw - ") + type + " smbnetfs rw,user_id=1000") &&
               kind == pom2::LinuxMountKind::AnyHost);
    assert(parse("61 1 0:61 / /mnt/h rw - fuse.sshfs u@h:/ rw,user_id=1000") && kind == pom2::LinuxMountKind::Other);
#endif
#ifdef _WIN32
    // The working directory's exemption compares the ENTRIES, not names
    // folded: in a folder made case-sensitive (Windows 10 1803+), "PROJ"
    // beside the working directory "proj" is another entry, here a link to
    // a share. Making a folder case-sensitive may need the WSL component:
    // without it this part says so and stops.
    std::error_code ec;
    const fs::path cs = dir / "case-sensitive";
    fs::create_directories(cs, ec);
    struct { ULONG Flags; } sensitive{1};                     // FILE_CS_FLAG_CASE_SENSITIVE_DIR
    const HANDLE h = ::CreateFileW(cs.c_str(), FILE_WRITE_ATTRIBUTES,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    // [B] Microsoft Learn, FILE_INFO_BY_HANDLE_CLASS: FileCaseSensitiveInfo is 23.
    const bool made = h != INVALID_HANDLE_VALUE &&
        ::SetFileInformationByHandle(h, static_cast<FILE_INFO_BY_HANDLE_CLASS>(23), &sensitive, sizeof sensitive);
    if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h);
    fs::create_directories(cs / "proj", ec);
    fs::create_directory_symlink(pom2::fsPath("\\\\pom2-no-host\\share"), cs / "PROJ", ec);
    if (made && !ec) {
        assert(fs::is_directory(cs / "proj") && fs::is_symlink(cs / "PROJ") && "two entries");
        assert(pom2::physicallyReachesAutomount(pom2::utf8(cs / "PROJ" / "x.dsk"), cs / "proj") &&
               "a planted link beside the working directory is not the working directory");
    } else {
        std::puts("  a case-sensitive folder could not be made here: that case did not run");
    }
    fs::remove(cs / "PROJ", ec);
    // In an ordinary folder another spelling of the same entry is that entry.
    const fs::path mine = dir / "mine";
    fs::create_directory_symlink(pom2::fsPath("\\\\pom2-no-host\\share"), mine, ec);
    if (!ec) {
        assert(!pom2::physicallyReachesAutomount(pom2::utf8(mine / "x.dsk"), dir / "MINE"));
        assert(pom2::physicallyReachesAutomount(pom2::utf8(mine / "x.dsk"), dir / "other"));
    }
    fs::remove(mine, ec);
    fs::remove_all(cs, ec);
#endif
}

// Utf8Args gives back the command line it was given (ASCII under ctest).
void arguments(int argc, char** argv)
{
    std::puts("the command line as UTF-8");
    int count = argc;
    char** copy = argv;
    pom2::Utf8Args utf8Args(count, copy);
    assert(count == argc);
    for (int i = 1; i < argc; ++i) assert(std::string(copy[i]) == argv[i]);
    assert(copy[count] == nullptr);
}

void namedProfiles(const fs::path& dir)
{
    const auto root = dir / "test-config";
#ifdef _WIN32
    assert(_wputenv_s(L"POM2_CONFIG_DIR", root.c_str()) == 0);
#else
    assert(setenv("POM2_CONFIG_DIR", root.c_str(), 1) == 0);
#endif
    const auto original = root / "profiles" / "profile-original";
    fs::create_directories(original);
    std::ofstream(original / "state.cfg") << "system_profile=iie\n";
    std::ofstream(original / "imgui.ini") << "[Window][Apple II Screen]\n";
    const auto externalLabel = dir / "external-label.txt";
    std::ofstream(externalLabel) << "Original";
    std::error_code ec;
    fs::create_symlink(externalLabel, original / "name.txt", ec);
    if (!ec) assert(pom2::namedConfigs() == std::vector<std::string>{"original"});

    const auto alias = original.parent_path() / "profile-alias";
    fs::create_directory_symlink(original, alias, ec);
    if (!ec) {
        assert(!pom2::useNamedConfig("alias"));
        std::string error;
        assert(!pom2::deleteNamedConfig("alias", error));
        assert(fs::is_symlink(alias) && fs::is_regular_file(original / "state.cfg"));
    }
}

}  // namespace

int main(int argc, char** argv)
{
    codePage();
    const fs::path dir = pom2test::tempDir() /
        pom2::fsPath("pom2-utf8 " + kE + kU + kO + " " + kZhe + " " + kJa + "-" +
                     std::to_string(POM2_GETPID()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    assert(!ec && fs::is_directory(dir) && "a folder named in four scripts");
    helpers(dir);
    foreignBytes(dir);
    latinCallers(dir);
    environment(dir);
    diskImage(dir);
    session(dir);
    png(dir);
    fence(dir);
    fenceEdges(dir);
    arguments(argc, argv);
    namedProfiles(dir);
    fs::remove_all(dir, ec);
    assert(!fs::exists(dir));
    std::puts("utf8_paths OK");
    return 0;
}

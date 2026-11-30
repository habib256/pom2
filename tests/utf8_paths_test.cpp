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

#include "AiControlServer.h"
#include "AtomicFileReplace.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "PrinterRender.h"
#include "ProgramLoad.h"
#include "SessionFiles.h"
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

}  // namespace

int main(int argc, char** argv)
{
    codePage();
    const fs::path dir = fs::temp_directory_path() /
        pom2::fsPath("pom2-utf8 " + kE + kU + kO + " " + kZhe + " " + kJa + "-" +
                     std::to_string(POM2_GETPID()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    assert(!ec && fs::is_directory(dir) && "a folder named in four scripts");
    helpers(dir);
    environment(dir);
    diskImage(dir);
    session(dir);
    png(dir);
    fence(dir);
    arguments(argc, argv);
    fs::remove_all(dir, ec);
    assert(!fs::exists(dir));
    std::puts("utf8_paths OK");
    return 0;
}

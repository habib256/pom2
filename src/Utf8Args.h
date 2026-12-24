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

// Utf8Args — a program's command line as UTF-8, whatever the Windows code
// page. The first line of every POM2 `main`:
//
//     int main(int argc, char** argv)
//     {
//         pom2::Utf8Args utf8Args(argc, argv);
//
// On Windows a narrow `main` receives its arguments in the process's ANSI
// code page: `--load C:\Users\Jérôme\part5.bin` arrives as `J?r?me` on a
// Japanese system, and as Latin-1 bytes — not UTF-8 — on a Western one.
// POM2.exe's manifest makes that page UTF-8 on Windows 10 1903+, but the
// host tools and pom2_headless carry no manifest and older Windows ignore
// it. So the arguments are re-read from the WIDE command line
// (GetCommandLineW + CommandLineToArgvW) and converted to UTF-8 — the
// encoding every path in POM2 is held in (Utf8Path.h). That split is not
// the C runtime's to the letter: [B] Microsoft Learn, CommandLineToArgvW,
// parses "in a way that is similar to the standard C run-time argv and argc
// values", and names one difference itself — a command line that starts
// with whitespace gives an empty first argument. [B] Microsoft Learn,
// "Parsing C command-line arguments": the C runtime reads a `""` pair inside
// quotes as one escaped quote; the CommandLineToArgvW page has no such rule.
// [F] What CommandLineToArgvW does with it. Settled by a run on Windows.
// The conversion is pom2::utf8, so a lone surrogate in an argument (NTFS
// holds one in a name) comes back as the three bytes fsPath reads back to
// it, not as U+FFFD: [B] Microsoft Learn, WideCharToMultiByte — without
// WC_ERR_INVALID_CHARS it "replaces illegal sequences with U+FFFD", which
// named another file. One mechanism for every executable, manifest or not, MSVC or
// MinGW. On POSIX the arguments already are the bytes the OS gave: nothing
// changes.
#ifndef POM2_UTF8_ARGS_H
#define POM2_UTF8_ARGS_H

#include "Utf8Path.h"

#include <string>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>   // CommandLineToArgvW (shell32, in CMake's default Windows libraries)
#endif

namespace pom2 {

class Utf8Args {
public:
    /// Replaces `argc` / `argv` with UTF-8 copies that live as long as this
    /// object (declare it first in `main`). Leaves them alone on POSIX, or
    /// if Windows cannot split its own command line.
    Utf8Args(int& argc, char**& argv)
    {
#ifdef _WIN32
        int count = 0;
        wchar_t** wide = ::CommandLineToArgvW(::GetCommandLineW(), &count);
        if (!wide) return;
        storage_.reserve(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) storage_.push_back(toUtf8(wide[i]));
        ::LocalFree(wide);
        for (std::string& arg : storage_) pointers_.push_back(arg.data());
        pointers_.push_back(nullptr);
        argc = count;
        argv = pointers_.data();
#else
        (void)argc;
        (void)argv;
#endif
    }
    Utf8Args(const Utf8Args&) = delete;
    Utf8Args& operator=(const Utf8Args&) = delete;

private:
#ifdef _WIN32
    static std::string toUtf8(const wchar_t* wide)
    {
        return pom2::utf8(std::filesystem::path(wide));
    }
#endif
    std::vector<std::string> storage_;
    std::vector<char*> pointers_;
};

}  // namespace pom2

#endif  // POM2_UTF8_ARGS_H

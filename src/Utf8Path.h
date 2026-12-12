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

// Utf8Path — the ONE place a file name crosses between POM2 and the OS.
//
// The rule: inside POM2 a path held as text (std::string, const char*) is
// UTF-8 — on every platform, in every binary. It becomes an OS path only
// here, and an OS path becomes text only here:
//
//   std::filesystem::path p = pom2::fsPath(text);   // text  -> OS
//   std::string text        = pom2::utf8(p);        // OS    -> text
//   std::FILE* f            = pom2::fopenUtf8(text, "rb");
//   std::ifstream in(pom2::fsPath(text), std::ios::binary);
//
// Why it matters only on Windows, and why a manifest is not enough there:
// a narrow `std::filesystem::path(std::string)`, `path::string()`,
// `fopen(const char*)` and `std::ifstream(std::string)` go through the
// process's ANSI code page. POM2.exe declares UTF-8 as that code page in
// its manifest (packaging/windows/POM2.manifest, Windows 10 1903+), but the
// libretro core runs in RetroArch's process with RetroArch's code page,
// and the host tools and test programs carry no manifest at all. Through
// the ANSI page `C:\Users\Jérôme\…` either opens a different name or —
// MSVC's `path::string()` on a character the page cannot hold — throws.
// `u8path` and `u8string` convert UTF-8 <-> UTF-16 explicitly, whatever the
// code page; a `std::filesystem::path` handed to a stream opens through the
// wide API (MSVC, and libstdc++ on MinGW through _wfopen). On POSIX every
// function here is the identity: the bytes reach the OS unchanged.
//
// `tools/check_utf8_paths.sh` keeps new code on this rule (CI, Linux job).
// C++17: `u8path` / `u8string` returning std::string are what C++17 offers
// for this; under C++20 only the two functions below change.
#ifndef POM2_UTF8_PATH_H
#define POM2_UTF8_PATH_H

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#ifdef _WIN32
#include <share.h>    // _SH_DENYNO
#include <stdio.h>    // _wfsopen (MSVC and MinGW)
#endif

namespace pom2 {

namespace utf8detail {

/// The length of the well-formed UTF-8 sequence at `s[i]` (1-4), its code
/// point in `cp`; 0 when the bytes there are not one (an overlong form, a
/// surrogate, past U+10FFFF, a stray continuation byte, a cut sequence).
/// [B] The Unicode Standard 15, § 3.9, Table 3-7 (well-formed byte sequences).
inline std::size_t sequenceAt(std::string_view s, std::size_t i, char32_t& cp)
{
    const unsigned char b0 = static_cast<unsigned char>(s[i]);
    if (b0 < 0x80) { cp = b0; return 1; }
    std::size_t n = 0;
    unsigned char lo = 0x80, hi = 0xBF;
    if (b0 >= 0xC2 && b0 <= 0xDF) { n = 2; cp = b0 & 0x1Fu; }
    else if (b0 >= 0xE0 && b0 <= 0xEF) {
        n = 3; cp = b0 & 0x0Fu;
        if (b0 == 0xE0) lo = 0xA0;
        if (b0 == 0xED) hi = 0x9F;
    } else if (b0 >= 0xF0 && b0 <= 0xF4) {
        n = 4; cp = b0 & 0x07u;
        if (b0 == 0xF0) lo = 0x90;
        if (b0 == 0xF4) hi = 0x8F;
    } else {
        return 0;
    }
    if (s.size() - i < n) return 0;
    for (std::size_t k = 1; k < n; ++k) {
        const unsigned char b = static_cast<unsigned char>(s[i + k]);
        if (b < (k == 1 ? lo : 0x80) || b > (k == 1 ? hi : 0xBF)) return 0;
        cp = (cp << 6) | (b & 0x3Fu);
    }
    return n;
}

/// The character byte `b` (0x80-0xFF) stands for in Windows-1252. [B]
/// Unicode Consortium, MAPPINGS/VENDORS/MICSFT/WINDOWS/CP1252.TXT; its five
/// unassigned bytes (0x81 0x8D 0x8F 0x90 0x9D) are given the C1 control of
/// the same number, as MultiByteToWideChar(1252) gives them.
inline char32_t windows1252(unsigned char b)
{
    static constexpr char16_t k80[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
        0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};
    return b >= 0x80 && b <= 0x9F ? char32_t(k80[b - 0x80]) : char32_t(b);
}

inline void appendUtf8(std::string& out, char32_t cp)
{
    if (cp < 0x80) { out += static_cast<char>(cp); return; }
    if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
    } else {
        if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        }
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    }
    out += static_cast<char>(0x80 | (cp & 0x3F));
}

}  // namespace utf8detail

/// Text another program wrote — a file name in a cc65 .dbg, an ACME report,
/// a .p2map — as UTF-8: unchanged when it already is, otherwise each byte
/// that is not part of a well-formed UTF-8 sequence read as Windows-1252.
/// [F] A guess, and the honest one: those tools copy a name as the C
/// runtime handed it to them, which on Windows is the ANSI code page — 1252
/// on a Western-European or American system ("D\xE9mo.s", "Démo.s"). On
/// another code page (1251, 932…) the name comes out wrong but valid, and
/// the file is simply not found. Settled by: nothing in these formats names
/// their encoding.
inline std::string utf8OrWindows1252(std::string_view bytes)
{
    std::string out;
    out.reserve(bytes.size());
    for (std::size_t i = 0; i < bytes.size();) {
        char32_t cp = 0;
        const std::size_t n = utf8detail::sequenceAt(bytes, i, cp);
        if (n) { out.append(bytes.substr(i, n)); i += n; continue; }
        utf8detail::appendUtf8(out, utf8detail::windows1252(static_cast<unsigned char>(bytes[i])));
        ++i;
    }
    return out;
}

/// UTF-8 text -> an OS path (UTF-16 on Windows). Identity on POSIX.
///
/// Never throws, whatever the text: `std::filesystem::u8path` throws on
/// bytes that are not UTF-8 on Windows (MSVC and libstdc++ both), and a
/// file name read from another program's file reached it from the UI
/// thread, with nothing to catch it. On Windows a byte that is no part of a
/// well-formed sequence is read as Windows-1252 (utf8OrWindows1252's
/// guess), and a surrogate spelt as three bytes (ED A0-BF xx, what utf8()
/// writes for a lone surrogate of a Windows name) is that surrogate again,
/// so utf8() and fsPath() round-trip every name the system can hold.
inline std::filesystem::path fsPath(std::string_view utf8)
{
#ifdef _WIN32
    std::wstring wide;
    wide.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size();) {
        const unsigned char b = static_cast<unsigned char>(utf8[i]);
        char32_t cp = 0;
        std::size_t n = utf8detail::sequenceAt(utf8, i, cp);
        if (!n && b == 0xED && utf8.size() - i >= 3) {
            const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
            if (b1 >= 0xA0 && b1 <= 0xBF && b2 >= 0x80 && b2 <= 0xBF) {
                n = 3;
                cp = 0xD000u | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
            }
        }
        if (!n) { n = 1; cp = utf8detail::windows1252(b); }
        if (cp >= 0x10000) {
            wide += static_cast<wchar_t>(0xD800 + ((cp - 0x10000) >> 10));
            wide += static_cast<wchar_t>(0xDC00 + ((cp - 0x10000) & 0x3FF));
        } else {
            wide += static_cast<wchar_t>(cp);
        }
        i += n;
    }
    return std::filesystem::path(std::move(wide));
#else
    return std::filesystem::u8path(utf8.begin(), utf8.end());
#endif
}

/// An OS path -> UTF-8 text, never through the ANSI code page (and so
/// never the exception MSVC's `path::string()` throws on a character the
/// page cannot hold). Identity on POSIX. Never throws either: a lone
/// surrogate in a Windows name (NTFS allows one) is written as its three
/// bytes, which fsPath() reads back — such text fails wellFormedUtf8, so a
/// session does not record it.
inline std::string utf8(const std::filesystem::path& path)
{
#ifdef _WIN32
    const std::wstring& wide = path.native();
    std::string out;
    out.reserve(wide.size());
    for (std::size_t i = 0; i < wide.size(); ++i) {
        char32_t cp = static_cast<char16_t>(wide[i]);
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < wide.size()) {
            const char32_t low = static_cast<char16_t>(wide[i + 1]);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                ++i;
            }
        }
        utf8detail::appendUtf8(out, cp);
    }
    return out;
#else
    return path.u8string();
#endif
}

/// `fopen` on a UTF-8 name. `mode` is the usual ASCII mode string.
inline std::FILE* fopenUtf8(std::string_view utf8Path, const char* mode)
{
#ifdef _WIN32
    // _wfsopen + _SH_DENYNO is what fopen itself does (sharing allowed);
    // _wfopen_s would lock the file against every other open.
    std::wstring wideMode;
    for (const char* m = mode; *m; ++m) wideMode.push_back(static_cast<wchar_t>(*m));
    return ::_wfsopen(fsPath(utf8Path).c_str(), wideMode.c_str(), _SH_DENYNO);
#else
    return std::fopen(std::string(utf8Path).c_str(), mode);
#endif
}

/// An environment variable that names a path (%LOCALAPPDATA%, $HOME,
/// POM2_TRACE_PC…). Windows: read from the WIDE environment — the narrow
/// getenv hands back the ANSI code page's spelling, `?` for a character it
/// lacks. Empty when unset or empty.
inline std::filesystem::path envPath(const char* name)
{
#ifdef _WIN32
    std::wstring wideName;
    for (const char* c = name; *c; ++c)
        wideName.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*c)));
#  ifdef _MSC_VER
#    pragma warning(push)
#    pragma warning(disable : 4996)   // _wgetenv: the value is copied at once
#  endif
    const wchar_t* value = ::_wgetenv(wideName.c_str());
#  ifdef _MSC_VER
#    pragma warning(pop)
#  endif
    return value && *value ? std::filesystem::path(value) : std::filesystem::path();
#else
    const char* value = std::getenv(name);
    return value && *value ? std::filesystem::path(value) : std::filesystem::path();
#endif
}

/// The same variable as UTF-8 text; empty when unset.
inline std::string envUtf8(const char* name)
{
    return utf8(envPath(name));
}

/// A stem with room after it for `.guest-<date>`, a number and an extension in
/// the 255 bytes a file name may have: cut between two characters.
inline std::string stemWithRoom(const std::string& stem)
{
    if (stem.size() <= 180) return stem;
    std::size_t n = 180;
    while (n > 0 && (static_cast<unsigned char>(stem[n]) & 0xC0) == 0x80) --n;
    return stem.substr(0, n);
}

}  // namespace pom2

#endif  // POM2_UTF8_PATH_H

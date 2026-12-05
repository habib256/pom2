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

// FontLibrary.cpp — see FontLibrary.h.

#include "FontLibrary.h"

#include "Utf8Path.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace hgrpaint {
namespace {

std::string lower(std::string s)
{
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

// The extension of a file name, lower case, with its dot ("" when none).
std::string extensionOf(const std::string& name)
{
    const std::size_t slash = name.find_last_of("/\\");
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
    return lower(name.substr(dot));
}

std::string fileNameOf(const std::string& path)
{
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string join(const std::string& base, const char* rest, char sep)
{
    if (base.empty()) return {};
    std::string out = base;
    if (out.back() != '/' && out.back() != '\\') out += sep;
    for (const char* p = rest; *p; ++p) out += (*p == '/') ? sep : *p;
    return out;
}

// Directory entries looked at, all folders together: a bound on the work
// whatever the folders hold.
constexpr std::size_t kMaxVisited = 40000;

} // namespace

bool isFontFileName(const std::string& name)
{
    const std::string e = extensionOf(name);
    return e == ".ttf" || e == ".ttc" || e == ".otf" || e == ".bdf";
}

bool isFontPictureName(const std::string& name)
{
    const std::string e = extensionOf(name);
    return e == ".png" || e == ".bmp" || e == ".gif";
}

std::string formatFontSettings(const FontSettings& f)
{
    if (f.source == FontSource::Builtin) return {};
    if (f.source == FontSource::File && f.path.empty()) return {};
    std::ostringstream o;
    o << "v2 " << static_cast<int>(f.source) << ' ' << f.px << ' ' << f.threshold << ' '
      << f.sheet.cellW << ' ' << f.sheet.cellH << ' ' << f.sheet.firstCode << ' '
      << (f.sheet.invert ? 1 : 0) << ' ' << (f.sheet.proportional ? 1 : 0) << ' '
      << static_cast<int>(f.sheet.codePage) << ' '
      << (f.source == FontSource::File ? f.path : std::string());
    return o.str();
}

bool parseFontSettings(const std::string& s, FontSettings& out)
{
    std::istringstream in(s);
    FontSettings f;
    int invert = 0, proportional = 0;
    std::string path;
    const auto rest = [&]() {
        // " path" to the end of the string; nothing at all is an empty path.
        const int c = in.get();
        if (c == std::char_traits<char>::eof()) return true;
        if (c != ' ') return false;
        std::getline(in, path);
        return true;
    };
    if (s.compare(0, 3, "v2 ") == 0) {
        std::string tag;
        int source = 0, codePage = 0;
        if (!(in >> tag >> source >> f.px >> f.threshold >> f.sheet.cellW >> f.sheet.cellH >>
              f.sheet.firstCode >> invert >> proportional >> codePage) || !rest())
            return false;
        if (source < 0 || source > 2 || codePage < 0 || codePage > 1) return false;
        f.source = static_cast<FontSource>(source);
        f.sheet.codePage = static_cast<SheetCodePage>(codePage);
        if (f.source == FontSource::File && path.empty()) return false;
        if (f.source == FontSource::File) f.path = path;
    } else {
        // 2026-12-03: "px threshold cellW cellH first invert proportional
        // builtin path". `builtin` = the 8x8 chosen with this file loaded:
        // the path is kept so the caller can list it among the recent fonts.
        int builtin = 1;
        if (!(in >> f.px >> f.threshold >> f.sheet.cellW >> f.sheet.cellH >> f.sheet.firstCode >>
              invert >> proportional >> builtin) || !rest() || path.empty())
            return false;
        f.source = builtin ? FontSource::Builtin : FontSource::File;
        f.sheet.codePage = SheetCodePage::Latin1;   // what those sheets were read as
        f.path = path;
    }
    f.sheet.invert = invert != 0;
    f.sheet.proportional = proportional != 0;
    f.px = std::clamp(f.px, PaintFont::kMinPx, PaintFont::kMaxPx);
    f.threshold = std::clamp(f.threshold, 1, PaintFont::kCoverage);
    f.sheet.cellW = std::clamp(f.sheet.cellW, 1, 128);
    f.sheet.cellH = std::clamp(f.sheet.cellH, 1, 128);
    f.sheet.firstCode = std::clamp(f.sheet.firstCode, 0, 255);
    out = std::move(f);
    return true;
}

void pushRecentFont(std::vector<FontSettings>& list, const FontSettings& f)
{
    if (f.source != FontSource::File || f.path.empty()) return;
    dropRecentFont(list, f.path);
    list.insert(list.begin(), f);
    if (list.size() > kMaxRecentFonts) list.resize(kMaxRecentFonts);
}

void dropRecentFont(std::vector<FontSettings>& list, const std::string& path)
{
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const FontSettings& e) { return e.path == path; }),
               list.end());
}

std::string formatRecentFonts(const std::vector<FontSettings>& list)
{
    std::string out;
    for (const FontSettings& f : list) {
        const std::string line = formatFontSettings(f);
        if (line.empty()) continue;
        if (!out.empty()) out += '\n';
        out += line;
    }
    return out;
}

std::vector<FontSettings> parseRecentFonts(const std::string& s)
{
    std::vector<FontSettings> out;
    std::istringstream in(s);
    std::string line;
    while (std::getline(in, line) && out.size() < kMaxRecentFonts) {
        FontSettings f;
        if (!parseFontSettings(line, f) || f.source != FontSource::File) continue;
        if (std::any_of(out.begin(), out.end(),
                        [&](const FontSettings& e) { return e.path == f.path; }))
            continue;
        out.push_back(std::move(f));
    }
    return out;
}

std::vector<FontFolder> fontFolderCandidates(FontPlatform platform, const std::string& home,
                                             const std::string& localAppData,
                                             const std::string& winDir)
{
    std::vector<FontFolder> out;
    const auto add = [&](std::string path, bool user, bool recursive) {
        if (!path.empty()) out.push_back({std::move(path), user, recursive});
    };
    switch (platform) {
    case FontPlatform::MacOS:
        add(join(home, "Library/Fonts", '/'), true, false);
        add("/Library/Fonts", false, false);
        add("/System/Library/Fonts", false, false);
        add("/System/Library/Fonts/Supplemental", false, false);
        break;
    case FontPlatform::Windows:
        add(join(localAppData, "Microsoft/Windows/Fonts", '\\'), true, false);
        add(join(winDir, "Fonts", '\\'), false, false);
        break;
    case FontPlatform::Linux:
        add(join(home, ".local/share/fonts", '/'), true, true);
        add(join(home, ".fonts", '/'), true, true);
        add("/usr/local/share/fonts", false, true);
        add("/usr/share/fonts", false, true);
        break;
    case FontPlatform::None:
        break;
    }
    return out;
}

FontPlatform hostFontPlatform()
{
#if defined(__EMSCRIPTEN__)
    return FontPlatform::None;
#elif defined(_WIN32)
    return FontPlatform::Windows;
#elif defined(__APPLE__)
    return FontPlatform::MacOS;
#else
    return FontPlatform::Linux;
#endif
}

std::vector<FontFolder> hostFontFolders()
{
    const FontPlatform p = hostFontPlatform();
    if (p == FontPlatform::None) return {};
#if defined(_WIN32)
    const std::string home = pom2::utf8(pom2::envPath("USERPROFILE"));
#else
    const std::string home = pom2::utf8(pom2::envPath("HOME"));
#endif
    return fontFolderCandidates(p, home, pom2::utf8(pom2::envPath("LOCALAPPDATA")),
                                pom2::utf8(pom2::envPath("WINDIR")));
}

std::string fontDisplayName(const std::string& fileName)
{
    std::string name = fileNameOf(fileName);
    const std::size_t dot = name.rfind('.');
    if (dot != std::string::npos && dot > 0) name.erase(dot);
    for (char& c : name) if (c == '-' || c == '_') c = ' ';
    return name;
}

bool fontNameMatches(const std::string& display, const std::string& query)
{
    const std::string hay = lower(display);
    std::istringstream words(lower(query));
    std::string w;
    while (words >> w)
        if (hay.find(w) == std::string::npos) return false;
    return true;
}

void sortFontEntries(std::vector<FontFileEntry>& entries)
{
    std::unordered_set<std::string> seen;
    std::vector<FontFileEntry> kept;
    kept.reserve(entries.size());
    for (FontFileEntry& e : entries)
        if (seen.insert(lower(fileNameOf(e.path))).second) kept.push_back(std::move(e));
    std::stable_sort(kept.begin(), kept.end(), [](const FontFileEntry& a, const FontFileEntry& b) {
        const std::string la = lower(a.display), lb = lower(b.display);
        return la != lb ? la < lb : a.path < b.path;
    });
    entries = std::move(kept);
}

std::vector<int> filterFontEntries(const std::vector<FontFileEntry>& entries,
                                   const std::string& query)
{
    std::vector<int> out;
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (fontNameMatches(entries[i].display, query)) out.push_back(static_cast<int>(i));
    return out;
}

std::vector<FontFileEntry> scanFontFolders(const std::vector<FontFolder>& folders, bool* truncated)
{
    namespace fs = std::filesystem;
    std::vector<FontFileEntry> out;
    std::size_t visited = 0;
    bool full = false;
    for (const FontFolder& folder : folders) {
        std::vector<std::pair<fs::path, int>> todo{{pom2::fsPath(folder.path), 0}};
        while (!todo.empty() && !full) {
            const auto [dir, depth] = todo.back();
            todo.pop_back();
            std::error_code ec;
            fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
            if (ec) continue;
            for (; it != fs::directory_iterator(); it.increment(ec)) {
                if (ec) break;
                if (++visited > kMaxVisited || out.size() >= kMaxFontEntries) { full = true; break; }
                const fs::directory_entry& e = *it;
                std::error_code ec2;
                if (e.is_symlink(ec2)) {
                    // A link to a font file is a font; a link to a folder
                    // is never followed (a loop would never end).
                    if (e.is_directory(ec2)) continue;
                } else if (e.is_directory(ec2)) {
                    if (folder.recursive && depth < kMaxFontDepth) todo.emplace_back(e.path(), depth + 1);
                    continue;
                }
                const std::string name = pom2::utf8(e.path().filename());
                if (!isFontFileName(name) || !e.is_regular_file(ec2)) continue;
                out.push_back({pom2::utf8(e.path()), fontDisplayName(name), folder.user});
            }
        }
        if (full) break;
    }
    if (truncated) *truncated = full;
    sortFontEntries(out);
    return out;
}

FontOutline peekFontOutline(const std::string& path)
{
    std::ifstream in(pom2::fsPath(path), std::ios::binary);
    unsigned char head[16] = {};
    if (!in.read(reinterpret_cast<char*>(head), sizeof head)) {
        // A file shorter than a header: whatever it is, it is not CFF.
        return in.gcount() > 0 ? FontOutline::TrueType : FontOutline::Unknown;
    }
    if (std::memcmp(head, "OTTO", 4) == 0) return FontOutline::PostScript;
    if (std::memcmp(head, "ttcf", 4) == 0) {
        // The first font of a collection, as TrueTypeFace reads it.
        const std::uint32_t off = (std::uint32_t{head[12]} << 24) | (std::uint32_t{head[13]} << 16) |
                                  (std::uint32_t{head[14]} << 8) | std::uint32_t{head[15]};
        unsigned char tag[4] = {};
        in.seekg(static_cast<std::streamoff>(off));
        if (!in.read(reinterpret_cast<char*>(tag), sizeof tag)) return FontOutline::Unknown;
        if (std::memcmp(tag, "OTTO", 4) == 0) return FontOutline::PostScript;
    }
    return FontOutline::TrueType;
}

} // namespace hgrpaint

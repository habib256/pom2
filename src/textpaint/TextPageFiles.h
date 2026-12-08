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

// TextPageFiles.h — the Text editor's file NAMES, as pure string functions
// (no file system, no ImGui), so text_art can pin them:
//
//   * a page is saved as NAME#06AAAA ("#TTAAAA", HostFileTag.h's convention:
//     type $06 BIN, aux = the page's load address), re-tagged with the
//     CURRENT page's address whatever name it was loaded under;
//   * an 80-column page is TWO 1 KB files, NAME#06AAAA (main, the odd
//     columns) and NAME.AUX#06AAAA (aux, the even columns);
//   * a LOAD of either half reads the other one BESIDE it — the same name
//     and the same tag as the file picked, not the current page's tag: a
//     pair saved from page 1 loads into page 2 too, and never pulls in the
//     page-2 pair of the same stem instead (bug hunt round 6).
//
// The caller joins the names to the picked file's folder.

#ifndef TEXTPAINT_TEXT_PAGE_FILES_H
#define TEXTPAINT_TEXT_PAGE_FILES_H

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>

namespace textpaint {
namespace files {

inline constexpr const char* kAuxSuffix = ".AUX";

/// "#06AAAA" for a page at `base`.
inline std::string pageTag(uint16_t base)
{
    char t[8];
    std::snprintf(t, sizeof t, "#06%04X", base);
    return t;
}

/// Length of a "#TTAAAA" tag at the end of `name` ('#' and six hex digits), or 0.
inline std::size_t tagLength(const std::string& name)
{
    if (name.size() < 7 || name[name.size() - 7] != '#') return 0;
    return std::all_of(name.end() - 6, name.end(),
                       [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; })
               ? 7 : 0;
}

/// The name without its "#TTAAAA" tag.
inline std::string untagged(std::string name)
{
    name.resize(name.size() - tagLength(name));
    return name;
}

/// Whether a stem ends in ".AUX" (any case).
inline bool endsWithAux(const std::string& stem)
{
    return stem.size() >= 4 && std::equal(stem.end() - 4, stem.end(), kAuxSuffix,
                                          [](char a, char b) {
                                              return std::toupper(static_cast<unsigned char>(a)) == b;
                                          });
}

struct PagePair { std::string main, aux; };

/// The two halves a SAVE writes for the name typed: its stem (the tag and a
/// trailing ".AUX" suffixes dropped) under the page's own tag.
inline PagePair savePair(const std::string& name, uint16_t base)
{
    std::string stem = untagged(name);
    while (endsWithAux(stem)) stem.resize(stem.size() - 4);
    const std::string tag = pageTag(base);
    return { stem + tag, stem + kAuxSuffix + tag };
}

/// The two halves a LOAD reads for the file picked: the picked one, and the
/// other one beside it under the SAME tag (or none, if it has none).
inline PagePair loadPair(const std::string& name)
{
    const std::size_t t = tagLength(name);
    const std::string tag = name.substr(name.size() - t);
    std::string stem = name.substr(0, name.size() - t);
    if (endsWithAux(stem)) {
        stem.resize(stem.size() - 4);
        return { stem + tag, name };
    }
    return { name, stem + kAuxSuffix + tag };
}

/// Keep an exact sibling when present, otherwise try case variants of the
/// AUX suffix only. The stem and tag must still match the selected main file.
template<class Exists>
std::string findAuxSibling(const std::string& canonical, Exists exists)
{
    if (exists(canonical)) return canonical;
    const std::size_t end = canonical.size() - tagLength(canonical);
    if (end < 4 || canonical.compare(end - 4, 4, kAuxSuffix) != 0) return canonical;
    std::string match;
    for (unsigned mask = 1; mask < 8; ++mask) {
        std::string candidate = canonical;
        for (unsigned i = 0; i < 3; ++i)
            if (mask & (1u << i)) candidate[end - 3 + i] = "aux"[i];
        if (!exists(candidate)) continue;
        if (!match.empty()) return canonical; // ambiguous on a case-sensitive filesystem
        match = std::move(candidate);
    }
    return match.empty() ? canonical : match;
}

} // namespace files
} // namespace textpaint

#endif // TEXTPAINT_TEXT_PAGE_FILES_H

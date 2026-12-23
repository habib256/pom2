// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
//
// The line endings of a host text file edited in the F4 editor. The editor
// works on LF alone; a save used to write that LF whatever the file had.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace pom2::commander {

struct TextLines {
    std::vector<std::string> text;      // always one more than `ending`
    std::vector<std::string> ending;    // "\n", "\r\n" or "\r", line by line
};

inline TextLines splitLines(const char* data, std::size_t size)
{
    TextLines out;
    out.text.emplace_back();
    for (std::size_t i = 0; i < size; ++i) {
        const char c = data[i];
        if (c != '\r' && c != '\n') { out.text.back() += c; continue; }
        const bool pair = c == '\r' && i + 1 < size && data[i + 1] == '\n';
        out.ending.emplace_back(pair ? "\r\n" : std::string(1, c));
        i += pair;
        out.text.emplace_back();
    }
    return out;
}

/// The ending most lines have, the earliest of equals; LF without any.
inline std::string mainEnding(const TextLines& lines)
{
    std::map<std::string, std::size_t> count;
    for (const auto& e : lines.ending) ++count[e];
    std::string best = "\n";
    std::size_t most = 0;
    for (const auto& e : lines.ending)
        if (count[e] > most) { most = count[e]; best = e; }
    return best;
}

/// The edited text with the original file's endings. The lines above the
/// first change and below the last one keep their own, so a file with mixed
/// endings changes only where it was edited; the lines between take the
/// file's main ending.
inline std::vector<uint8_t> restoreLineEndings(const std::vector<uint8_t>& original, const std::string& edited)
{
    const auto was = splitLines(reinterpret_cast<const char*>(original.data()), original.size());
    const auto now = splitLines(edited.data(), edited.size());
    const std::size_t n = was.ending.size(), m = now.ending.size(), common = std::min(n, m);
    std::size_t head = 0, tail = 0;
    while (head < common && was.text[head] == now.text[head]) ++head;
    if (was.text[n] == now.text[m])
        while (tail < common - head && was.text[n - 1 - tail] == now.text[m - 1 - tail]) ++tail;
    const auto main = mainEnding(was);
    std::vector<uint8_t> out;
    out.reserve(original.size() + edited.size());
    for (std::size_t i = 0; i <= m; ++i) {
        out.insert(out.end(), now.text[i].begin(), now.text[i].end());
        if (i == m) break;
        const auto& end = i < head ? was.ending[i] : i >= m - tail ? was.ending[i + n - m] : main;
        out.insert(out.end(), end.begin(), end.end());
    }
    return out;
}
} // namespace pom2::commander

// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
//
// Every ImGui Slider* / Drag* call of the creative tools and the Disk
// Commander passes ImGuiSliderFlags_AlwaysClamp — a source scan.
//
// Without it the bounds hold for the mouse only: Ctrl+click opens a text
// field and any number typed there is stored. The Disk Commander's Frame
// slider then read past the end of an animation, and the SFX editor's cast
// to a byte turned 256 into 0 (2026-12-23).
//
// The whole call is read, over as many lines as it takes, with comments left
// out; the self-check feeds the scanner calls that lack the flag.

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifndef POM2_SOURCE_DIR
#define POM2_SOURCE_DIR .   // bare, as CMake passes it: POM2_STR adds the quotes
#endif
#define POM2_STR2(x) #x
#define POM2_STR(x) POM2_STR2(x)

namespace {
namespace fs = std::filesystem;

struct Scan {
    int calls = 0;
    std::vector<int> bad;   // line numbers
};

// Comments and the inside of literals become spaces; newlines stay.
std::string codeOnly(const std::string& s)
{
    std::string out = s;
    for (std::size_t i = 0; i < s.size();) {
        std::size_t end = i;
        if (s.compare(i, 2, "//") == 0) {
            end = std::min(s.find('\n', i), s.size());
        } else if (s.compare(i, 2, "/*") == 0) {
            const auto close = s.find("*/", i + 2);
            end = close == std::string::npos ? s.size() : close + 2;
        } else if (s[i] == '"' || (s[i] == '\'' && (i == 0 || !std::isalnum(static_cast<unsigned char>(s[i - 1]))))) {
            end = i + 1;
            while (end < s.size() && s[end] != s[i] && s[end] != '\n') end += s[end] == '\\' ? 2 : 1;
            end = std::min(end + 1, s.size());
            if (s[end - 1] == '\n') --end;
        }
        if (end == i) { ++i; continue; }
        for (; i < end; ++i) if (out[i] != '\n') out[i] = ' ';
    }
    return out;
}

Scan scan(const std::string& source)
{
    Scan result;
    const auto code = codeOnly(source);
    const std::string prefix = "ImGui::";
    for (std::size_t at = code.find(prefix); at != std::string::npos; at = code.find(prefix, at + 1)) {
        std::size_t name = at + prefix.size();
        if (code[name] == 'V') ++name;                       // VSliderInt…
        const bool slider = code.compare(name, 6, "Slider") == 0;
        if (!slider && code.compare(name, 4, "Drag") != 0) continue;
        name += slider ? 6 : 4;
        // DragDrop… and SliderBehavior take no such flag.
        if (code.compare(name, 3, "Int") && code.compare(name, 5, "Float") &&
            code.compare(name, 6, "Scalar") && code.compare(name, 5, "Angle")) continue;
        std::size_t open = name;
        while (open < code.size() && std::isalnum(static_cast<unsigned char>(code[open]))) ++open;
        while (open < code.size() && std::isspace(static_cast<unsigned char>(code[open]))) ++open;
        if (open >= code.size() || code[open] != '(') continue;
        int depth = 0;
        std::size_t end = open;
        do {
            if (code[end] == '(') ++depth;
            if (code[end] == ')') --depth;
        } while (++end < code.size() && depth);
        ++result.calls;
        if (code.substr(open, end - open).find("ImGuiSliderFlags_AlwaysClamp") == std::string::npos)
            result.bad.push_back(1 + int(std::count(code.begin(), code.begin() + std::ptrdiff_t(at), '\n')));
    }
    return result;
}

bool selfCheck()
{
    const auto good = scan(R"x(ImGui::SliderInt("a )",
        &v, f(1), 7, "%d", // it's (
        ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetDragDropPayload("x", 0, 0); ImGui::BeginDragDropTarget();)x");
    const auto bad = scan("ImGui::SliderInt(\"a\", &v, 0,\n 7); g(ImGuiSliderFlags_AlwaysClamp);\n"
                          "ImGui::DragFloat2(\"ImGuiSliderFlags_AlwaysClamp\", v); // ImGuiSliderFlags_AlwaysClamp\n"
                          "ImGui::VSliderFloat (\"b\", s, &v, 0, 1);\n");
    return good.calls == 1 && good.bad.empty() && bad.calls == 3 && bad.bad == std::vector<int>{1, 3, 4};
}
}   // namespace

int main()
{
    if (!selfCheck()) {
        std::fprintf(stderr, "slider_clamp: the scanner misses a call without the flag\n");
        return 1;
    }
    const fs::path src = fs::path(POM2_STR(POM2_SOURCE_DIR)) / "src";
    int calls = 0, bad = 0;
    for (const char* module : {"diskcommander", "hgrpaint", "hgrsprite", "sfxbeep", "textpaint",
                               "aykeys", "commandpalette"}) {
        if (!fs::is_directory(src / module)) {
            std::fprintf(stderr, "slider_clamp: no directory src/%s\n", module);
            return 1;
        }
        for (const auto& entry : fs::recursive_directory_iterator(src / module)) {
            const auto ext = entry.path().extension();
            if (!entry.is_regular_file() || (ext != ".cpp" && ext != ".h")) continue;
            std::ifstream in(entry.path(), std::ios::binary);
            const std::string text{std::istreambuf_iterator<char>(in), {}};
            const auto found = scan(text);
            calls += found.calls;
            for (int line : found.bad) {
                ++bad;
                std::fprintf(stderr, "src/%s/%s:%d: a slider without ImGuiSliderFlags_AlwaysClamp\n",
                             module, entry.path().filename().string().c_str(), line);
            }
        }
    }
    if (calls < 20) {
        std::fprintf(stderr, "slider_clamp: only %d calls found, the scan is blind\n", calls);
        return 1;
    }
    std::printf("slider_clamp: %d calls, %d without the clamp\n", calls, bad);
    return bad ? 1 : 0;
}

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

// Pom1 Apple 1 Emulator
// Copyright (C) 2000-2026 Verhille Arnaud
//
// HGR sprite ↔ ca65 assembly — see HgrSpriteAsmExport.h. Mirror of
// tmssprite/TmsSpriteAsmExport.cpp; keep the two parsers byte-identical.

#include "HgrSpriteAsmExport.h"

#include <cctype>
#include <charconv>
#include <cstdio>
#include <sstream>
#include <string_view>

namespace {

std::string_view trim(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}

// A malformed operand invalidates the block. Dropping it would shift the
// remaining pixels into different columns or rows.
bool parseByteLine(std::string_view operands, std::vector<uint8_t>& out)
{
    for (;;) {
        const auto comma = operands.find(',');
        auto token = trim(operands.substr(0, comma));
        if (token.empty()) return false;
        const bool hex = token.front() == '$';
        if (hex) token.remove_prefix(1);
        const auto end = token.data() + token.size();
        unsigned value = 0;
        const auto parsed = std::from_chars(token.data(), end, value, hex ? 16 : 10);
        if (parsed.ec != std::errc{} || parsed.ptr != end || value > 0xFF) return false;
        out.push_back(static_cast<uint8_t>(value));
        if (comma == std::string_view::npos) return true;
        operands.remove_prefix(comma + 1);
    }
}

bool isLabel(std::string_view label)
{
    if (label.empty() || !(std::isalpha(static_cast<unsigned char>(label.front())) || label.front() == '_'))
        return false;
    for (const char c : label) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    }
    return true;
}

} // namespace

namespace hgrsprite {

SpritePhase shiftSprite(const std::vector<uint8_t>& src, int width, int rows,
                        int phase, int phases, bool opaque)
{
    if (width < 1 || width > 80 || rows < 1 || rows > 384 ||
        src.size() != size_t(width)*rows || (phases != 1 && phases != 7 && phases != 14) ||
        phase < 0 || phase >= phases || (phases == 14 && width % 2)) return {};
    const int stride = width + (phases > 1);
    SpritePhase out;
    out.pixels.assign(size_t(stride)*rows, 0);
    out.mask.assign(out.pixels.size(), 0xff);
    for (int y = 0; y < rows; ++y) {
        for (int x = 0; x < width*7; ++x) {
            const uint8_t byte = src[y*width + x/7];
            const bool lit = (byte & (1 << (x%7))) != 0;
            if (!lit && !opaque) continue;
            // Each doubled source cell is a pair. Exchange its two dots
            // when the global origin is odd so each hue keeps its parity.
            const int dest = (x ^ (phases == 14 ? phase & 1 : 0)) + phase%7;
            const size_t i = size_t(y)*stride + dest/7;
            const int bit = 1 << (dest%7);
            out.mask[i] &= uint8_t(~bit);
            if (lit) {
                out.mask[i] &= 0x7f;
                out.pixels[i] |= uint8_t(bit | (byte & 0x80));
            }
        }
    }
    return out;
}

std::string sanitizeAsmName(const std::string& raw)
{
    std::string out;
    for (char ch : raw) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
        else if (!out.empty() && out.back() != '_') out += '_';   // collapse runs
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty()) return "sprite";
    if (std::isdigit(static_cast<unsigned char>(out[0]))) out.insert(out.begin(), '_');
    return out;
}

std::string formatSpriteAsm(const std::string& name, int wBytes, int hRows,
                            const uint8_t* bytes, const std::string& note)
{
    char buf[32];
    std::string out;
    out += "; Exported by the POM1 HGR Sprite editor. GEN2 HGR format:\n";
    out += "; " + std::to_string(hRows) + " rows x " + std::to_string(wBytes) +
           " bytes/row, bit 0 = leftmost pixel within byte.\n";
    if (!note.empty()) out += "; " + note + "\n";
    out += "; slot 01/01 -- " + name + "\n";
    out += name + "_pat:\n";
    for (int r = 0; r < hRows; ++r) {
        out += "        .byte ";
        for (int b = 0; b < wBytes; ++b) {
            std::snprintf(buf, sizeof(buf), "$%02X%s", bytes[r * wBytes + b],
                          (b + 1 < wBytes) ? ", " : "");
            out += buf;
        }
        std::snprintf(buf, sizeof(buf), "   ; row %02d\n", r);
        out += buf;
    }
    return out;
}

std::vector<AsmSprite> parseSpritesAsm(const std::string& text, size_t minBytes)
{
    std::vector<AsmSprite> out;
    AsmSprite cur;
    bool haveCur = false;
    std::string pendingName;        // from the most recent "; slot ... -- name" comment
    auto flush = [&]() {
        if (haveCur && cur.bytes.size() >= minBytes) {
            cur.bytes.resize(minBytes);
            out.push_back(std::move(cur));
        }
        cur = AsmSprite{};
        haveCur = false;
    };
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const auto t = trim(line);
        if (t.empty()) continue;
        if (t[0] == ';') {                                  // comment: catch slot name
            const size_t dash = t.find("--");
            if (t.find("slot") != std::string_view::npos && dash != std::string_view::npos) {
                const auto name = t.substr(dash + 2);
                pendingName = trim(name.substr(0, name.find('('))); // drop trailing "(renamed …)"
            }
            continue;
        }
        // Strip any inline comment before inspecting the code.
        auto code = trim(t.substr(0, t.find(';')));
        const auto colon = code.find(':');
        auto label = code.substr(0, colon);
        if (colon != std::string_view::npos && isLabel(label)) {
            flush();
            if (!pendingName.empty()) { cur.name = pendingName; pendingName.clear(); }
            else {
                if (label.size() > 4 && label.compare(label.size() - 4, 4, "_pat") == 0)
                    label.remove_suffix(4);
                cur.name = label;
            }
            haveCur = true;
            code = trim(code.substr(colon + 1));
        }
        const auto directiveEnd = code.find_first_of(" \t");
        if (haveCur && code.substr(0, directiveEnd) == ".byte" &&
            !parseByteLine(code.substr(5), cur.bytes))
            haveCur = false;
    }
    flush();
    return out;
}

} // namespace hgrsprite

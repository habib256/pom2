// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "ExtendedPreview.h"
#include "Cp437.h"
#include "ChatMauvePalette.h"
#include <algorithm>
#include <cstdio>
#include <iterator>
#include <optional>
#include <utility>

namespace pom2
{
namespace
{
using Bytes = std::vector<uint8_t>;
void utf8(std::string& s, unsigned cp)
{
    if (cp <= 127)
        s += char(cp);
    else if (cp < 2048) {
        s += char(0xc0 | (cp >> 6));
        s += char(0x80 | (cp & 63));
    } else {
        s += char(0xe0 | (cp >> 12));
        s += char(0x80 | ((cp >> 6) & 63));
        s += char(0x80 | (cp & 63));
    }
}
// Validate each character starting in the preview, including its continuation
// bytes beyond the display limit. Return the number of whole bytes to show.
std::optional<size_t> utf8PreviewLength(const Bytes& b, size_t limit)
{
    for (size_t i = 0; i < limit;) {
        const size_t start = i;
        unsigned c = b[i++];
        if (c < 128)
            continue;
        unsigned rest = c >= 0xc2 && c <= 0xdf   ? 1
                        : c >= 0xe0 && c <= 0xef ? 2
                        : c >= 0xf0 && c <= 0xf4 ? 3
                                                 : 0;
        if (!rest || rest > b.size() - i)
            return std::nullopt;
        unsigned cp = c & ((1u << (6 - rest)) - 1);
        for (unsigned j = 0; j < rest; ++j) {
            if ((b[i] & 192) != 128)
                return std::nullopt;
            cp = (cp << 6) | (b[i++] & 63);
        }
        if ((rest == 2 && cp < 2048) || (rest == 3 && cp < 65536) || cp > 0x10ffff ||
            (cp >= 0xd800 && cp <= 0xdfff))
            return std::nullopt;
        if (i > limit)
            return start;
    }
    return limit;
}
constexpr unsigned windows[] = {0x20ac, 0xfffd, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
                                0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0xfffd, 0x017d, 0xfffd,
                                0xfffd, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
                                0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0xfffd, 0x017e, 0x0178};
} // namespace
DiskFilePreview previewBytesAs(const Bytes& b, PreviewInterpretation mode, int size)
{
    DiskFilePreview out;
    size_t limit = std::min<size_t>(b.size(), 65536);
    if (mode == PreviewInterpretation::Sprite || mode == PreviewInterpretation::Mask) {
        out.format = mode == PreviewInterpretation::Sprite ? "a2dgrx pixmap" : "a2dgrx opacity mask";
        if (size < 1 || size > 80 || b.empty() || b.size() % size || b.size() / size > 48) {
            out.message = "Choose a width that gives whole rows, up to 80 x 48.";
            return out;
        }
        out.width = size;
        out.height = int(b.size() / size);
        for (auto c : b)
            out.rgba.push_back(mode == PreviewInterpretation::Mask ? (c & 240 ? 0xffffffffu : 0xff000000u)
                               : c & 240                           ? video::kChatMauveLoResPalette[c & 15]
                                                                   : 0u);
        return out;
    }
    if (mode == PreviewInterpretation::Records) {
        out.format = "Fixed-length text records";
        unsigned stride = std::clamp(size, 1, 4096);
        for (size_t at = 0; at < limit; at += stride) {
            char label[32];
            std::snprintf(label, sizeof label, "%04zu  ", at / stride);
            out.text += label;
            size_t end = std::min(limit, at + stride);
            while (end > at && !b[end - 1])
                --end;
            for (size_t i = at; i < end; ++i) {
                unsigned c = b[i] & 127;
                out.text += c >= 32 && c < 127 ? char(c) : '.';
            }
            out.text += '\n';
        }
    } else {
        // [C] The French //e's character generator (apple2e_char_fr_8k.rom,
        // glyphs read): what it draws for eight of the ASCII signs.
        static constexpr std::pair<char, const char*> french[] = {
            {'@', "\u00e0"}, {'[', "\u00b0"}, {'\\', "\u00e7"}, {']', "\u00a7"},
            {'{', "\u00e9"}, {'|', "\u00f9"}, {'}', "\u00e8"}, {'~', "\u00a8"}};
        const bool frenchText = mode == PreviewInterpretation::FrenchText;
        out.format = mode == PreviewInterpretation::AppleText     ? "Apple text"
                     : frenchText                                 ? "Apple text, French letters"
                     : mode == PreviewInterpretation::Cp437       ? "CP437"
                     : mode == PreviewInterpretation::Windows1252 ? "Windows-1252"
                                                                  : "UTF-8";
        if (mode == PreviewInterpretation::Utf8) {
            const auto length = utf8PreviewLength(b, limit);
            if (!length) {
                out.message = "Invalid UTF-8.";
                return out;
            }
            limit = *length;
        }
        bool cr = false;
        size_t start =
            mode == PreviewInterpretation::Utf8 && limit >= 3 && b[0] == 239 && b[1] == 187 && b[2] == 191
                ? 3
                : 0;
        for (size_t i = start; i < limit; ++i) {
            unsigned c = b[i];
            if (mode == PreviewInterpretation::AppleText || frenchText)
                c &= 127;
            const auto* letter = frenchText ? std::find_if(std::begin(french), std::end(french),
                                                           [c](const auto& f) { return unsigned(f.first) == c; })
                                            : std::end(french);
            if (c == 13)
                out.text += '\n';
            else if (c == 10) {
                if (!cr)
                    out.text += '\n';
            } else if (letter != std::end(french))
                out.text += letter->second;
            else if (c == 9 || (c >= 32 && c < 127))
                out.text += char(c);
            else if (c < 32 || c == 127)
                out.text += ' ';
            else if (mode == PreviewInterpretation::Utf8)
                out.text += char(c);
            else if (mode == PreviewInterpretation::Cp437)
                utf8(out.text, kCp437High[c - 128]);
            else
                utf8(out.text, c < 160 ? windows[c - 128] : c);
            cr = c == 13;
        }
    }
    if (limit < b.size())
        out.message = "Showing the first 64 KiB.";
    return out;
}
bool previewTextDocument(const std::string& fs, unsigned type, unsigned aux, const std::string& name,
                         const Bytes& b, DiskFilePreview& out)
{
    const auto dot = name.find_last_of('.');
    const auto ext = dot == name.npos ? std::string() : name.substr(dot + 1);
    const bool namedWorksheet = ext == "VC";
    if (namedWorksheet && previewVisiCalc(b, out))
        return true;
    // A name decides only where the type says nothing (or "source", $B0): a
    // FOT picture called BBROS.LOGO is a picture.
    const bool untyped = type == 0 || type == 6 || type == 0xb0 || type == 0xff;
    bool simple = type == 4 || (untyped && (ext == "TXT" || ext == "MD" || ext == "LOGO" || ext == "CSV" ||
                                            ext == "ASM" || ext == "S"));
    bool bank = type == 6 && (aux == 0 || aux == 0x840 || aux == 0x63d0) && !b.empty();
    if (bank) {
        auto end = std::find(b.begin(), b.end(), 0);
        // 32 characters of text at least: `LDA #$00` also starts with a high
        // byte and a zero.
        bank = end - b.begin() >= 32 && std::all_of(b.begin(), end, [](uint8_t v) {
            const int c = v & 127;
            return v >= 128 && (c >= 32 || c == 3 || c == 9 || c == 13);
        });
        if (bank) {
            previewWordProcessor(b, "Bank Street Writer", out);
            return true;
        }
    }
    if (!simple)
        return false;
    if (type == 4 && aux && aux <= 4096 && fs == "ProDOS" && std::find(b.begin(), b.end(), 0) != b.end()) {
        out = previewBytesAs(b, PreviewInterpretation::Records, aux);
        return true;
    }
    if (type == 4 && b.size() >= 4 && (b[0] == 255 || b[0] == 0xdf)) {
        previewWordProcessor(b, "Papyrus / HomeWord", out);
        return true;
    }
    if (type == 4 && b.size() > 2 && b[0] == '_' && b[1] >= 'A' && b[1] <= 'Z' && b[2] >= 'A' &&
        b[2] <= 'Z') {
        previewWordProcessor(b, "Epistole", out);
        return true;
    }
    if (!namedWorksheet && type == 4 && !b.empty() && ((b[0] & 127) == '>' || (b[0] & 127) == '/') &&
        previewVisiCalc(b, out))
        return true;
    size_t n = std::min<size_t>(b.size(), 65536);
    auto mode = fs == "CPM"       ? PreviewInterpretation::Cp437
                : fs == "DOS"     ? PreviewInterpretation::AppleText
                : utf8PreviewLength(b, n) ? PreviewInterpretation::Utf8
                                  : PreviewInterpretation::Windows1252;
    if (mode == PreviewInterpretation::Windows1252 && n &&
        std::count_if(b.begin(), b.begin() + n, [](uint8_t v) { return v >= 128; }) > int(n * 3 / 4))
        mode = PreviewInterpretation::AppleText;
    out = previewBytesAs(b, mode, 0);
    if (ext == "MD")
        out.format = "Markdown source";
    else if (ext == "LOGO")
        out.format = "Logo procedures";
    return true;
}
} // namespace pom2
